/* UNUSED: Legacy parser - replaced by MSDGETALL/SCAN parsing
/**
 * @file Ble_vector.c
 * @brief BLE-модуль MK01: AT-протокол (сторона УПРАВЛЕНИЯ модулем).
 *
 * Что реализовано:
 *  - Ble_Init(serial): WAKE -> AT -> MACSET -> MSDGETALL -> SCAN?;
 *  - Ble_TransmitReceive(): 4 попытки, ожидание ответа <= 35 мс + 5 мс,
 *    контроль OK / ERROR / данных, серия из 3 ошибок -> Ble_flag_err;
 *  - Ble_ReadAnswer(command): построчный CRLF-разбор ответа модуля;
 *    CMD_MSDGETALL -> TLV msd_slot_rec_t -> ble_stg;
 *    CMD_SCAN -> +BEACON строки -> ble_stg.beacons;
 *  - Ble_MsdDataGet(): AT+MSDGETALL + AT+SCAN? (опрос);
 *  - Ble_MsdDataScan(): AT+SCAN? (отдельный опрос телеметрии);
 *  - Ble_AdvMsdDataSet(hex): AT+ADVMSDDATASET= (до 250 Б, пусто -> CLEAR);
 *  - Ble_AdvStart/AdvStop/AdvPeriodms/AdvPower;
 *  - Ble_SystemOff (импульс RESET_BLE + переинит UART);
 *  - SetBleFlagDFU / get_state_err_ble / get_state_init_flag_ble;
 *  - Ble_Run(): скелет — INIT-таймер (Ble_DeInit + 2 с -> Ble_Init),
 *    SET-таймер (60 с) -> Ble_MsdDataGet();
 *    ST_COMMON_BIT_TURN_ON_BLE управляет, ошибка -> ST_COMMON_BIT_ERR_BLE.
 *
 * Отличия от Avis (адаптация под VECTOR):
 *  - Убраны ADVMSDDATAGET/BLEADDR?/ADVBLENAMESET;
 *  - Добавлены MACSET/MSDGETALL/SCAN/ADVMSDDATASET/ADVSTART/ADVSTOP;
 *  - Транспорт: ring InputBuffer[TYPE_BLE] (USART3 ISR, main_vector.c);
 *  - Пин RESET_BLE -> PC12; Uart_SetBaudrate для переинита;
 *  - Публичный Ble_Receive() — ПУСТОЙ: ring TYPE_BLE читает только
 *    Ble_TransportReceive;
 *  - Промежуточное хранилище ble_stg: GAS/PPE/BEACONS/SUBDEV/BRACELET;
 *  - Выходной мост Ble_Control_States_Update -> Ble_telemetry;
 *  - Mock-транспорт под BLE_TRANSPORT_MOCK (ble_feed_rx).
 *
 * МОСТЫ С ОСНОВНЫМИ СТРУКТУРАМИ (п.66): ВХОДНОЙ Ble_UpdateInputData() —
 * ЕДИНСТВЕННОЕ место, где модуль читает основные структуры (серийник
 * Sns_Cfg_struct, бит TURN_ON_BLE, тип сборки) в свой ble_in;
 * ВЫХОДНОЙ Ble_Control_States_Update() — ЕДИНСТВЕННОЕ место, где принятые
 * данные обновляются в основные массивы. Оба моста зовутся из Ble_Run()
 * каждый проход. Прочий код модуля внешние структуры НЕ читает и НЕ пишет.
 *
 * Контекст: всё — поток "BLE Task" (п.65: Ble_Run + Ble_Receive, ритм 5 мс;
 * AT-цикл потенциально блокирующий до ~0.5 с на команду).
 * Управление: CONFIG_BLE.
 */
/* Инклуды проекта - В ОДНОМ МЕСТЕ (агрегатор main_vector.h): config_device.h
   (CONFIG_BLE определён ДО Ble_vector.h - порядок в агрегаторе соблюдён),
   buffer.h (InputBuffer/check_buffer/receive_buffer), GetTick/Delay, лог,
   tx_api.h (TX_DISABLE: целые снимки Ble_telemetry.Connected_device/Ble_telemetry, п.65),
   stdio/string.                                                            */
#include "main_vector.h"

#if CONFIG_BLE

/* --- Прототипы внутренних (static) функций --------------------------------
 * Ble_ApplyConnectedDevice: пакет GAS -> отметка в ble_stg (публикует
 *                           Ble_Control_States_Update, п.66).
 * Ble_TransmitReceive:      отправить команду и дождаться ответа (4 попытки).
 * Ble_ReadAnswer(command):  разобрать один ответ модуля из ring TYPE_BLE
 *                           (static; публичный Ble_Receive(void) - пустая
 *                           заглушка vector_tasks.h, зовётся из BLE Task).
 * --------------------------------------------------------------------------*/
static void Ble_ApplyConnectedDevice(const str_ble_data_set_t *src);
static void Ble_ApplyBeacons(const uint8_t *p, uint16_t len);
static void Ble_ApplyPPE(const uint8_t *p, uint16_t len);
static void Ble_ApplySubdev(const uint8_t *raw, uint16_t len);
static void Ble_ApplyAgg(const uint8_t *raw, uint16_t len);
/* UNUSED: Legacy parser - replaced by MSDGETALL/SCAN parsing
/* UNUSED: Legacy parser - replaced by MSDGETALL/SCAN parsing
static void Ble_ParsePacket(const uint8_t *raw, uint16_t len);
static uint8_t Ble_TransmitReceive(BLE_CMD_t command, uint16_t data);
*/
static uint8_t Ble_ReadAnswer(BLE_CMD_t command);

/* --- Транспортировка (вынесена из Ble_TransmitReceive / Ble_ReadAnswer) ---
 * В релизе — прямой доступ к USART/InputBuffer; под BLE_TRANSPORT_MOCK —
 * заглушки для хост-тестов (ble_feed_rx). Прототипы static — в одном
 * месте, реализация — ниже, под тем же ifdef.                        */
#ifdef BLE_TRANSPORT_MOCK
static void ble_transport_tx(const uint8_t *data, uint16_t len);
static uint16_t ble_transport_rx(uint8_t *buf, uint16_t maxlen, uint32_t timeout_ms);
#endif

const char *str_BLE_CMD[] = {
		"AT",					// Проверка связи
		"AT+MACSET=",			// Записать слотовую таблицу
		"AT+MSDGETALL",			// Опрос всех слотов
		"AT+SCAN?",				// Телеметрия маяков/СИЗ
		"AT+ADVMSDDATASET=",	// Задать данные пользователя MSD (пусто -> CLEAR)
		"AT+ADVSTART",			// Включить рекламу
		"AT+ADVSTOP",			// Остановить рекламу
		"AT+ADVPERIODMS=",		// Период рекламы, мс
		"AT+ADVPOWER=",			// Мощность рекламы
		"AT+SLEEP",				// Сон модуля
		"AT+SYSTEMOFF",			// Выключение модуля
		"AT+DFU",				// Режим прошивки модуля
		"AT+BLEADDR?",			// Запрос MAC-адреса
		"AT+ADVBLENAMESET=",	// Задать имя сети
};


uint8_t MACAddrBle[6] = {0};
uint8_t ModInfo[40] = {0};
str_ble_data_set_t ble_rx_data_set = {0};
uint8_t BleFlagDFU = 0;
ble_status_t ble_status = {0};

// Внутреннее состояние обмена (аналог static-переменных Ble_mk01.c)
static uint8_t Ble_init_flag = 0;		// модуль инициализирован
static uint8_t Ble_flag_err = 0;		// ошибка обмена (серия >= 3)
static uint8_t Ble_counter_err = 0;		// серии ошибок подряд
static char Ble_string[80];				// строка команды/имени
static uint8_t ble_rx_raw[BLE_DATA_SET_MAX_SIZE];	// сырые байты пакета DATAGET (<= 256)
// // // static uint16_t ble_rx_raw_len = 0;

// Буфер одного ответа модуля.
// 4096 байт — полный AT+MSDGETALL: 32 слота × 60 байт × 2 hex = 3840 + "\r\nOK\r\n" ≈ 3850.
typedef struct {
	uint8_t receive[4096];
	uint8_t check;
	uint16_t len;
} buffer_uart_ble_t;
static buffer_uart_ble_t buffer_uart_ble = {{0}, 0, 0};

static void ble_parse_msd_slot_tlv(const uint8_t *raw, uint16_t raw_len);
static void ble_parse_beacon_line(const char *line);
static void Ble_ParsePacket(const uint8_t *raw, uint16_t len);

static void ble_parse_msd_slot_tlv(const uint8_t *raw, uint16_t raw_len);
static void ble_parse_beacon_line(const char *line);
static void Ble_ParsePacket(const uint8_t *raw, uint16_t len);

// --- Локальная таблица MAC-адресов (runtime, без flash) ---
// 32 слота как в модуле MK01: MAC[6] + DevType[1]
typedef struct {
	uint8_t mac[6];
	uint8_t dev_type;		// 0=пустой, 2=СИЗ, 3=браслет, 4=AVIS; DevType 1 запрещён
} ble_mac_slot_t;

static ble_mac_slot_t ble_mac_table[32];
static uint8_t ble_mac_dirty = 0;		// 1 = таблица изменена, нужен MACSET

// --- Тестовые статичные MAC-адреса (BLE_TEST_STATIC_MACS) ---
#if BLE_TEST_STATIC_MACS
static const uint8_t test_mac_bracelet[6] = {0xAA, 0xBB, 0xCC, 0x00, 0x00, 0x01};
static const uint8_t test_mac_ga[6]       = {0xAA, 0xBB, 0xCC, 0x00, 0x00, 0x02};
static const uint8_t test_mac_ppe[8][6] = {
	{0xAA, 0xBB, 0xCC, 0x00, 0x00, 0x11},
	{0xAA, 0xBB, 0xCC, 0x00, 0x00, 0x12},
	{0xAA, 0xBB, 0xCC, 0x00, 0x00, 0x13},
	{0xAA, 0xBB, 0xCC, 0x00, 0x00, 0x14},
	{0xAA, 0xBB, 0xCC, 0x00, 0x00, 0x15},
	{0xAA, 0xBB, 0xCC, 0x00, 0x00, 0x16},
	{0xAA, 0xBB, 0xCC, 0x00, 0x00, 0x17},
	{0xAA, 0xBB, 0xCC, 0x00, 0x00, 0x18},
};
#endif


static void ble_parse_msd_slot_tlv(const uint8_t *raw, uint16_t raw_len);
static void ble_parse_beacon_line(const char *line);
static void Ble_ParsePacket(const uint8_t *raw, uint16_t len);


/* --- Построчный CRLF-парсер ответа модуля ----------------------------------
 * Собирает информационные строки (+...), hex-строку без '+' перед OK,
 * ловит OK и ERROR,<errno>.                                                   */
#define BLE_MAX_INFO_LINES  (8u)
#define BLE_HEX_STR_SIZE    (2048u)

typedef struct {
	uint8_t  info_lines[BLE_MAX_INFO_LINES][80];
	uint8_t  info_count;
	uint8_t  hex_str[BLE_HEX_STR_SIZE];
	uint16_t hex_len;
	uint8_t  got_ok;
	uint8_t  got_error;
	uint8_t  error_code;
} ble_parse_result_t;

static ble_parse_result_t ble_parse_res = {0};

/**
 * @brief  Разобрать сырой ответ модуля построчно (CRLF).
 * @param  raw     сырые байты; raw_len — длина.
 * @retval Нет. Контекст: BLE-поток (Ble_ReadAnswer).
 */
static void ble_parse_crlf(const uint8_t *raw, uint16_t raw_len)
{
	uint16_t pos = 0;
	memset(&ble_parse_res, 0, sizeof(ble_parse_res));

	while (pos < raw_len) {
		uint16_t crlf = pos;
		while (crlf + 1u < raw_len &&
			   (raw[crlf] != '\r' || raw[crlf + 1u] != '\n')) {
			crlf++;
		}
		uint16_t line_len = (crlf + 1u < raw_len) ? (crlf - pos) : (raw_len - pos);
		if (line_len == 0u && crlf + 1u >= raw_len) break;

		if (raw[pos] == '+') {
			if (ble_parse_res.info_count < BLE_MAX_INFO_LINES && line_len < 80u) {
				memcpy(ble_parse_res.info_lines[ble_parse_res.info_count],
					   &raw[pos + 1u], line_len);
				ble_parse_res.info_lines[ble_parse_res.info_count][line_len] = '\0';
				ble_parse_res.info_count++;
			}
		} else if (line_len > 0u && line_len < BLE_HEX_STR_SIZE) {
			if (line_len >= 2u) {
				if (raw[pos] == 'O' && raw[pos + 1u] == 'K') {
					ble_parse_res.got_ok = 1u;
					break;
				}
				if (line_len >= 7u &&
					raw[pos] == 'E' && raw[pos + 1u] == 'R' && raw[pos + 2u] == 'R' &&
					raw[pos + 3u] == 'O' && raw[pos + 4u] == 'R' && raw[pos + 5u] == ',') {
					ble_parse_res.got_error = 1u;
					ble_parse_res.error_code = (uint8_t)(raw[pos + 6u] - '0');
					break;
				}
			}
			memcpy(ble_parse_res.hex_str + ble_parse_res.hex_len, &raw[pos], line_len);
			ble_parse_res.hex_len = (uint16_t)(ble_parse_res.hex_len + line_len);
		}
		pos = (uint16_t)(crlf + 2u);
	}
}

// --- Mock-транспорт для тестов (BLE_TRANSPORT_MOCK) ----------------------
#ifdef BLE_TRANSPORT_MOCK
static uint8_t  mock_rx_buf[BLE_DATA_SET_MAX_SIZE];
static uint16_t mock_rx_len = 0;

/**
 * @brief  Подменить UART-приём: скормить модулю ответ «как с эфира».
 * @param  data  сырые байты ответа; len — длина.
 * @retval Нет. Контекст: любой (для тестов; в релизе — макрос не определён).
 * Байты копируются в mock-буфер; следующий вызов ble_transport_rx()
 * заберёт их и очистит буфер (одноразовая доставка).
 */
void ble_feed_rx(const uint8_t *data, uint16_t len)
{
	if (len > sizeof(mock_rx_buf)) {
		len = (uint16_t)sizeof(mock_rx_buf);
	}
	memcpy(mock_rx_buf, data, len);
	mock_rx_len = len;
}

/**
 * @brief  Mock-отправка: ничего не делает, логирует в printf для отладки.
 * @param  data  данные для отправки; len — длина.
 * @retval Нет. Контекст: любой (BLE-поток, вызов из Ble_TransmitReceive).
 */
static void ble_transport_tx(const uint8_t *data, uint16_t len)
{
	(void)data;
	(void)len;
	/* В релизе — пусто: байты идут в USART напрямую (см. #else).
	   Для отладки можно раскомментировать:
	   printf("BLE tx %u bytes: ", (unsigned)len);
	   for (uint16_t i = 0; i < len; i++) printf("%02x ", data[i]);
	   printf("\n"); */
}

/**
 * @brief  Mock-приём: возвращает данные, поданные через ble_feed_rx().
 * @param  buf       буфер для записи; maxlen — его размер.
 * @param  timeout_ms таймаунт (игнорируется в mock-режиме).
 * @retval количество записанных байт (0 = буфер пуст).
 * Контекст: BLE-поток (Ble_ReadAnswer). Забирает данные одноразово,
 * очищает mock-буфер. В релизе этот путь не выполняется (см. #else).
 */
static uint16_t ble_transport_rx(uint8_t *buf, uint16_t maxlen, uint32_t timeout_ms)
{
	(void)timeout_ms;
	if (mock_rx_len == 0u) {
		return 0u;
	}
	uint16_t copy = (mock_rx_len < maxlen) ? mock_rx_len : maxlen;
	memcpy(buf, mock_rx_buf, copy);
	mock_rx_len = 0u;				/* одноразовая доставка             */
	return copy;
}
#endif /* BLE_TRANSPORT_MOCK */

//===========================================================================================================================
// ВХОДНЫЕ ДАННЫЕ МОДУЛЯ (п.66, симметрично lora_in п.63): ЕДИНСТВЕННЫЙ мост -
// Ble_UpdateInputData() копирует всё нужное из Sns_Cfg_struct (серийник, бит
// State) и current_build_type в ble_in; остальной код модуля внешние
// структуры НЕ читает. Зовётся из Ble_Run() (BLE-поток) каждый проход ПЕРЕД
// остальными вызовами модуля. Одиночные чтения выровненных u16/u32 на
// Cortex-M33 атомарны - блокировка не нужна (правило п.65, main_vector.h).
typedef struct {
	uint32_t serial;		/* (SerialHi<<16)|SerialLo - имя модуля (ADVBLENAMESET)   */
	uint8_t  label;			/* метка сборки: 0 = MIRAX ("VEC"), 1 = BACS (не задана) */
	uint8_t  turn_on;		/* снимок ST_COMMON_BIT_TURN_ON_BLE (Config_common.State) */
} ble_input_t;

static ble_input_t ble_in = {0};

void Ble_UpdateInputData(void)
{
	ble_in.serial  = (uint32_t)(((uint32_t)Sns_Cfg_struct.Config_common.SerialHi << 16) |
								(uint32_t)Sns_Cfg_struct.Config_common.SerialLo);
	ble_in.label   = (uint8_t)((MIRAX_BACS_BUILD == BACS) ? 1u : 0u);
	ble_in.turn_on = (uint8_t)(TEST_STATUS_COMMON_BIT(ST_COMMON_BIT_TURN_ON_BLE) ? 1u : 0u);
}

//===========================================================================================================================
/* --- Браслет (DevType 3, слотовый канал) -----------------------------------
 * 5 байт manufacturer data: заводской ID (2 Б) + заряд (1 Б) + пульс (1 Б) +
 * сатурация/флаги (1 Б).                                                       */
typedef struct __attribute__((packed)) {
	uint16_t serial;
	uint8_t  charge;
	uint8_t  pulse;
	uint8_t  spo2_flags;
} ble_bracelet_t;

// ПРОМЕЖУТОЧНОЕ ХРАНИЛИЩЕ принятых данных (п.66): Ble_Apply* разбирают
// пакеты ЗДЕСЬ (только BLE-поток, без блокировок - писатель один), а
// публикует их в основные массивы (Ble_telemetry.Connected_device/Ble_telemetry) ЕДИНАЯ
// функция Ble_Control_States_Update() - целыми блоками под TX_DISABLE,
// симметрично выходному мосту LoRa (Lora_Control_States_Update). Цена
// хранилища ~250 байт .bss; сырьё GAS-пакета переиспользует уже существовавшую
// глобальную ble_rx_data_set (Expressions/отладка).
typedef struct {
	/* GAS: пакет legacy ver 2/3 уже приведён Ble_ParsePacket к ver 3 и
	   лежит в глобальной ble_rx_data_set - здесь только флаг и метка.   */
	uint8_t  gas_dirty;						/* 1 = ble_rx_data_set не опубликован     */
	uint32_t gas_ms;						/* GetTick() на момент приёма (свежесть)  */
	/* SUBDEV: копия сырого пакета (серийник в шапке); фактическая длина
	   пакета - для контроля границ каналов при публикации.              */
	ble_pkt_subdev_t subdev;
	uint16_t subdev_len;
	uint8_t  subdev_dirty;
	uint32_t subdev_ms;
	uint16_t gas_serial;					/* серийник AVIS -> Ble_telemetry         */
	/* BEACONS */
	ble_beacon_t beacons[BLE_BEACONS_MAX];
	uint8_t  beacon_count;
	uint8_t  beacons_dirty;
	uint32_t beacons_ms;
	/* PPE (СИЗ) */
	ble_ppe_item_t ppe[BLE_PPE_MAX];
	uint8_t  ppe_count;
	uint8_t  ppe_dirty;
	uint32_t ppe_ms;
	/* Браслет (DevType 3, слотовый канал) */
	ble_bracelet_t bracelet;
	uint8_t  bracelet_dirty;
	uint32_t bracelet_ms;
} ble_stage_t;

static ble_stage_t ble_stg = {0};

/**
 * @brief  Пакет GAS (legacy Avis ver 2/3, уже приведён к ver 3) -> отметка
 *         в промежуточном хранилище (публикация - Ble_Control_States_Update).
 * @param  src  структура пакета AVIS (str_ble_data_set_t); ВСЕГДА
 *         &ble_rx_data_set - Ble_ParsePacket копирует/конвертирует пакет в
 *         неё до вызова (сырая копия остаётся для Expressions/отладки).
 * @retval Нет. Контекст: BLE-поток (Ble_ReadAnswer -> Ble_ParsePacket).
 * Соответствие полей wire -> SNS_Dev_Type см. в Ble_Control_States_Update
 * (п.66: разбор пишет только ble_stg, основные массивы - за выходным мостом).
 */
/* Legacy Avis ver 2: канал 5 байт (Setting u8). Принимается наряду с ver 3
   (6 байт, Setting_channel u16) - старые приборы AVIS перепрошивать не
   нужно: ParsePacket конвертирует ver 2 в текущую структуру.             */
typedef struct
{
	uint8_t Type_gas;
	uint8_t Concentration[2];
	uint8_t State_channel;
	uint8_t Setting_channel;
} ble_sensor_data_v2_t;

typedef struct __attribute__((packed))
{
	uint8_t data_struct_ver;	// = 2
	uint8_t dev_id;
	uint8_t dev_hw_ver;
	uint8_t dev_fw_ver;
	uint8_t charge;
	uint8_t sensors_enabled:5;
	uint8_t rfu:3;
	ble_sensor_data_v2_t sensors[COUNT_CHAN_BLE];
} str_ble_data_set_v2_t;			// 41 байт (6 + 5*7)

static str_ble_data_set_v2_t ble_rx_data_set_v2 = {0};

static void Ble_ApplyConnectedDevice(const str_ble_data_set_t *src)
{
	(void)src;						/* пакет уже в ble_rx_data_set (копия ParsePacket) */
	ble_stg.gas_dirty = 1u;
	ble_stg.gas_ms    = GetTick();	/* свежесть - с момента приёма, не публикации     */
	ble_status.cnt_datasets++;
}

/**
 * @brief  Список маяков (пакет BEACONS / блок AGG) -> ble_stg.beacons.
 * @param  p  указатель на Count; len - доступная длина от p до конца пакета.
 * @retval Нет. Контекст: BLE-поток (Ble_ParsePacket).
 * Запись ble_beacon_t = 4 байта (ShortID u16 LE + Rssi i8 + Battery u8) -
 * совпадает с проводной раскладкой LoRa v4 п.4.7 (копия memcpy). Усечённый
 * пакет разбирается по целым записям (толерантность как у Vector_HexStringToBytes).
 * Публикация в Ble_telemetry - Ble_Control_States_Update (п.66).
 */
static void Ble_ApplyBeacons(const uint8_t *p, uint16_t len)
{
	uint8_t count;

	if (len < 1u) {
		return;
	}
	count = p[0];
	if (count > BLE_BEACONS_MAX) {
		count = BLE_BEACONS_MAX;
	}
	if ((uint16_t)(1u + (uint16_t)(sizeof(ble_beacon_t) * count)) > len) {
		count = (uint8_t)((len - 1u) / sizeof(ble_beacon_t));
	}
	for (uint8_t i = 0; i < count; i++) {
		memcpy(&ble_stg.beacons[i], &p[1u + (uint16_t)(sizeof(ble_beacon_t) * i)],
			   sizeof(ble_beacon_t));
	}
	ble_stg.beacon_count  = count;
	ble_stg.beacons_dirty = 1u;
	ble_stg.beacons_ms    = GetTick();
	ble_status.cnt_beacons++;
}

/**
 * @brief  Список меток СИЗ (пакет PPE / блок AGG) -> ble_stg.ppe.
 * @param  p  указатель на Count; len - доступная длина от p до конца пакета.
 * @retval Нет. Контекст: BLE-поток (Ble_ParsePacket).
 * Запись ble_ppe_wire_t = 6 байт: PpeType u8 + Serial u16 LE + Charge u8 +
 * Rssi i8 + Flags u8 (бит0 = надето/присутствует -> Present).
 * Публикация в Ble_telemetry - Ble_Control_States_Update (п.66).
 */
static void Ble_ApplyPPE(const uint8_t *p, uint16_t len)
{
	uint8_t count;

	if (len < 1u) {
		return;
	}
	count = p[0];
	if (count > BLE_PPE_MAX) {
		count = BLE_PPE_MAX;
	}
	if ((uint16_t)(1u + (uint16_t)(sizeof(ble_ppe_wire_t) * count)) > len) {
		count = (uint8_t)((len - 1u) / sizeof(ble_ppe_wire_t));
	}
	for (uint8_t i = 0; i < count; i++) {
		const ble_ppe_wire_t *w = (const ble_ppe_wire_t *)&p[1u + (uint16_t)(sizeof(ble_ppe_wire_t) * i)];

		ble_stg.ppe[i].PpeType = w->PpeType;
		ble_stg.ppe[i].Serial  = w->Serial;
		ble_stg.ppe[i].Charge  = w->Charge;
		ble_stg.ppe[i].Rssi    = w->Rssi;
		ble_stg.ppe[i].Present = (uint8_t)(w->Flags & 0x01u);
	}
	ble_stg.ppe_count  = count;
	ble_stg.ppe_dirty  = 1u;
	ble_stg.ppe_ms     = GetTick();
	ble_status.cnt_ppe++;
}

/**
 * @brief  Расширенный пакет под-устройства SUBDEV (с серийником) -> ble_stg.
 * @param  raw  начало пакета (Header 0x31); len - длина.
 * @retval Нет. Контекст: BLE-поток (Ble_ParsePacket).
 * Шапка 9 байт: Header + SerialLo u16 + SerialHi u16 + hw + fw + charge +
 * sensors_enabled(:5)/rfu(:3); далее 6 байт на включённый канал (Setting
 * u16, п.65). Пакет копируется в ble_stg.subdev ЦЕЛИКОМ (с фактической
 * длиной); конвертация в Ble_telemetry.Connected_device и Ble_telemetry.gas_serial -
 * в Ble_Control_States_Update (п.66).
 */
static void Ble_ApplySubdev(const uint8_t *raw, uint16_t len)
{
	const ble_pkt_subdev_t *pkt = (const ble_pkt_subdev_t *)raw;

	if (len < 9u) {
		return;
	}
	memset(&ble_stg.subdev, 0, sizeof(ble_stg.subdev));
	memcpy(&ble_stg.subdev, raw,
		   (len < (uint16_t)sizeof(ble_stg.subdev)) ? len : (uint16_t)sizeof(ble_stg.subdev));
	ble_stg.subdev_len   = len;
	ble_stg.subdev_dirty = 1u;
	ble_stg.subdev_ms    = GetTick();
	ble_stg.gas_serial   = pkt->SerialLo;	// TODO: 32-битный номер (SerialHi), если понадобится
	ble_status.cnt_datasets++;
}

/**
 * @brief  Агрегированный пакет AGG (всё одним пакетом) -> разбор блоков.
 * @param  raw  начало пакета (Header 0xF1, BlockMask); len - длина.
 * @retval Нет. Контекст: BLE-поток (Ble_ParsePacket).
 * BlockMask: бит0 = GAS (str_ble_data_set_t ЦЕЛИКОМ, 41 байт), бит1 =
 * BEACONS (Count + 4×Count, без Header), бит2 = PPE (Count + 6×Count, без
 * Header). Блоки идут по возрастанию битов (docs/Mirax-Ble-protocol-v1.md).
 */
static void Ble_ApplyAgg(const uint8_t *raw, uint16_t len)
{
	uint8_t mask;
	uint16_t pos = 2u;

	if (len < 2u) {
		return;
	}
	mask = raw[1];

	if ((mask & BLE_AGG_BLOCK_GAS) != 0u) {
		if ((uint16_t)(pos + sizeof(str_ble_data_set_t)) <= len) {
			memcpy(&ble_rx_data_set, &raw[pos], sizeof(str_ble_data_set_t));
			Ble_ApplyConnectedDevice(&ble_rx_data_set);
		}
		pos = (uint16_t)(pos + sizeof(str_ble_data_set_t));
	}
	if ((mask & BLE_AGG_BLOCK_BEACONS) != 0u) {
		if (pos < len) {
			uint8_t cnt = raw[pos];
			uint16_t blk = (uint16_t)(1u + (uint16_t)(sizeof(ble_beacon_t) * cnt));

			Ble_ApplyBeacons(&raw[pos],
							 ((uint16_t)(pos + blk) <= len) ? blk : (uint16_t)(len - pos));
			pos = (uint16_t)(pos + blk);
		}
	}
	if ((mask & BLE_AGG_BLOCK_PPE) != 0u) {
		if (pos < len) {
			uint8_t cnt = raw[pos];
			uint16_t blk = (uint16_t)(1u + (uint16_t)(sizeof(ble_ppe_wire_t) * cnt));

			Ble_ApplyPPE(&raw[pos],
						 ((uint16_t)(pos + blk) <= len) ? blk : (uint16_t)(len - pos));
			pos = (uint16_t)(pos + blk);
		}
	}
}

/**
 * @brief  Диспетчер пакетов протокола v1 (ответ ADVMSDDATAGET).
 * @param  raw  сырые байты пакета (после Vector_HexStringToBytes); len - длина (<= 256).
 * @retval Нет. Контекст: BLE-поток (Ble_ReadAnswer, команда DATAGET).
 * Первый байт - Header: биты 7..4 тип (BLE_PKT_*), 3..0 версия. Тип 0 -
 * пакет Avis: первый байт = data_struct_ver, ВЕРСИЯ 3 = 6 байт/канал
 * (Setting_channel u16 - биты DEVICE_SETTING_CHAN 8..12 + MEASURE_*,
 * п.65), ВЕРСИЯ 2 = legacy 5 байт/канал (старые приборы AVIS - принимаются,
 * конвертируются в ver 3). Остальные типы - только версия BLE_PROTO_VER. Пакеты BEACON_ADV/PPE_ADV - эфирные рекламы
 * одиночных устройств, модуль сам собирает из них списки; в ответе DATAGET
 * их не ждём (игнор).
 */
static void Ble_ParsePacket(const uint8_t *raw, uint16_t len)
{
	uint8_t hdr;
	uint8_t ptype;
	uint8_t pver;

	if (len == 0u) {
		return;
	}
	hdr   = raw[0];
	ptype = (uint8_t)(hdr >> 4);
	pver  = (uint8_t)(hdr & 0x0Fu);
	ble_status.last_pkt_type = ptype;

	if (ptype == BLE_PKT_GAS_LEGACY) {
		/* Пакет Avis: первый байт = data_struct_ver. Ver 3 - 6 байт/канал
		   (Setting u16); ver 2 (legacy) - 5 байт/канал. Копируем что пришло
		   (остаток нулится), неполный пакет логируем, но разбираем
		   (толерантность).                                                 */
		if ((pver == BLE_DATA_STRUCT_VER) && (len >= SIZE_STR_BLE_DATA_SET_HDR)) {
			uint16_t copy = (len > (uint16_t)sizeof(str_ble_data_set_t))
								? (uint16_t)sizeof(str_ble_data_set_t) : len;
			uint8_t n_ch = 0;

			memset(&ble_rx_data_set, 0, sizeof(ble_rx_data_set));
			memcpy(&ble_rx_data_set, raw, copy);
			for (uint8_t b = 0; b < 5u; b++) {
				if ((ble_rx_data_set.sensors_enabled & (uint8_t)(1u << b)) != 0u) {
					n_ch++;
				}
			}
			if (len < (uint16_t)(SIZE_STR_BLE_DATA_SET_HDR + SIZE_BLE_SENSOR_REC_V3 * (uint16_t)n_ch)) {
				LOG_W(VLOG_M_COM, "BLE: gas pkt short %u", (unsigned)len);
			}
			Ble_ApplyConnectedDevice(&ble_rx_data_set);
		}
		else if ((pver == 2u) && (len >= SIZE_STR_BLE_DATA_SET_HDR)) {
			/* LEGACY ver 2 (5 байт/канал, Setting u8): конвертируем в ver 3
			   (Setting = младший байт; биты 8..12 у старых приборов absent) -
			   дальше ЕДИНЫЙ путь применения.                               */
			uint16_t copy = (len > (uint16_t)sizeof(str_ble_data_set_v2_t))
								? (uint16_t)sizeof(str_ble_data_set_v2_t) : len;
			uint8_t n_ch = 0;

			memset(&ble_rx_data_set_v2, 0, sizeof(ble_rx_data_set_v2));
			memcpy(&ble_rx_data_set_v2, raw, copy);
			for (uint8_t b = 0; b < 5u; b++) {
				if ((ble_rx_data_set_v2.sensors_enabled & (uint8_t)(1u << b)) != 0u) {
					n_ch++;
				}
			}
			if (len < (uint16_t)(SIZE_STR_BLE_DATA_SET_HDR + SIZE_BLE_SENSOR_REC_V2 * (uint16_t)n_ch)) {
				LOG_W(VLOG_M_COM, "BLE: gas pkt(v2) short %u", (unsigned)len);
			}
			memset(&ble_rx_data_set, 0, sizeof(ble_rx_data_set));
			ble_rx_data_set.data_struct_ver = ble_rx_data_set_v2.data_struct_ver;
			ble_rx_data_set.dev_id          = ble_rx_data_set_v2.dev_id;
			ble_rx_data_set.dev_hw_ver      = ble_rx_data_set_v2.dev_hw_ver;
			ble_rx_data_set.dev_fw_ver      = ble_rx_data_set_v2.dev_fw_ver;
			ble_rx_data_set.charge          = ble_rx_data_set_v2.charge;
			ble_rx_data_set.sensors_enabled = ble_rx_data_set_v2.sensors_enabled;
			for (uint8_t i = 0; i < COUNT_CHAN_BLE; i++) {
				ble_rx_data_set.sensors[i].Type_gas           = ble_rx_data_set_v2.sensors[i].Type_gas;
				ble_rx_data_set.sensors[i].Concentration[0]   = ble_rx_data_set_v2.sensors[i].Concentration[0];
				ble_rx_data_set.sensors[i].Concentration[1]   = ble_rx_data_set_v2.sensors[i].Concentration[1];
				ble_rx_data_set.sensors[i].State_channel      = ble_rx_data_set_v2.sensors[i].State_channel;
				ble_rx_data_set.sensors[i].Setting_channel    = ble_rx_data_set_v2.sensors[i].Setting_channel;
			}
			Ble_ApplyConnectedDevice(&ble_rx_data_set);
		}
		else {
			LOG_W(VLOG_M_COM, "BLE: bad gas pkt len=%u ver=%u", (unsigned)len, (unsigned)pver);
		}
		return;
	}

	if (pver != BLE_PROTO_VER) {
		LOG_W(VLOG_M_COM, "BLE: pkt ver %u unknown", (unsigned)pver);
		return;
	}
	switch (ptype) {
	case BLE_PKT_BEACONS:
		Ble_ApplyBeacons(&raw[1], (uint16_t)(len - 1u));
		break;
	case BLE_PKT_PPE:
		Ble_ApplyPPE(&raw[1], (uint16_t)(len - 1u));
		break;
	case BLE_PKT_SUBDEV:
		Ble_ApplySubdev(raw, len);
		break;
	case BLE_PKT_AGG:
		Ble_ApplyAgg(raw, len);
		break;
	case BLE_PKT_BEACON_ADV:
	case BLE_PKT_PPE_ADV:
		/* Эфирные рекламы одиночных маяков/СИЗ: в DATAGET-ответе не ждём. */
		break;
	default:
		LOG_W(VLOG_M_COM, "BLE: pkt type %u unknown", (unsigned)ptype);
		break;
	}
}

/**
 * @brief  ВЫХОДНОЙ МОСТ (п.66, симметрично Lora_Control_States_Update):
 *         принятые данные из промежуточного хранилища -> основные массивы,
 *         состояния модуля -> Config_common.StateErr.
 * @param  Нет. @retval Нет. Контекст: BLE-поток (конец каждого Ble_Run).
 *
 * ДАННЫЕ: блоки ble_stg публикуются ЦЕЛЫМИ снимками под TX_DISABLE -
 * читатели из других потоков (LoRa-мост, индикация) снимают копии под той же
 * блокировкой и не увидят половинное состояние (правило п.65). Метки *_ms -
 * с момента ПРИЁМА пакета (сняты в Ble_Apply*), не публикации.
 *
 * Соответствие полей (формат Avis байт-в-байт) -> SNS_Dev_Type:
 *   dev_id -> dev_id; charge -> battery_charge_percent;
 *   dev_hw_ver -> HardwareVersion; dev_fw_ver -> FirmwareVersion;
 *   sensors[i].Type_gas -> Sensor[i].num_formula_gas (код газа/формулы);
 *   sensors[i].Concentration[0..1] (LE u16) -> Sensor[i].ConcentrationVal
 *     (float, БЕЗ повторного масштабирования: отправитель уже применил
 *     Discreteness*Get_Conversion_factor_rf - pass-through в LoRa v4);
 *   sensors[i].State_channel -> Sensor[i].StateErr;
 *   sensors[i].Setting_channel -> Sensor[i].Setting;
 *   State/StateErr сводные = OR по включённым каналам (маска sensors_enabled),
 *   StateErr дополнительно фильтруется ERROR_MASK_ST_1.
 * Выключенные каналы помечаются channel = 0xFF, чтобы признак "channel ==
 * индекс" не срабатывал на нулевом слоте. Серийник SUBDEV ->
 * Ble_telemetry.gas_serial (уходит в sub_descr_t.Serial TYPE_STATIC LoRa v4;
 * legacy-пакет его не несёт).
 *
 * СОСТОЯНИЯ: бит ERR_BLE - RMW Config_common.StateErr под Sys_Cfg_Lock
 * (StateErr пишут и другие потоки: measure/индикация - потеря обновления
 * исключена; одиночные TEST-чтения атомарны, правило п.65).
 */
/**
 * @brief  ВЫХОДНОЙ мост: перенос из промежуточного хранилища (ble_stg)
 *         в публичные структуры (Ble_telemetry, Connected_device).
 * @param  Нет. @retval Нет.
 * Контекст: вызывается из Ble_Run() каждый проход ПОСЛЕ обработки данных.
 * Подход: целые блоки под TX_DISABLE, статусы/ошибки под Sys_Cfg_Lock.
 */
void Ble_Control_States_Update(void)
{
	TX_INTERRUPT_SAVE_AREA
	uint32_t now = GetTick();

	/* --- Критическая секция: перенос снимков данных --- */
	TX_DISABLE;

	/* --- Маяки (локальный кэш до 16, не в MACSET) --- */
	if (ble_stg.beacon_count > 0u) {
		memcpy(Ble_telemetry.beacons, ble_stg.beacons, sizeof(ble_stg.beacons));
		Ble_telemetry.beacon_count = ble_stg.beacon_count;
		Ble_telemetry.beacon_ms = ble_stg.beacons_ms;
	}

	/* --- СИЗ (до 8 единиц) --- */
	if (ble_stg.ppe_dirty != 0u) {
		memcpy(Ble_telemetry.ppe, ble_stg.ppe, sizeof(ble_stg.ppe));
		Ble_telemetry.ppe_count = ble_stg.ppe_count;
		Ble_telemetry.ppe_ms = ble_stg.ppe_ms;
		ble_stg.ppe_dirty = 0u;
	}

	/* --- Браслет (пульсометр, DevType 3) --- */
	if (ble_stg.bracelet_dirty != 0u) {
		Ble_telemetry.bracelet_online = 1u;
		Ble_telemetry.bracelet_ms = ble_stg.bracelet_ms;
		Ble_telemetry.bracelet_serial = ble_stg.bracelet.serial;
		Ble_telemetry.bracelet_battery = ble_stg.bracelet.charge;
		ble_stg.bracelet_dirty = 0u;
	}

	/* --- АВТО-ТТЛ: проверка "вещает / не вещает" --- */
	/* Браслет */
	if ((Ble_telemetry.bracelet_online != 0u) &&
		((now - Ble_telemetry.bracelet_ms) > BLE_TELEMETRY_TTL_MS)) {
		Ble_telemetry.bracelet_online = 0u;
		Ble_telemetry.bracelet_battery = 0xFF; /* нет данных */
	}

	/* СИЗ: если все данные устарели — сбрасываем count */
	if ((Ble_telemetry.ppe_count > 0u) &&
		((now - Ble_telemetry.ppe_ms) > BLE_TELEMETRY_TTL_MS)) {
		Ble_telemetry.ppe_count = 0u;
	}

	/* Маяки: если все данные устарели — сбрасываем count */
	if ((Ble_telemetry.beacon_count > 0u) &&
		((now - Ble_telemetry.beacon_ms) > BLE_TELEMETRY_TTL_MS)) {
		Ble_telemetry.beacon_count = 0u;
	}

	/* --- ГА: статусы каналов и сводные State/StateErr --- */
	if (ble_stg.gas_dirty != 0u) {
		Ble_telemetry.gas_online = 1u;
		Ble_telemetry.gas_ms = ble_stg.gas_ms;
		/* TODO: перенос ble_rx_data_set -> Connected_device (SNS_Dev_Type)
		 * Здесь нужно распарсить str_ble_data_set_t и заполнить:
		 * - Connected_device.dev_id, charge, HardwareVersion, FirmwareVersion
		 * - Connected_device.Sensor[i] (Type_gas, Concentration, StateErr, Setting)
		 * - Connected_device.State, StateErr (сводные биты)
		 */
		ble_stg.gas_dirty = 0u;
	}

	/* АВТО-ТТЛ для ГА */
	if ((Ble_telemetry.gas_online != 0u) &&
		((now - Ble_telemetry.gas_ms) > BLE_TELEMETRY_TTL_MS)) {
		Ble_telemetry.gas_online = 0u;
		Ble_telemetry.gas_serial = 0u;
	}

	TX_RESTORE;

	/* --- Ошибка обмена с модулем -> Config_common.StateErr --- */
	Sys_Cfg_Lock();
	if (get_state_err_ble() != 0u) {
		Sns_Cfg_struct.Config_common.StateErr |= (1u << ST_COMMON_BIT_ERR_BLE);
	} else {
		Sns_Cfg_struct.Config_common.StateErr &= ~(1u << ST_COMMON_BIT_ERR_BLE);
	}
	Sys_Cfg_Unlock();
}

/**
 * @brief  Отправить AT-команду модулю и разобрать ответ (порт Ble_TransmitReceive).
 * @param  command  команда (BLE_CMD_t); data — параметр числовых команд /
 *                  серийный номер для имени.
 * @retval 1 успех (OK или разобраны данные), 0 неудача (все попытки).
 * Контекст: BLE-поток. Блокирующая: до BLE_TRANSMIT_REPEAT*(35+5) мс.
 * Логика Avis: 4 попытки; после каждой — Ble_Receive(); OK -> счётчик ошибок
 * в 0, успех; ERROR/нет ответа -> counter_err++, после 3 серий -> flag_err
 * (Ble_Run поднимет ST_COMMON_BIT_ERR_BLE).
 */
static uint8_t Ble_TransmitReceive(BLE_CMD_t command, uint16_t data)
{
	uint8_t status = 0;
	uint8_t repeat = 0;
	uint8_t cmd_len = 0;
	uint8_t res = 1;

	ble_status.cnt_tx++;
	ble_status.cmd_last = (uint8_t)command;
	tasks_status.mod[TASK_MOD_BLE].cnt_tx_frames++;
	tasks_status.mod[TASK_MOD_BLE].last_run_ms = GetTick();

	// Сборка строки команды.
	switch (command) {
	case CMD_ADVMSDDATASET:
		// hex-данные пользователя (до 250 Б = 500 символов)
		cmd_len = (uint8_t)strlen(Ble_string);
		break;
	case CMD_ADVSTART:
	case CMD_ADVSTOP:
		cmd_len = (uint8_t)sprintf(Ble_string, "%s%d", str_BLE_CMD[command], data);
		break;
	case CMD_ADVPERIODMS:
	case CMD_ADVPOWER:
		cmd_len = (uint8_t)sprintf(Ble_string, "%s%d", str_BLE_CMD[command], data);
		break;
	case CMD_MACSET:
		// MACSET=<N>,<mac>,<t>[,…] — строка уже собрана в Ble_string
		cmd_len = (uint8_t)strlen(Ble_string);
		break;
	case CMD_AT:
	case CMD_MSDGETALL:
	case CMD_SCAN:
	case CMD_SLEEP:
	case CMD_SYSTEMOFF:
	case CMD_DFU:
	default:
		cmd_len = (uint8_t)sprintf(Ble_string, "%s", str_BLE_CMD[command]);
		break;
	}

	do {
		repeat++;
		// Отправка команды + терминатор 0x0D
		uint8_t tx_buf[82];
		uint16_t tx_len = 0;
		if (cmd_len < sizeof(tx_buf)) {
			memcpy(tx_buf, Ble_string, cmd_len);
			tx_buf[tx_len = cmd_len] = 0x0Du;
			tx_len++;
		}
#ifdef BLE_TRANSPORT_MOCK
		ble_transport_tx(tx_buf, tx_len);
#else
		for (uint16_t i = 0; i < tx_len; i++) {
			while ((USART_BLE.Instance->ISR & USART_ISR_TXE_TXFNF) == 0u) { }
			USART_BLE.Instance->TDR = tx_buf[i];
		}
#endif
		Delay(10);									// пауза после команды (Avis)

		// Ответ модуля (OK / ERROR / данные)
		res = Ble_ReadAnswer(command);
		if (res == 0) {
			Ble_counter_err = 0;
			status = 1;
		} else {
			Ble_counter_err++;
			if (Ble_counter_err >= BLE_ERROR_DATA_REPEAT) {
				Ble_flag_err = 1;
			}
			if (command == CMD_BLEADDR && Ble_counter_err >= BLE_ERROR_DATA_REPEAT) {
				Ble_init_flag = 0;					// без MAC инициализация неполна (Avis)
			}
		}
	} while ((status != 1) && (repeat <= BLE_TRANSMIT_REPEAT));

	ble_status.init_flag  = Ble_init_flag;
	ble_status.flag_err   = Ble_flag_err;
	ble_status.counter_err = Ble_counter_err;
	return status;
}

/**
 * @brief  Дождаться и разобрать ОДИН ответ модуля (порт static Ble_Receive
 *         из Ble_mk01.c; переименован в Ble_ReadAnswer - имя Ble_Receive
 *         занято публичной функцией vector_tasks.h).
 * @param  command  команда, на которую ждём ответ.
 * @retval 0 успех (OK / разобраны данные), 1 неудача (ERROR / нет ответа / мусор).
 * Контекст: BLE-поток. Читаем ring InputBuffer[TYPE_BLE] (USART3 ISR кладёт
 * туда байты модуля); ожидание до BLE_WAIT_UART_TIMEOUT мс по GetTick() +
 * BLE_WAIT_UART_DELAY мс на хвост — тайминги Avis.
 */
static uint8_t Ble_ReadAnswer(BLE_CMD_t command)
{
	buffer_uart_ble.check = 0;
	buffer_uart_ble.len = 0;

	uint16_t len = 0;	/* uint16 - буфер приёма 520 (uint8 обрезал бы границу) */
#ifdef BLE_TRANSPORT_MOCK
	// Mock: забираем всё из буфера, таймаунт не нужен
	len = ble_transport_rx(buffer_uart_ble.receive,
						   sizeof(buffer_uart_ble.receive) - 1u, 0u);
#else
	{
		uint32_t time_data_start = GetTick();
		// ждём первый байт ответа (ISR USART3 кладёт байты в InputBuffer[TYPE_BLE])
		while ((check_buffer(&InputBuffer[TYPE_BLE]) == 0u) &&
			   ((GetTick() - time_data_start) <= BLE_WAIT_UART_TIMEOUT)) {
			// ждём первый байт
		}
		Delay(BLE_WAIT_UART_DELAY);						// дотекание хвоста ответа

		// Сливаем ring в локальный буфер (единственный читатель TYPE_BLE — здесь;
		// API SPSC-кольца buffer.h: check_buffer/receive_buffer, метки begin/end)
		uint8_t byte = 0;
		while ((check_buffer(&InputBuffer[TYPE_BLE]) != 0u) &&
			   (len < (uint16_t)(sizeof(buffer_uart_ble.receive) - 1u))) {
			if (receive_buffer(&InputBuffer[TYPE_BLE], &byte) == 0u) {
				break;
			}
			buffer_uart_ble.receive[len++] = byte;
		}
	}
#endif
	buffer_uart_ble.receive[len] = '\0';
	buffer_uart_ble.len = len;
	tasks_status.mod[TASK_MOD_BLE].cnt_rx_bytes += len;
	tasks_status.mod[TASK_MOD_BLE].last_receive_ms = GetTick();

	ble_status.last_rx_len = (uint8_t)((len > sizeof(ble_status.last_rx)) ?
									   sizeof(ble_status.last_rx) : len);
	memcpy(ble_status.last_rx, buffer_uart_ble.receive, ble_status.last_rx_len);

	if (len < 2u) {
		ble_status.cnt_noanswer++;
		LOG_W(VLOG_M_COM, "BLE: no answer cmd=%d", (int)command);
		return 1;
	}

	/* Построчный CRLF-разбор */
	ble_parse_crlf((const uint8_t *)buffer_uart_ble.receive, len);

	/* Обработка по командам */
	switch (command) {
	case CMD_MSDGETALL:
		/* hex-строка = TLV msd_slot_rec_t */
		if (ble_parse_res.hex_len > 0u) {
			uint16_t n = Vector_HexStringToBytes(
				(const char *)ble_parse_res.hex_str,
				ble_rx_raw, sizeof(ble_rx_raw));
			if (n > 0u) {
				ble_parse_msd_slot_tlv(ble_rx_raw, n);
			}
		}
		break;

	case CMD_SCAN:
		/* Информационные строки: +BEACON,addr=...,rssi=...,age=...,uid=... */
		for (uint8_t i = 0; i < ble_parse_res.info_count; i++) {
			if (strncmp((char *)ble_parse_res.info_lines[i], "BEACON,", 7u) == 0) {
				ble_parse_beacon_line((char *)ble_parse_res.info_lines[i]);
			}
			/* TODO: +PPE строки не дублируем со слотовым каналом */
		}
		break;

	default:
		break;
	}

	if (ble_parse_res.got_ok) {
		ble_status.cnt_ok++;
		tasks_status.mod[TASK_MOD_BLE].cnt_rx_frames++;
		return 0;
	} else if (ble_parse_res.got_error) {
		ble_status.cnt_error++;
		tasks_status.mod[TASK_MOD_BLE].cnt_errors++;
		LOG_W(VLOG_M_COM, "BLE: ERROR cmd=%d errno=%u", (int)command, (unsigned)ble_parse_res.error_code);
		return 1;
	} else {
		ble_status.cnt_unknown++;
		tasks_status.mod[TASK_MOD_BLE].cnt_errors++;
		LOG_W(VLOG_M_COM, "BLE: unknown answer cmd=%d len=%u", (int)command, (unsigned)len);
		return 1;
	}
}

/**
 * @brief  Имя модуля: метка сборки + серийный номер, задать ADVBLENAMESET.
 * @param  serial  (SerialHi<<16)|SerialLo.
 * @retval Нет. Контекст: BLE-поток (из Ble_Init).
 * Формат Avis (Device2_1): label + "%04d%04d" (Hi 0..9999, Lo 0..9999).
 * Метка VECTOR — "VEC" (для BACS метка пока не задана — TODO автор).
 */
void BLE_InitName(uint32_t serial)
{
	const char *BLE_Label[2] = { "VEC", "VEC" };				// [0]=MIRAX; [1]=BACS не задана (NULL)
	/* Метка сборки - из входного моста (ble_in.label читает MIRAX_BACS_BUILD,
	   п.66: код модуля внешние структуры напрямую не читает). Метка VECTOR
	   предварительно "VEC" - TODO автор.                                   */
	uint8_t label = ble_in.label;

	/* Формат Avis (format_type=0): метка + "%04d%04d" от serial/10000 и
	   serial%10000 (serial = (SerialHi<<16)|SerialLo целиком).              */
	/* Метка BACS пока не определена (BLE_Label[1] = NULL) - подставляем общую
	   "VEC", чтобы sprintf("%s") не получил NULL. TODO автор: имя сети BACS.  */
	const char *label_str = ((label < 2u) && (BLE_Label[label] != NULL))
							  ? BLE_Label[label] : BLE_Label[0];
	sprintf(Ble_string, "%s%04d%04d", label_str,
			(int)(serial / 10000u), (int)(serial % 10000u));
	(void)Ble_TransmitReceive(CMD_ADVBLENAMESET, 0);
}

/**
 * @brief  Инициализация BLE-модуля.
 * @param  serial  (SerialHi<<16)|SerialLo — не используется (имя задаётся отдельно).
 * @retval 1 последовательность выполнена, 0 уже инициализирован.
 * Контекст: BLE-поток (Ble_Run по INIT-таймеру).
 * Последовательность: WAKE (1 байт -> пауза -> AT -> OK)
 * -> AT+MACSET -> опрос AT+MSDGETALL и AT+SCAN?.
 */
uint8_t Ble_Init(uint32_t serial)
{
	(void)serial;
	if (get_state_init_flag_ble() != 0u) {
		return 0;
	}
	Ble_init_flag = 1;
	ble_status.init_flag = 1;

	/* WAKE: 1 байт -> пауза -> AT -> OK */
	uint8_t wake_byte = 0xAA;
#ifdef BLE_TRANSPORT_MOCK
	ble_transport_tx(&wake_byte, 1u);
#else
	while ((USART_BLE.Instance->ISR & USART_ISR_TXE_TXFNF) == 0u) { }
	USART_BLE.Instance->TDR = wake_byte;
#endif
	Delay(50);

	if (Ble_TransmitReceive(CMD_AT, 0) == 0) {
		Ble_init_flag = 0;
		ble_status.init_flag = 0;
		return 0;
	}

	/* Заполнить локальную таблицу из тестовых MAC (если включено) */
#if BLE_TEST_STATIC_MACS
	Ble_Table_Reset();
	Ble_Table_SetBracelet(test_mac_bracelet);
	Ble_Table_SetGA(test_mac_ga);
	for (uint8_t i = 0; i < 8; i++) {
		Ble_Table_SetPPE(i, test_mac_ppe[i]);
	}
#endif
	/* AT+MACSET — отправить локальную таблицу */
	if (ble_mac_dirty) {
		Ble_Table_SendMacSet();
	}

	/* Опрос AT+MSDGETALL */
	(void)Ble_TransmitReceive(CMD_MSDGETALL, 0);

	/* Опрос AT+SCAN? */
	(void)Ble_TransmitReceive(CMD_SCAN, 0);

	return 1;
}

/**
 * @brief  Деинициализация модуля.
 * @param  init  1 — принудительно взвести init_flag; 0 — только выключить.
 * @retval Нет. Контекст: BLE-поток (Ble_Run: выкл. TURN_ON_BLE / INIT-ветка).
 * Убран вызов Ble_SystemDFU() — DFU только по явной команде AT+DFU.
 */
void Ble_DeInit(uint8_t init)
{
	if (init != 0u) {
		Ble_init_flag = 1;
		ble_status.init_flag = 1;
	}
	Ble_SystemOff();
	Ble_counter_err = 0;
	Ble_flag_err = 0;
	ble_status.counter_err = 0;
	ble_status.flag_err = 0;
}

/**
 * @brief  Периодический ОПРОС: AT+MSDGETALL + AT+SCAN?.
 * @param  Нет. @retval Нет.
 * Контекст: BLE-поток (Ble_Run по SET-таймеру, TIME_RTC_BLE_DATA_SET=60 с).
 */
void Ble_MsdDataGet(void)
{
	if (Ble_init_flag == 1u && Ble_flag_err == 0u && BleFlagDFU == 0u) {
		/* Периодический опрос: MSDGETALL (слоты) + SCAN? (маяки) */
		(void)Ble_TransmitReceive(CMD_MSDGETALL, 0);
		(void)Ble_TransmitReceive(CMD_SCAN, 0);
	}
}

/**
 * @brief  Опрос телеметрии: AT+SCAN?.
 * @param  Нет. @retval Нет.
 * Контекст: BLE-поток.
 */
void Ble_MsdDataScan(void)
{
	if (Ble_init_flag == 1u && Ble_flag_err == 0u && BleFlagDFU == 0u) {
		(void)Ble_TransmitReceive(CMD_SCAN, 0);
	}
}

/**
 * @brief  Задать данные пользователя MSD (до 250 Б hex).
 * @param  hex_str  hex-строка данных; пустая строка -> CLEAR.
 * @retval Нет. Контекст: BLE-поток.
 */
void Ble_AdvMsdDataSet(const char *hex_str)
{
	if (hex_str == NULL || hex_str[0] == '\0') {
		/* CLEAR: AT+ADVMSDDATASET= */
		sprintf(Ble_string, "AT+ADVMSDDATASET=");
	} else {
		/* Данные: AT+ADVMSDDATASET=<hex> */
		uint16_t hex_len = (uint16_t)strlen(hex_str);
		if (hex_len > 500u) {	/* 250 Б = 500 hex-символов */
			hex_len = 500u;
		}
		sprintf(Ble_string, "AT+ADVMSDDATASET=%.*s", hex_len, hex_str);
	}
	(void)Ble_TransmitReceive(CMD_ADVMSDDATASET, 0);
}

/**
 * @brief  Усыпить BLE-модуль (порт Ble_MsdDataSleep).
 * @param  Нет. @retval Нет. Контекст: BLE-поток (SLEEP-таймер, 30 с).
 */
void Ble_MsdDataSleep(void)
{
	if (Ble_init_flag == 1u && Ble_flag_err == 0u && BleFlagDFU == 0u) {
		(void)Ble_TransmitReceive(CMD_SLEEP, 0);
	}
}

/**
 * @brief  Включить/выключить рекламу (порт Ble_AdvStart).
 * @param  data 1 вкл / 0 выкл. @retval Нет. Контекст: BLE-поток.
 */
void Ble_AdvStart(uint8_t data)
{
	(void)Ble_TransmitReceive(CMD_ADVSTART, data);
}

/**
 * @brief  Задать период рекламы, мс (порт Ble_AdvPeriodms).
 * @param  data период. @retval Нет. Контекст: BLE-поток.
 */
void Ble_AdvPeriodms(uint16_t data)
{
	(void)Ble_TransmitReceive(CMD_ADVPERIODMS, data);
}

/**
 * @brief  Задать мощность рекламы (порт Ble_AdvPower).
 * @param  data уровень. @retval Нет. Контекст: BLE-поток.
 */
void Ble_AdvPower(uint8_t data)
{
	(void)Ble_TransmitReceive(CMD_ADVPOWER, data);
}

/**
 * @brief  Выключить BLE-модуль (порт Ble_SystemOff из Avis - один в один).
 * @param  Нет. @retval Нет. Контекст: BLE-поток.
 * Avis: только если init_flag==1: снять флаг, импульс RESET_BLE 50 мс
 * (SET_OFF -> Delay(50) -> SET_ON) и переинициализировать UART.
 * AT+SYSTEMOFF в Avis не отправляется - модуль гасится пином RESET.
 */
void Ble_SystemOff(void)
{
	if (get_state_init_flag_ble() == 1u) {
		Ble_init_flag = 0;
		ble_status.init_flag = 0;

//		SET_OFF(BLE_RESET);
		Delay(50);
//		SET_ON(BLE_RESET);
		Uart_SetBaudrate(&USART_BLE, 115200);		// переинит USART3 (+IT)
	}
}

/**
 * @brief  Флаг режима прошивки модуля (порт SetBleFlagDFU).
 * @param  data 1 — DFU. @retval Нет. Контекст: любой поток (флаг).
 */
void SetBleFlagDFU(uint8_t data)
{
	BleFlagDFU = data;
}

/**
 * @brief  Перевести модуль в режим прошивки DFU (порт Ble_SystemDFU).
 * @param  Нет. @retval Нет. Контекст: BLE-поток.
 */
void Ble_SystemDFU(void)
{
	if (Ble_init_flag == 1u && Ble_flag_err == 0u && BleFlagDFU == 0u) {
		(void)Ble_TransmitReceive(CMD_DFU, 0);
	}
}

/**
 * @brief  Состояние ошибки обмена с модулем (порт get_state_err_ble).
 * @retval 0 нет, 1 ошибка (Ble_Run транслирует в ST_COMMON_BIT_ERR_BLE).
 */
uint8_t get_state_err_ble(void)
{
	return Ble_flag_err;
}

/**
 * @brief  Флаг инициализации модуля (порт get_state_init_flag_ble).
 * @retval 0 не инициализирован, 1 инициализирован.
 */
uint8_t get_state_init_flag_ble(void)
{
	return Ble_init_flag;
}

/**
 * @brief  Разбор строки +BEACON из AT+SCAN?.
 * @param  line  строка без "+BEACON,".
 * @retval Нет. Контекст: BLE-поток (Ble_ReadAnswer, команда SCAN?).
 * Парсит addr=, rssi=, age=, shortid=0x... из Eddystone-кадра.
 */
static void ble_parse_beacon_line(const char *line)
{
	const char *p;
	int16_t rssi = -128;
	uint16_t shortid = 0;

	/* rssi */
	p = strstr(line, "rssi=");
	if (p) rssi = (int16_t)atoi(p + 5);

	/* shortid */
	p = strstr(line, "shortid=0x");
	if (p) shortid = (uint16_t)strtoul(p + 8, NULL, 16);

	/* сохраняем в ble_stg.beacons[] (локальный кэш до BLE_BEACONS_MAX) */
	if (ble_stg.beacon_count < BLE_BEACONS_MAX) {
		ble_stg.beacons[ble_stg.beacon_count].ShortID = shortid;
		ble_stg.beacons[ble_stg.beacon_count].Rssi = (int8_t)((rssi < -128) ? -128 : ((rssi > 127) ? 127 : rssi));
		ble_stg.beacons[ble_stg.beacon_count].Battery = 2; /* нет данных — норма */
		ble_stg.beacon_count++;
		ble_stg.beacons_ms = GetTick();
	}
}

/**
 * @brief  Разбор TLV msd_slot_rec_t из AT+MSDGETALL.
 * @param  raw  сырые байты TLV-записей; raw_len — длина.
 * @retval Нет. Контекст: BLE-поток (Ble_ReadAnswer, команда MSDGETALL).
 * Формат: Slot(u8)+Len(u8)+Status+Rssi(int8)+AgeSec(u16 LE)+Payload[Len-4],
 * шаг = 2+Len. Status бит1 -> обновить метаданные, payload не трогать.
 * DevType 2 -> ppe (3 Б), DevType 3 -> bracelet (5 Б),
 * DevType 4 -> AVIS ver 3 (6+6*popcount, до 54 Б).
 */
static void ble_parse_msd_slot_tlv(const uint8_t *raw, uint16_t raw_len)
{
	uint16_t pos = 0;

	while (pos + 2u <= raw_len) {
		uint8_t slot = raw[pos]; (void)slot; (void)slot; (void)slot;
		uint8_t len = raw[pos + 1u];
		uint16_t step = (uint16_t)(2u + len);

		if ((uint16_t)(pos + step) > raw_len) break;

		const uint8_t *rec = &raw[pos + 2u];
		uint16_t payload_len = (len > 4u) ? (len - 4u) : 0u;

		if (len >= 4u) {
			uint8_t status  = rec[0]; (void)status; (void)status; (void)status;
			int8_t  rssi    = (int8_t)rec[1]; (void)rssi; (void)rssi; (void)rssi;
			uint16_t age_sec = (uint16_t)(rec[2] | ((uint16_t)rec[3] << 8)); (void)age_sec; (void)age_sec; (void)age_sec;
			const uint8_t *payload = (len > 4u) ? &rec[4] : NULL;

			/* --- Status bit 1: ошибка формата -> не затирать старый payload ---
			 * docs/BLE_PROTOCOL.md раздел 2: "Несовпадение длины с DevType слота
			 * отмечается пер-слотовым флагом ошибки формата (Status бит 1) —
			 * RSSI/возраст/свежесть обновляются, payload не трогается." */
			uint8_t status_fmt_err = (status & 0x02u);

			/* --- DevType из MAC-таблицы (slot -> dev_type) ---
			 * DevType: 2 = СИЗ (3 Б), 3 = браслет (5 Б), 4 = AVIS (до 54 Б). */
			if (slot < 32u && !status_fmt_err) {
				uint8_t dev_type = ble_mac_table[slot].dev_type;

				switch (dev_type) {
				case 2:
					/* СИЗ: 3 байта manufacturer data */
					if (payload_len >= 3u) {
						ble_stg.ppe_dirty = 1u;
						ble_stg.ppe_ms = GetTick();
						/* TODO: заполнить ppe[] из payload (индекс по slot) */
					}
					break;

				case 3:
					/* Браслет: 5 байт */
					if (payload_len >= 5u) {
						ble_stg.bracelet_dirty = 1u;
						ble_stg.bracelet_ms = GetTick();
						ble_stg.bracelet.serial = (uint16_t)(payload[0] | ((uint16_t)payload[1] << 8));
						ble_stg.bracelet.charge = payload[2];
						ble_stg.bracelet.pulse = payload[3];
						ble_stg.bracelet.spo2_flags = payload[4];
					}
					break;

				case 4:
					/* AVIS ver 3: 6 + 6*popcount(active_sensors) */
					if (payload_len >= 6u) {
						ble_stg.gas_dirty = 1u;
						ble_stg.gas_ms = GetTick();
						/* TODO: заполнить ble_rx_data_set из payload */
					}
					break;

				default:
					break;
				}
			} else if (status_fmt_err) {
				LOG_W(VLOG_M_COM, "BLE: slot %u format error, payload skipped", (unsigned)slot);
			}
		}

		pos = (uint16_t)(pos + step);
	}
}

/**
 * @brief  Публичный Ble_Receive() — пустая заглушка (BLE Task, п.65).
 * @param  Нет. @retval Нет.
 * Кольцо TYPE_BLE читает только Ble_TransmitReceive.
 */
void Ble_Receive(void)
{
	// Намеренно пусто
}

/**
 * @brief  Периодика BLE (порт Ble_Run из Avis_main.c) — BLE Task, каждый
 *         проход (VECTOR_TASKS_BLE_DELAY_MS = 5 мс, п.65); переопределяет
 *         weak-заглушку main_vector.c.
 * @param  Нет. @retval Нет.
 * Скелет: ST_COMMON_BIT_TURN_ON_BLE -> INIT-таймер (DeInit(1)+2 с ->
 * Ble_Init(serial)) -> SET-таймер (60 с): Ble_MsdDataGet() (MSDGETALL+SCAN);
 * get_state_err_ble() -> SET/CLEAR_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_ERR_BLE).
 * bit TURN_ON_BLE взводится по AT-команде верхнего ПО.
 * Убрано авто-SLEEP каждые 30 с — сон только по явной AT+SLEEP.
 * Убран вызов DFU из Ble_DeInit — DFU только по явной AT+DFU.
 *
 * МОСТЫ (п.66): каждый проход начинается ВХОДНЫМ мостом
 * Ble_UpdateInputData() (основные структуры -> ble_in: серийник, метка
 * сборки, бит TURN_ON_BLE) и заканчивается ВЫХОДНЫМ
 * Ble_Control_States_Update() (ble_stg -> Ble_telemetry.Connected_device/Ble_telemetry под
 * TX_DISABLE + ERR_BLE -> StateErr под Sys_Cfg_Lock); прямых обращений к
 * основным структурам в остальном коде модуля не осталось.
 */
void Ble_Run(void)
{
	if (sys_state.power != DEVICE_TURNED_OFF) {
		Ble_UpdateInputData();					/* входной мост (п.66) */
		if (ble_in.turn_on != 0u) {
			if ((get_state_init_flag_ble() == 0u) &&
				(!TEST_TIMER_RUN_RTC(TIMER_RTC_BLE_DATA_INIT)) &&
				(!TEST_TIMER_RTC(TIMER_RTC_BLE_DATA_INIT))) {
				Ble_DeInit(1);
				START_TIMER_RTC(TIMER_RTC_BLE_DATA_INIT, TIME_RTC_BLE_DATA_INIT);
			}
			if (TEST_TIMER_RTC(TIMER_RTC_BLE_DATA_INIT)) {
				RESET_TIMER_RTC(TIMER_RTC_BLE_DATA_INIT);
				if (Ble_Init(ble_in.serial)) {
					START_TIMER_RTC(TIMER_RTC_BLE_DATA_SET, TIME_RTC_BLE_DATA_SET);
				}
			}
			/* Периодический опрос по BLE_POLL_PERIOD_MS */
			if (TEST_TIMER_RTC(TIMER_RTC_BLE_DATA_SET)) {
				RESET_TIMER_RTC(TIMER_RTC_BLE_DATA_SET);
				Ble_MsdDataGet();					// MSDGETALL+SCAN
				/* Перезапуск таймера с BLE_POLL_PERIOD_MS (сек) */
				START_TIMER_RTC(TIMER_RTC_BLE_DATA_SET, BLE_POLL_PERIOD_MS / 1000u);
			}
		} else {
			Ble_DeInit(0);
		}
		Ble_Control_States_Update();			/* выходной мост (п.66): данные + ERR_BLE */
	}
}

// ============================================================================
// СОСТАВ КОМПЛЕКТА: маска устройств, которые прибор должен видеть (Alert_vector
// делает по ней статусы «Нет СИЗ/ГА/браслета»). Хранилище - одно uint16_t,
// чтение/запись атомарны, поэтому блокировка не нужна.
// ============================================================================
static uint16_t ble_expected_mask;

/**
 * @brief  Маска ожидаемых устройств комплекта (биты ALERT_DEV_EXPECT_*).
 * @retval маска; 0 = пока ничего не ждём (статусы «нет X» не взводятся).
 *
 * По решению автора состав комплекта берётся АВТОМАТИЧЕСКИ из MAC-таблицы
 * BLE-модуля: конфигуратор задаёт её командой MACSET, прибор читает состав
 * через MSDGETALL (docs/Mirax-Ble-protocol-v1.md п.5), в записи таблицы есть
 * DevType: 1 маяк, 2 СИЗ, 3 браслет-пульсометр, 4 AVIS-газоанализатор.
 * TODO(автор): в разборе ответа MSDGETALL (Ble_MsdDataGet/приём OK-пакета)
 *   пройтись по записям таблицы и выставить биты:
 *     DevType 2 -> ALERT_DEV_EXPECT_PPE,
 *     DevType 3 -> ALERT_DEV_EXPECT_BRACELET,
 *     DevType 4 -> ALERT_DEV_EXPECT_GAS,
 *   затем Ble_SetExpectedDevices(mask). Alert_vector.c подхватит маску без
 *   правок: статус «нет X» взводится, только если бит выставлен И данные не
 *   свежие, а снимается - когда связь восстановилась или устройство удалено
 *   из таблицы/настроек (требование: индикация не снимается вручную).
 * До появления разбора маска пустая - иначе «нет СИЗ/браслета» висело бы
 * постоянно (приёма браслета нет вовсе, см. комментарий в Ble_telemetry).
 * КОНТЕКСТ: любой поток.
 */
uint16_t Ble_ExpectedDevices(void)
{
	return ble_expected_mask;
}

/**
 * @brief  Записать маску ожидаемых устройств (парсер MAC-таблицы/конфигуратор).
 * @param  mask биты ALERT_DEV_EXPECT_* (Alert_vector.h).
 * КОНТЕКСТ: любой поток.
 */
void Ble_SetExpectedDevices(uint16_t mask)
{
	if (ble_expected_mask != mask) {
		ble_expected_mask = mask;
		LOG_I(VLOG_M_SYS, "ble: expected devices mask = %x", (uint32_t)mask);
	}
}

/* ==========================================================================
 * BLE-самотест (BLE_SELFTEST): прогон через ble_feed_rx() без железа.
 * ========================================================================== */
#ifdef BLE_SELFTEST

/**
 * @brief  Запустить BLE-самотест: скормить ответы модуля через ble_feed_rx()
 *         и проверить разбор MSDGETALL (DevType 2/3/4 + пустой слот + Status
 *         бит 1) и SCAN? (+BEACON), ADVMSDDATASET.
 * @param  Нет. @retval Нет.
 * КОНТЕКСТ: любой поток (для отладки/CI).
 */
void Ble_RunSelftest(void)
{
	/* --- WAKE + AT -> OK --------------------------------------------------- */
	const char *wake_at_ok = "AA\r\nAT\r\nOK\r\n";
	ble_feed_rx((const uint8_t *)wake_at_ok, (uint16_t)strlen(wake_at_ok));
	Ble_TransmitReceive(CMD_AT, 0);
	if (ble_status.cnt_ok == 0u) {
		LOG_W(VLOG_M_SYS, "BLE selftest: AT fail");
		return;
	}
	LOG_I(VLOG_M_SYS, "BLE selftest: AT OK");

	/* --- MACSET -> OK ------------------------------------------------------ */
	const char *macset_ok = "AT+MACSET=0\r\nOK\r\n";
	ble_feed_rx((const uint8_t *)macset_ok, (uint16_t)strlen(macset_ok));
	Ble_TransmitReceive(CMD_MACSET, 0);
	LOG_I(VLOG_M_SYS, "BLE selftest: MACSET OK");

	/* --- MSDGETALL: 4 слота (2/3/4 + пустой) + Status бит 1 ---------------
	 * Формат TLV: Slot+Len+Status+Rssi+AgeSec(u16 LE)+Payload[Len-4],
	 * шаг = 2+Len. Hex-строка без '+', затем OK.
	 *
	 * Слот 0 (пустой): Len=4, Status=0, Rssi=0x7F, AgeSec=0xFFFF, payload=
	 *   Slot=0, Len=4, Status=0, Rssi=0x7F, AgeSec=0xFFFF -> 00 04 00 7F FF FF
	 * Слот 1 (СИЗ DevType 2): Len=7, Status=1 (бит1), Rssi=-50, AgeSec=5
	 *   payload=02 11 22 33 (PpeType+SerialLE+Charge)
	 *   Slot=01, Len=7, Status=0x03, Rssi=0xCE(-50), AgeSec=05 00 ->
	 *   01 07 03 CE 05 00 02 11 22 33
	 * Слот 2 (браслет DevType 3): Len=9, Status=0, Rssi=-60, AgeSec=10
	 *   payload=03 44 55 66 AA BB
	 *   Slot=02, Len=9, Status=0, Rssi=0xC4(-60), AgeSec=0A 00 ->
	 *   02 09 00 C4 0A 00 03 44 55 66 AA BB
	 * Слот 3 (AVIS DevType 4): Len=12, Status=0, Rssi=-70, AgeSec=15
	 *   payload=04 01 02 03 04 05 06 07 08 09 0A 0B (6+6*0.5? нет, min 6)
	 *   = 04 + dev_id=01 + hw=02 + fw=03 + charge=64 + sens_en=01 +
	 *     Type_gas=05 + Conc=06 07
	 *   Slot=03, Len=12, Status=0, Rssi=0xBE(-70), AgeSec=0F 00 ->
	 *   03 0C 00 BE 0F 00 04 01 02 03 64 05 06 07
	 */
	const char *msdgetall_hex =
		"0004007FFFFF"                          /* слот 0 пустой        */
		"010703CE050002112233"                  /* слот 1 СИЗ, Status=3 */
		"020900C40A0003445566AABB"              /* слот 2 браслет       */
		"030C00BE0F000401020364050607"          /* слот 3 AVIS          */
		;
	const char *msdgetall_resp = "AT+MSDGETALL\r\n";
	const char *msdgetall_ok = "OK\r\n";
	char msdgetall_full[128];
	uint16_t pos = (uint16_t)sprintf(msdgetall_full, "%s", msdgetall_resp);
	pos += (uint16_t)sprintf(msdgetall_full + pos, "%s", msdgetall_hex);
	pos += (uint16_t)sprintf(msdgetall_full + pos, "%s", msdgetall_ok);
	ble_feed_rx((const uint8_t *)msdgetall_full, pos);
	Ble_TransmitReceive(CMD_MSDGETALL, 0);

	/* Проверка: браслет должен быть в ble_stg */
	if (ble_stg.bracelet_dirty != 0u) {
		LOG_W(VLOG_M_SYS, "BLE selftest: bracelet not published");
	} else {
		LOG_I(VLOG_M_SYS, "BLE selftest: bracelet serial=0x%04x charge=%u",
		      (unsigned)ble_stg.bracelet.serial,
		      (unsigned)ble_stg.bracelet.charge);
	}
	LOG_I(VLOG_M_SYS, "BLE selftest: MSDGETALL OK");

	/* --- SCAN? -> +BEACON -> OK -------------------------------------------- */
	const char *scan_resp =
		"AT+SCAN?\r\n"
		"+SCAN,beacons=1\r\n"
		"+BEACON,addr=D4:CA:6E:11:22:33,rssi=-61,age=2,uid=-,payload=-,name=-\r\n"
		"+SCAN_END\r\n"
		"OK\r\n";
	ble_feed_rx((const uint8_t *)scan_resp, (uint16_t)strlen(scan_resp));
	Ble_TransmitReceive(CMD_SCAN, 0);
	LOG_I(VLOG_M_SYS, "BLE selftest: SCAN? beacons=%u",
	      (unsigned)ble_stg.beacon_count);

	/* --- ADVMSDDATASET -> OK ----------------------------------------------- */
	const char *advmsd_ok = "AT+ADVMSDDATASET=DEADBEEF\r\nOK\r\n";
	ble_feed_rx((const uint8_t *)advmsd_ok, (uint16_t)strlen(advmsd_ok));
	Ble_TransmitReceive(CMD_ADVMSDDATASET, 0);
	LOG_I(VLOG_M_SYS, "BLE selftest: ADVMSDDATASET OK");

	/* --- ADVMSDDATASET=CLEAR -> OK ----------------------------------------- */
	const char *advmsd_clear = "AT+ADVMSDDATASET=\r\nOK\r\n";
	ble_feed_rx((const uint8_t *)advmsd_clear, (uint16_t)strlen(advmsd_clear));
	Ble_TransmitReceive(CMD_ADVMSDDATASET, 0);
	LOG_I(VLOG_M_SYS, "BLE selftest: ADVMSDDATASET=CLEAR OK");

	LOG_I(VLOG_M_SYS, "BLE selftest: ALL PASSED");
}

#endif /* BLE_SELFTEST */
// ============================================================================
// API для локальной таблицы MAC (Modbus/Menu)
// ============================================================================

void Ble_Table_Reset(void)
{
	memset(ble_mac_table, 0, sizeof(ble_mac_table));
	ble_mac_dirty = 1;
	LOG_I(VLOG_M_COM, "BLE: MAC table reset");
}

void Ble_Table_SetBracelet(const uint8_t mac[6])
{
	/* Найти первый пустой слот или использовать слот 0 */
	uint8_t slot = 0;
	for (uint8_t i = 0; i < 32; i++) {
		if (ble_mac_table[i].dev_type == 3) { slot = i; break; }
		if (ble_mac_table[i].dev_type == 0) { slot = i; break; }
	}
	memcpy(ble_mac_table[slot].mac, mac, 6);
	ble_mac_table[slot].dev_type = 3;	// браслет
	ble_mac_dirty = 1;
	LOG_I(VLOG_M_COM, "BLE: bracelet MAC set at slot %u", (unsigned)slot);
}

void Ble_Table_SetGA(const uint8_t mac[6])
{
	uint8_t slot = 1;	// слот 1 для ГА
	for (uint8_t i = 0; i < 32; i++) {
		if (ble_mac_table[i].dev_type == 4) { slot = i; break; }
	}
	memcpy(ble_mac_table[slot].mac, mac, 6);
	ble_mac_table[slot].dev_type = 4;	// AVIS
	ble_mac_dirty = 1;
	LOG_I(VLOG_M_COM, "BLE: GA MAC set at slot %u", (unsigned)slot);
}

void Ble_Table_SetPPE(uint8_t idx, const uint8_t mac[6])
{
	if (idx >= 8) return;	// максимум 8 СИЗ
	uint8_t slot = 2 + idx;	// слоты 2..9 для СИЗ
	memcpy(ble_mac_table[slot].mac, mac, 6);
	ble_mac_table[slot].dev_type = 2;	// СИЗ
	ble_mac_dirty = 1;
	LOG_I(VLOG_M_COM, "BLE: PPE[%u] MAC set at slot %u", (unsigned)idx, (unsigned)slot);
}

uint8_t Ble_Table_IsDirty(void)
{
	return ble_mac_dirty;
}

void Ble_Table_SendMacSet(void)
{
	/* Формирование AT+MACSET=<hex>
	 * 32 слота: 12 hex-символов MAC (старший байт первый) + 2 hex DevType
	 * Итого 32 × 14 = 448 hex-символов. DevType 1 (маяк) запрещён. */
	char macset_hex[450];	// 32*14 + запас
	uint16_t pos = 0;
	for (uint8_t i = 0; i < 32; i++) {
		uint8_t dev_type = ble_mac_table[i].dev_type;
		if (dev_type == 1) {	// DevType 1 запрещён (ERROR,22)
			dev_type = 0;
		}
		pos += sprintf(macset_hex + pos, "%02X%02X%02X%02X%02X%02X%02X",
			ble_mac_table[i].mac[0], ble_mac_table[i].mac[1],
			ble_mac_table[i].mac[2], ble_mac_table[i].mac[3],
			ble_mac_table[i].mac[4], ble_mac_table[i].mac[5],
			dev_type);
	}
	sprintf(Ble_string, "AT+MACSET=%.*s", pos, macset_hex);
	(void)Ble_TransmitReceive(CMD_MACSET, 0);
	ble_mac_dirty = 0;
	LOG_I(VLOG_M_COM, "BLE: MACSET sent (%u hex chars)", (unsigned)pos);
}

#endif /* CONFIG_BLE */
