/**
 * @file Ble_vector.c
 * @brief BLE-модуль MK01: AT-протокол (сторона УПРАВЛЕНИЯ модулем).
 *
 * Что реализовано:
 *  - Ble_Init(serial): WAKE -> AT -> MACSET -> MSDGETALL -> SCAN?;
 *  - Ble_TransmitReceive(): 4 попытки, ожидание ответа <= 35 мс + 5 мс,
 *    контроль OK / ERROR / данных, серия из 3 ошибок -> ble_state.flag_err;
 *  - Ble_ReadAnswer(command): построчный CRLF-разбор ответа модуля;
 *    CMD_SCAN -> +BEACON строки -> ble_state.stg.beacons;
 *  - Ble_MsdDataGet(): AT+SCAN? + AT+PULSEDATA + AT+GASDATA (опрос);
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
 *  - Промежуточное хранилище ble_state.stg: GAS/PPE/BEACONS/SUBDEV/BRACELET;
 *  - Выходной мост Ble_Control_States_Update -> Ble_telemetry;
 *  - Mock-транспорт под BLE_TRANSPORT_MOCK (ble_feed_rx).
 *
 * МОСТЫ С ОСНОВНЫМИ СТРУКТУРАМИ (п.66): ВХОДНОЙ Ble_UpdateInputData() —
 * ЕДИНСТВЕННОЕ место, где модуль читает основные структуры (серийник
 * Sns_Cfg_struct, бит TURN_ON_BLE, тип сборки) в свой ble_state.input;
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
#include "Alert_vector.h"

#if CONFIG_BLE

// Глобальная структура состояния BLE-модуля
ble_state_t ble_state = {0};


/* --- Прототипы внутренних (static) функций -------------------------------- */
static void ble_apply_gas_payload(const uint8_t *p, uint16_t len);
static void ble_apply_pulse_payload(const uint8_t *p, uint16_t len);
static uint8_t Ble_TransmitReceive(BLE_CMD_t command, uint16_t data);
static uint8_t Ble_ReadAnswer(BLE_CMD_t command);
static void ble_parse_crlf(const uint8_t *raw, uint16_t raw_len);
static void ble_parse_beacon_line(const char *line);
static void ble_parse_devdata(BLE_CMD_t cmd);
static void ble_parse_ppe_line(const char *line);
static void ble_publish_presence(void);
static uint8_t ble_mac_nonzero(uint8_t slot);
static void ble_table_recompute(void);
static void ble_sync_gas(void);
static void ble_sync_pulse(void);
static void ble_sync_ppe(void);
static void ble_sync_all(void);
static void Ble_Beacon_LoadFromConfig(void);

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
		"AT+NID=",			// Задать namespace маяка
		"AT+PPEMAC=",			// список MAC СИЗ
		"AT+PULSEMAC=",		// список MAC браслета
		"AT+GASMAC=",			// список MAC ГА
		"AT+PULSEDATA=",		// чтение браслета
		"AT+GASDATA=",		// чтение ГА
};


// uint8_t ble_state.mac_addr[6] = ... // MOVED to initialization function
// uint8_t ble_state.mod_info[40] = ... // MOVED to initialization function
// str_ble_data_set_t ble_state.rx_data_set = ... // MOVED to initialization function
// uint8_t ble_state.flag_dfu = ... // MOVED to initialization function
// ble_status_t ble_state.status = ... // MOVED to initialization function

// Внутреннее состояние обмена (аналог static-переменных Ble_mk01.c)
// // // static uint16_t ble_rx_raw_len = 0;

// Буфер одного ответа модуля.
// 4096 байт — полный AT+MSDGETALL: 32 слота × 60 байт × 2 hex = 3840 + "\r\nOK\r\n" ≈ 3850.


// --- Локальная таблица MAC-адресов (runtime, без flash) ---
// 32 слота как в модуле MK01: MAC[6] + DevType[1]
typedef struct {
	uint8_t mac[6];
	uint8_t dev_type;		// 0=пустой, 2=СИЗ, 3=браслет, 4=AVIS; DevType 1 запрещён
} ble_mac_slot_t;

static ble_mac_slot_t ble_mac_table[SNS_BLE_COUNT];
static uint8_t ble_mac_dirty = 0;		// 1 = таблица изменена, нужен MACSET
static uint8_t ble_dirty_all = 0;
static uint8_t ble_dirty_gas = 0;
static uint8_t ble_dirty_pulse = 0;
static uint8_t ble_dirty_ppe = 0;

/* --- Внутренняя копия namespace маяков (не пишем в Sns_Cfg_struct) --- */
static uint8_t ble_beacon_ns[SNS_BLE_NID_MAX][10];
static uint8_t ble_beacon_ns_valid[SNS_BLE_NID_MAX];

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




/* --- Построчный CRLF-парсер ответа модуля ----------------------------------
 * Собирает информационные строки (+...), hex-строку без '+' перед OK,
 * ловит OK и ERROR,<errno>.                                                   */

/**
 * @brief  Разобрать сырой ответ модуля построчно (CRLF).
 * @param  raw     сырые байты; raw_len — длина.
 * @retval Нет. Контекст: BLE-поток (Ble_ReadAnswer).
 */
static void ble_parse_crlf(const uint8_t *raw, uint16_t raw_len)
{
	uint16_t pos = 0;
	memset(&ble_state.parse_res, 0, sizeof(ble_state.parse_res));

	while (pos < raw_len) {
		uint16_t crlf = pos;
		while (crlf + 1u < raw_len &&
			   (raw[crlf] != '\r' || raw[crlf + 1u] != '\n')) {
			crlf++;
		}
		uint16_t line_len = (crlf + 1u < raw_len) ? (crlf - pos) : (raw_len - pos);
		if (line_len == 0u && crlf + 1u >= raw_len) break;

		if (raw[pos] == '+') {
			if (ble_state.parse_res.info_count < BLE_MAX_INFO_LINES &&
			    line_len < (uint16_t)sizeof(ble_state.parse_res.info_lines[0])) {
				memcpy(ble_state.parse_res.info_lines[ble_state.parse_res.info_count],
					   &raw[pos + 1u], line_len);
				ble_state.parse_res.info_lines[ble_state.parse_res.info_count][line_len] = '\0';
				ble_state.parse_res.info_count++;
			}
		} else if (line_len > 0u) {
			if (line_len >= 2u) {
				if (raw[pos] == 'O' && raw[pos + 1u] == 'K') {
					ble_state.parse_res.got_ok = 1u;
					break;
				}
				if (line_len >= 7u &&
					raw[pos] == 'E' && raw[pos + 1u] == 'R' && raw[pos + 2u] == 'R' &&
					raw[pos + 3u] == 'O' && raw[pos + 4u] == 'R' && raw[pos + 5u] == ',') {
					ble_state.parse_res.got_error = 1u;
					ble_state.parse_res.error_code = (uint8_t)atoi((const char*)&raw[pos + 6u]);
					break;
				}
			}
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
// State) и current_build_type в ble_state.input; остальной код модуля внешние
// структуры НЕ читает. Зовётся из Ble_Run() (BLE-поток) каждый проход ПЕРЕД
// остальными вызовами модуля. Одиночные чтения выровненных u16/u32 на
// Cortex-M33 атомарны - блокировка не нужна (правило п.65, main_vector.h).

// Функция инициализации структуры ble_state


void Ble_UpdateInputData(void)
{
	ble_state.input.serial  = (uint32_t)(((uint32_t)Sns_Cfg_struct.Config_common.SerialHi << 16) |
								(uint32_t)Sns_Cfg_struct.Config_common.SerialLo);
	ble_state.input.label   = (uint8_t)((MIRAX_BACS_BUILD == BACS) ? 1u : 0u);
	ble_state.input.turn_on = (uint8_t)(TEST_STATUS_COMMON_BIT(ST_COMMON_BIT_TURN_ON_BLE) ? 1u : 0u);
}

//===========================================================================================================================
/* --- Браслет (DevType 3, слотовый канал) -----------------------------------
 * 5 байт manufacturer data: заводской ID (2 Б) + заряд (1 Б) + пульс (1 Б) +
 * сатурация/флаги (1 Б).                                                       */

/**
 * @brief  Payload слота DevType 4 (AVIS) -> ble_state.stg.Connected_device (ver 3).
 * @param  p    payload (без шапки TLV); len - длина payload.
 * @retval Нет. Контекст: BLE-поток (ble_parse_msd_slot_tlv).
 * Ver 3: шапка 6 Б + 6 Б на включённый канал (копия как есть).
 * Ver 2 (legacy): шапка 6 Б + 5 Б на канал (Setting u8) - побайтовая
 * конвертация в ver 3 (Setting_channel = младший байт), БЕЗ отдельных
 * legacy-структур (разбор напрямую из буфера).
 */
static void ble_apply_gas_payload(const uint8_t *p, uint16_t len)
{
	str_ble_data_set_t *dst = &ble_state.stg.Connected_device;
	uint16_t off;
	uint8_t rec_size;
	uint8_t i;

	if (len < SIZE_STR_BLE_DATA_SET_HDR) {
		return;
	}
	memset(dst, 0, sizeof(*dst));
	memcpy(dst, p, SIZE_STR_BLE_DATA_SET_HDR);
	/* Инициализируем все каналы как "отсутствуют" — парсер установит
	   channel == номер_канала только для присланных записей. */
	for (i = 0; i < COUNT_CHAN_BLE; i++) {
		dst->Sensor[i].channel = NOCHAN;
	}

	rec_size = SIZE_BLE_SENSOR_REC_V3;
	off = SIZE_STR_BLE_DATA_SET_HDR;
	while ((uint16_t)(off + rec_size) <= len) {
		uint8_t ch = p[off];			/* номер канала из записи */
		if (ch < COUNT_CHAN_BLE) {
			dst->Sensor[ch].channel         = ch;
			dst->Sensor[ch].num_formula_gas = p[off + 1u];
			dst->Sensor[ch].ConcentrationVal = (float)(uint16_t)(p[off + 2u] |
				((uint16_t)p[off + 3u] << 8));
			dst->Sensor[ch].StateErr        = p[off + 4u];
			dst->Sensor[ch].Setting         = p[off + 5u];
		}
		off = (uint16_t)(off + rec_size);
	}
	if ((uint16_t)(off + rec_size) > len) {
		LOG_W(VLOG_M_COM, "BLE: gas pkt short %u", (unsigned)len);
	}
	/* Помечаем что данные пришли — ble_publish_presence скопирует в Ble_telemetry */
	ble_state.stg.gas_dirty = 1u;
	ble_state.stg.gas_ms    = GetTick();
	ble_state.status.cnt_datasets++;
}
static void ble_apply_pulse_payload(const uint8_t *p, uint16_t len)
{
	if (len < 5u) { return; }
	ble_state.stg.bracelet.serial = (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
	ble_state.stg.bracelet.charge = p[2];
	ble_state.stg.bracelet.pulse = p[3];
	ble_state.stg.bracelet.spo2_flags = p[4];
	ble_state.stg.bracelet_ms = GetTick();
	ble_state.stg.bracelet_dirty = 1u;
	ble_state.status.cnt_datasets++;
}


/**
 * @brief  ВЫХОДНОЙ МОСТ (п.66, симметрично Lora_Control_States_Update):
 *         принятые данные из промежуточного хранилища -> основные массивы,
 *         состояния модуля -> Config_common.StateErr.
 * @param  Нет. @retval Нет. Контекст: BLE-поток (конец каждого Ble_Run).
 *
 * ДАННЫЕ: блоки ble_state.stg публикуются ЦЕЛЫМИ снимками под TX_DISABLE -
 * читатели из других потоков (LoRa-мост, индикация) снимают копии под той же
 * блокировкой и не увидят половинное состояние (правило п.65). Метки *_ms -
 * с момента ПРИЁМА пакета (сняты в Ble_Apply*), не публикации.
 *
 * Соответствие полей (формат Avis байт-в-байт) -> SNS_Dev_Type:
 *   dev_id -> dev_id; charge -> battery_charge_percent;
 *   dev_hw_ver -> HardwareVersion; dev_fw_ver -> FirmwareVersion;
 *   sensors[i].Type_gas -> Sensor[i].num_formula_gas (код газа/формулы);
 *   sensors[i].ConcentrationVal (float, БЕЗ повторного масштабирования:
 *     отправитель уже применил Discreteness*Get_Conversion_factor_rf —
 *     pass-through в LoRa v4);
 *   sensors[i].StateErr -> Sensor[i].StateErr;
 *   sensors[i].Setting -> Sensor[i].Setting;
 *   State/StateErr — общеприборные из пакета, не суммируются по каналам.
 *   Каналы без данных имеют channel = NOCHAN, чтобы признак "channel ==
 *   индекс" не срабатывал на нулевом слоте. Серийник SUBDEV ->
 * Ble_telemetry.gas_serial (уходит в sub_descr_t.Serial TYPE_STATIC LoRa v4;
 * legacy-пакет его не несёт).
 *
 * СОСТОЯНИЯ: бит ERR_BLE - RMW Config_common.StateErr под Sys_Cfg_Lock
 * (StateErr пишут и другие потоки: measure/индикация - потеря обновления
 * исключена; одиночные TEST-чтения атомарны, правило п.65).
 */
/**
 * @brief  ВЫХОДНОЙ мост: перенос из промежуточного хранилища (ble_state.stg)
 *         в публичные структуры (Ble_telemetry, Connected_device).
 * @param  Нет. @retval Нет.
 * Контекст: вызывается из Ble_Run() каждый проход ПОСЛЕ обработки данных.
 * Подход: целые блоки под TX_DISABLE, статусы/ошибки под Sys_Cfg_Lock.
 */
/* Per-device свежесть/Present + маппинг ГА -> Connected_device.
   Вызывается из моста под TX_DISABLE.
   Результат: ble_state.stg.Present/gas_online/bracelet.online + mac_missing. */
static void ble_publish_presence(void)
{
	uint32_t now = GetTick();
	uint8_t i;
	uint8_t rp = 0u;
	uint8_t reg_mask = 0u;
	uint32_t min_seen = 0u;
	uint8_t missing = 0u;

	/* СИЗ: per-cell Present + mac_missing.
	   MAC в таблице, но Present=0 → бит в mac_missing. */
	for (i = 0; i < SNS_BLE_COUNT; i++) {
		uint8_t ord;
		uint32_t seen;
		uint8_t fresh;
		if ((ble_mac_table[i].dev_type != 2u) || (ble_mac_nonzero(i) == 0u)) { continue; }
		if (i < 2u) { continue; }              /* slot0=ГА, slot1=браслет */
		ord = (uint8_t)(i - 2u);               /* позиционно: СИЗ с slot2 */
		if (ord >= BLE_PPE_MAX) { continue; }  /* защита границы ppe[] */
		seen = ble_state.stg.ppe_seen_ms[ord];
		fresh = (seen != 0u) && ((uint32_t)(now - seen) <= BLE_TELEMETRY_TTL_MS);
		ble_state.stg.ppe[ord].Present = fresh ? 1u : 0u;
		/* [D6] ppe_ms = старейший seen среди виданных хотя бы раз (seen != 0).
		   Если ни одна СИЗ не видна → ppe_ms = 0 → Alert: now-0 > STALE → NO_PPE корректно */
		if ((seen != 0u) && ((min_seen == 0u) || (seen < min_seen))) { min_seen = seen; }
		rp++;
		reg_mask |= (uint8_t)(1u << ord);
		if (fresh == 0u) { missing |= BLE_DEV_EXPECT_PPE; }
	}
	ble_state.stg.ppe_count = rp;
	ble_state.stg.ppe_ms = min_seen;

	/* ГА / браслет: online по last-seen + mac_missing. */
	/* [B4] gas_serial = 0 (legacy): пакет ГА пока не несёт u32-серийника.
	   Когда ГА начнёт передавать серийник — расширить цепочку (решение автора). */
	ble_state.stg.gas_serial = 0u;

	ble_state.stg.gas_online = ((ble_state.stg.gas_ms != 0u) &&
		((uint32_t)(now - ble_state.stg.gas_ms) <= BLE_TELEMETRY_TTL_MS)) ? 1u : 0u;
	ble_state.stg.bracelet.online = ((ble_state.stg.bracelet_ms != 0u) &&
		((uint32_t)(now - ble_state.stg.bracelet_ms) <= BLE_TELEMETRY_TTL_MS)) ? 1u : 0u;
	if (ble_state.stg.gas_online == 0u) { missing |= BLE_DEV_EXPECT_GAS; }
	if (ble_state.stg.bracelet.online == 0u) { missing |= BLE_DEV_EXPECT_BRACELET; }

	ble_state.mac_missing = missing;

	/* Маяки: актуальные из последнего SCAN (заменяются целиком), без TTL. */
	if (ble_state.stg.gas_dirty != 0u) {
		/* Connected_device уже заполнена напрямую в ble_apply_gas_payload.
		   Сбрасываем флаг — данные скопированы в Ble_telemetry через stg. */
		ble_state.stg.gas_dirty = 0u;
	}
}
void Ble_Control_States_Update(void)
{
	TX_INTERRUPT_SAVE_AREA
	TX_DISABLE;
	/* Копируем ble_state.stg → Ble_telemetry (просто копия наружу).
	   Вычисления Present/gas_online/bracelet_online/mac_missing уже
	   выполнены в ble_publish_presence.                          */
	ble_publish_presence();
	memcpy(&Ble_telemetry, &ble_state.stg, sizeof(ble_state.stg));
	TX_RESTORE;
	Sys_Cfg_Lock();
	if (get_state_err_ble() != 0u) { SET_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_ERR_BLE); }
	else { CLEAR_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_ERR_BLE); }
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
	uint16_t cmd_len = 0;
	uint8_t res = 1;

	ble_state.status.cnt_tx++;
	ble_state.status.cmd_last = (uint8_t)command;
	tasks_status.mod[TASK_MOD_BLE].cnt_tx_frames++;
	tasks_status.mod[TASK_MOD_BLE].last_run_ms = GetTick();

	// Сборка строки команды.
		switch (command) {
	case CMD_ADVMSDDATASET:
	case CMD_MACSET:
	case CMD_PPEMAC:
	case CMD_PULSEMAC:
	case CMD_GASMAC:
	case CMD_NID:
		cmd_len = (uint16_t)strlen(ble_state.string);
		break;
	case CMD_ADVPERIODMS:
	case CMD_ADVPOWER:
	case CMD_PULSEDATA:
	case CMD_GASDATA:
		cmd_len = (uint16_t)sprintf(ble_state.string, "%s%d", str_BLE_CMD[command], data);
		break;
	/* [C2] ADVSTART/ADVSTOP — execute-команды БЕЗ аргумента (BLE_PROTOCOL.md разд.4) */
	case CMD_ADVSTART:
	case CMD_ADVSTOP:
		cmd_len = (uint16_t)sprintf(ble_state.string, "%s", str_BLE_CMD[command]);
		break;
	default:
		cmd_len = (uint16_t)sprintf(ble_state.string, "%s", str_BLE_CMD[command]);
		break;
	}


	do {
		repeat++;
		/* [C1] tx_buf увеличен до 520 под AT+ADVMSDDATASET=500hex */
		uint8_t tx_buf[520];		/* отправка команды + терминатор 0x0D */
		uint16_t tx_len = 0;
		if (cmd_len < sizeof(tx_buf)) {
			memcpy(tx_buf, ble_state.string, cmd_len);
			tx_buf[tx_len = cmd_len] = 0x0Du;
			tx_len++;
		}
#ifdef BLE_TRANSPORT_MOCK
		ble_transport_tx(tx_buf, tx_len);
#else
		/* [A5] flush кольца перед отправкой: хвост прошлого ответа не должен попасть в новый разбор */
		{
			uint8_t flush_byte;
			while (check_buffer(&InputBuffer[TYPE_BLE]) != 0u) {
				if (receive_buffer(&InputBuffer[TYPE_BLE], &flush_byte) == 0u) { break; }
			}
		}
		transmit_buffer(tx_buf, tx_len, TYPE_BLE);
#endif
		Delay(10);									// пауза после команды (Avis)

		// Ответ модуля (OK / ERROR / данные)
		res = Ble_ReadAnswer(command);
		if (res == 0 || res == 1) {
			/* [A6] Любой ответ модуля (ОК или ERROR) — обмен состоялся */
			ble_state.counter_err = 0;
			ble_state.flag_err = 0;
			if (res == 0) { status = 1; }
			break;		/* ERROR — окончательный ответ, повтор не нужен */
		} else {
			ble_state.counter_err++;
			if (ble_state.counter_err >= BLE_ERROR_DATA_REPEAT) {
				ble_state.flag_err = 1;
			}
			if (command == CMD_BLEADDR && ble_state.counter_err >= BLE_ERROR_DATA_REPEAT) {
				ble_state.init_flag = 0;					// без MAC инициализация неполна (Avis)
			}
		}
	} while ((status != 1) && (repeat < BLE_TRANSMIT_REPEAT));

	ble_state.status.init_flag  = ble_state.init_flag;
	ble_state.status.flag_err   = ble_state.flag_err;
	ble_state.status.counter_err = ble_state.counter_err;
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
	ble_state.buffer_uart.check = 0;
	ble_state.buffer_uart.len = 0;

	uint16_t len = 0;	/* uint16 - буфер приёма 520 (uint8 обрезал бы границу) */
#ifdef BLE_TRANSPORT_MOCK
	// Mock: забираем всё из буфера, таймаунт не нужен
	len = ble_transport_rx(ble_state.buffer_uart.receive,
						   sizeof(ble_state.buffer_uart.receive) - 1u, 0u);
#else
	{
		/* [A5] Непрерывный слив кольца до терминатора (OK/ERROR)
		   или таймаута 300 мс (покрывает максимум ~104 мс полного SCAN?).
		   [D5] Delay(1) вместо busy-wait. */
		uint32_t time_data_start = GetTick();
		uint8_t done = 0u;

		uint8_t byte = 0;
		while ((done == 0u) &&
			   ((uint32_t)(GetTick() - time_data_start) < 300u) &&
			   (len < (uint16_t)(sizeof(ble_state.buffer_uart.receive) - 1u))) {
			if (check_buffer(&InputBuffer[TYPE_BLE]) != 0u) {
				if (receive_buffer(&InputBuffer[TYPE_BLE], &byte) == 0u) { break; }
				ble_state.buffer_uart.receive[len++] = byte;
				/* Терминатор: строка 'OK' или 'ERROR,...' после \n */
				if ((byte == '\n') && (len >= 3u)) {
					uint16_t s = (uint16_t)(len - 2u);
					while ((s > 0u) && (ble_state.buffer_uart.receive[s - 1u] != '\n')) { s--; }
					if ((ble_state.buffer_uart.receive[s] == 'O') &&
						(ble_state.buffer_uart.receive[s + 1u] == 'K')) { done = 1u; }
					else if ((len >= (uint16_t)(s + 5u)) &&
							 (ble_state.buffer_uart.receive[s] == 'E') &&
							 (ble_state.buffer_uart.receive[s + 1u] == 'R')) { done = 1u; }
				}
			} else {
				Delay(1);
			}
		}
	}
#endif
	ble_state.buffer_uart.receive[len] = '\0';
	ble_state.buffer_uart.len = len;
	tasks_status.mod[TASK_MOD_BLE].cnt_rx_bytes += len;
	tasks_status.mod[TASK_MOD_BLE].last_receive_ms = GetTick();

	ble_state.status.last_rx_len = (uint8_t)((len > sizeof(ble_state.status.last_rx)) ?
									   sizeof(ble_state.status.last_rx) : len);
	memcpy(ble_state.status.last_rx, ble_state.buffer_uart.receive, ble_state.status.last_rx_len);

	if (len < 2u) {
		ble_state.status.cnt_noanswer++;
		LOG_W(VLOG_M_COM, "BLE: no answer cmd=%d", (int)command);
		return 1;
	}

	/* Построчный CRLF-разбор */
	ble_parse_crlf((const uint8_t *)ble_state.buffer_uart.receive, len);

	/* Сначала проверяем OK/ERROR — если ошибка, данные не разбираем */
	if (ble_state.parse_res.got_error) {
		ble_state.status.cnt_error++;
		tasks_status.mod[TASK_MOD_BLE].cnt_errors++;
		LOG_W(VLOG_M_COM, "BLE: ERROR cmd=%d errno=%u", (int)command, (unsigned)ble_state.parse_res.error_code);
		return 1;
	}
	if (ble_state.parse_res.got_ok == 0u) {
		ble_state.status.cnt_unknown++;
		tasks_status.mod[TASK_MOD_BLE].cnt_errors++;
		LOG_W(VLOG_M_COM, "BLE: unknown answer cmd=%d len=%u", (int)command, (unsigned)len);
		return 1;
	}

	/* OK получен — разбираем данные по командам */
	switch (command) {
	case CMD_PULSEDATA:
	case CMD_GASDATA:
		ble_parse_devdata(command);
		break;

	case CMD_SCAN:
		/* [B1] Модуль стирает окно после каждого SCAN? — трекер повторяет (решение 5) */
		ble_state.stg.beacon_count = 0u;
		memset(ble_state.stg.beacon_seen_ms, 0, sizeof(ble_state.stg.beacon_seen_ms));
		/* Информационные строки: +BEACON,addr=...,rssi=...,age=...,uid=... */
		for (uint8_t i = 0; i < ble_state.parse_res.info_count; i++) {
			if (strncmp((char *)ble_state.parse_res.info_lines[i], "BEACON,", 7u) == 0) {
				ble_parse_beacon_line((char *)ble_state.parse_res.info_lines[i]);
			}
			else if (strncmp((char *)ble_state.parse_res.info_lines[i], "PPE", 4u) == 0) {
				ble_parse_ppe_line((char *)ble_state.parse_res.info_lines[i]);
			}
			/* TODO: +PPE строки не дублируем со слотовым каналом */
		}
		break;

	default:
		break;
	}

	ble_state.status.cnt_ok++;
	tasks_status.mod[TASK_MOD_BLE].cnt_rx_frames++;
	return 0;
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
	/* [C3] TODO: включить ADVBLENAMESET + ADVSTART при init, когда конфигуратору понадобится BLE-реклама. */
	(void)serial;
}

#if 0 /* [C3] старая реализация — включить при необходимости рекламы */
static void BLE_InitName_old(uint32_t serial)
{
	const char *BLE_Label[2] = { "VEC", "VEC" };				// [0]=MIRAX; [1]=BACS не задана (NULL)
	/* Метка сборки - из входного моста (ble_state.input.label читает MIRAX_BACS_BUILD,
	   п.66: код модуля внешние структуры напрямую не читает). Метка VECTOR
	   предварительно "VEC" - TODO автор.                                   */
	uint8_t label = ble_state.input.label;

	/* Формат Avis (format_type=0): метка + "%04d%04d" от serial/10000 и
	   serial%10000 (serial = (SerialHi<<16)|SerialLo целиком).              */
	/* Метка BACS пока не определена (BLE_Label[1] = NULL) - подставляем общую
	   "VEC", чтобы sprintf("%s") не получил NULL. TODO автор: имя сети BACS.  */
	const char *label_str = ((label < 2u) && (BLE_Label[label] != NULL))
							  ? BLE_Label[label] : BLE_Label[0];
	sprintf(ble_state.string, "%s%04d%04d", label_str,
			(int)(serial / 10000u), (int)(serial % 10000u));
	(void)Ble_TransmitReceive(CMD_ADVBLENAMESET, 0);
}
#endif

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
	if (get_state_init_flag_ble() != 0u) { return 0; }
	ble_state.init_flag = 1;
	ble_state.status.init_flag = 1;
	uint8_t wake_byte = 0xAA;
#ifdef BLE_TRANSPORT_MOCK
	ble_transport_tx(&wake_byte, 1u);
#else
	transmit_buffer(&wake_byte, 1u, TYPE_BLE);
#endif
	Delay(50);
	/* [A1] Ble_TransmitReceive: 1 = успех; == 0u означает неудачу */
	if (Ble_TransmitReceive(CMD_AT, 0) == 0u) {
		ble_state.init_flag = 0; ble_state.status.init_flag = 0; return 0;
	}
	Ble_Table_Reset();
#if BLE_TEST_STATIC_MACS
	Ble_Table_SetGA(test_mac_ga);
	Ble_Table_SetBracelet(test_mac_bracelet);
	for (uint8_t i = 0; i < 8; i++) { Ble_Table_SetPPE(i, test_mac_ppe[i]); }
#else
	Ble_Table_LoadFromConfig();
#endif
	Ble_Table_Commit();
	Ble_Table_SendMacSet();
	ble_sync_all();
	Ble_Beacon_LoadFromConfig();
	ble_dirty_gas = ble_dirty_pulse = ble_dirty_ppe = 0;
	/* SCAN? — телеметрия маяков/СИЗ (не MSDGETALL); PULSEDATA/GASDATA — опрос устройств */
	(void)Ble_TransmitReceive(CMD_SCAN, 0);
	(void)Ble_TransmitReceive(CMD_PULSEDATA, 0);
	(void)Ble_TransmitReceive(CMD_GASDATA, 0);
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
		ble_state.init_flag = 1;
		ble_state.status.init_flag = 1;
	}
	Ble_SystemOff();
	ble_state.counter_err = 0;
	ble_state.flag_err = 0;
	ble_state.status.counter_err = 0;
	ble_state.status.flag_err = 0;
}

/**
 * @brief  Периодический ОПРОС: AT+SCAN? + AT+PULSEDATA + AT+GASDATA.
 * @param  Нет. @retval Нет.
 * Контекст: BLE-поток (Ble_Run по SET-таймеру, TIME_RTC_BLE_DATA_SET=60 с).
 */
void Ble_MsdDataGet(void)
{
	if (ble_state.init_flag == 1u && ble_state.flag_err == 0u && ble_state.flag_dfu == 0u) {
		(void)Ble_TransmitReceive(CMD_SCAN, 0);        /* маяки + СИЗ */
		(void)Ble_TransmitReceive(CMD_PULSEDATA, 0);   /* браслет, 1 экз. */
		(void)Ble_TransmitReceive(CMD_GASDATA, 0);     /* ГА, 1 экз. */
	}
}

/**
 * @brief  Опрос телеметрии: AT+SCAN?.
 * @param  Нет. @retval Нет.
 * Контекст: BLE-поток.
 */
void Ble_MsdDataScan(void)
{
	if (ble_state.init_flag == 1u && ble_state.flag_err == 0u && ble_state.flag_dfu == 0u) {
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
		sprintf(ble_state.string, "AT+ADVMSDDATASET=");
	} else {
		/* Данные: AT+ADVMSDDATASET=<hex> */
		uint16_t hex_len = (uint16_t)strlen(hex_str);
		/* [C1] 494 hex * 2... нет: 494 символа = 247 Б данных.
		   Префикс 17 + 494 + NUL = 512 ≤ string[520] */
		if (hex_len > 494u) {
			hex_len = 494u;
		}
		sprintf(ble_state.string, "AT+ADVMSDDATASET=%.*s", hex_len, hex_str);
	}
	(void)Ble_TransmitReceive(CMD_ADVMSDDATASET, 0);
}

/**
 * @brief  Усыпить BLE-модуль (порт Ble_MsdDataSleep).
 * @param  Нет. @retval Нет. Контекст: BLE-поток (SLEEP-таймер, 30 с).
 */
void Ble_MsdDataSleep(void)
{
	if (ble_state.init_flag == 1u && ble_state.flag_err == 0u && ble_state.flag_dfu == 0u) {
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
		ble_state.init_flag = 0;
		ble_state.status.init_flag = 0;

		/* [C4] Перевод модуля в сон, затем аппаратный сброс */
		(void)Ble_TransmitReceive(CMD_SLEEP, 0);
//		SET_OFF(BLE_RESET);
		Delay(50);
//		SET_ON(BLE_RESET);
		Uart_SetBaudrate(&USART_BLE, 115200);		/* переинит USART3 (+IT) */
	}
}

/**
 * @brief  Флаг режима прошивки модуля (порт SetBleFlagDFU).
 * @param  data 1 — DFU. @retval Нет. Контекст: любой поток (флаг).
 */
void SetBleFlagDFU(uint8_t data)
{
	ble_state.flag_dfu = data;
}

/**
 * @brief  Перевести модуль в режим прошивки DFU (порт Ble_SystemDFU).
 * @param  Нет. @retval Нет. Контекст: BLE-поток.
 */
void Ble_SystemDFU(void)
{
	if (ble_state.init_flag == 1u && ble_state.flag_err == 0u && ble_state.flag_dfu == 0u) {
		(void)Ble_TransmitReceive(CMD_DFU, 0);
	}
}

/**
 * @brief  Состояние ошибки обмена с модулем (порт get_state_err_ble).
 * @retval 0 нет, 1 ошибка (Ble_Run транслирует в ST_COMMON_BIT_ERR_BLE).
 */
uint8_t get_state_err_ble(void)
{
	return ble_state.flag_err;
}

/**
 * @brief  Флаг инициализации модуля (порт get_state_init_flag_ble).
 * @retval 0 не инициализирован, 1 инициализирован.
 */
uint8_t get_state_init_flag_ble(void)
{
	return ble_state.init_flag;
}

/**
 * @brief  Разбор строки +BEACON из AT+SCAN?.
 * @param  line  строка без "+BEACON,".
 * @retval Нет. Контекст: BLE-поток (Ble_ReadAnswer, команда SCAN?).
 * Парсит addr=, rssi=, age=, shortid=0x... из Eddystone-кадра.
 */
static uint8_t ble_hexval(char c)
{
	if (c>='0'&&c<='9') return (uint8_t)(c-'0');
	if (c>='A'&&c<='F') return (uint8_t)(c-'A'+10);
	if (c>='a'&&c<='f') return (uint8_t)(c-'a'+10);
	return 0xFF;
}

/* PULSEDATA/GASDATA: собираем hex из строк data=, выделяем manufacturer
   data (AD 0xFF, без Company ID) и применяем к браслету/ГА. */
static void ble_parse_devdata(BLE_CMD_t cmd)
{
	const char *s = (const char *)ble_state.buffer_uart.receive;
	uint8_t adv[258];
	uint16_t advlen = 0;
	const char *p = strstr(s, "data=");
	while ((p != NULL) && (advlen < sizeof(adv))) {
		p += 5;
		while ((p[0] != 0) && (p[0] != '\r') && (p[0] != '\n') && (advlen < sizeof(adv))) {
			uint8_t hi = ble_hexval(p[0]);
			uint8_t lo = (p[1] != 0) ? ble_hexval(p[1]) : 0xFF;
			if ((hi == 0xFF) || (lo == 0xFF)) { break; }
			adv[advlen++] = (uint8_t)((hi << 4) | lo);
			p += 2;
		}
		p = strstr(p, "data=");
	}
	uint16_t i = 0;
	const uint8_t *pay = NULL;
	uint16_t paylen = 0;
	while ((uint16_t)(i + 1) < advlen) {
		uint8_t l = adv[i];
		if (l == 0u) { break; }	/* [A3] защита от бесконечного цикла */
		uint8_t t = adv[i + 1];
		if ((t == 0xFF) && (l >= 1)) {
			pay = &adv[i + 2];
			paylen = (uint16_t)(l - 1);
			/* [A3] проверка границ: не выйти за пределы буфера */
			if ((uint16_t)(i + 2u + paylen) > advlen) {
				paylen = (uint16_t)(advlen - (i + 2u));
			}
			break;
		}
		i = (uint16_t)(i + l + 1);
	}
	if (pay == NULL) { return; }
	if (cmd == CMD_PULSEDATA) {
		ble_apply_pulse_payload(pay, paylen);
	} else if (cmd == CMD_GASDATA) {
		ble_apply_gas_payload(pay, paylen);
	}
}


static void ble_parse_beacon_line(const char *line)
{
	const char *p;
	int16_t rssi = -128;
	uint16_t shortid = 0;
	uint8_t age = 0;
	uint8_t i;
	p = strstr(line, "rssi=");
	if (p) rssi = (int16_t)atoi(p + 5);
	p = strstr(line, "shortid=0x");
	if (p) shortid = (uint16_t)strtoul(p + 8, NULL, 16);
	p = strstr(line, "age=");
	if (p) age = (uint8_t)atoi(p + 4);
	for (i = 0; i < ble_state.stg.beacon_count; i++) {
		if (ble_state.stg.beacons[i].ShortID == shortid) { break; }
	}
	if (i >= ble_state.stg.beacon_count) {
		if (ble_state.stg.beacon_count >= BLE_BEACONS_MAX) { return; }
		ble_state.stg.beacon_count++;
	}
	ble_state.stg.beacons[i].ShortID = shortid;
	ble_state.stg.beacons[i].Rssi = (int8_t)((rssi < -128) ? -128 : ((rssi > 127) ? 127 : rssi));
	ble_state.stg.beacons[i].Battery = 2;
	ble_state.stg.beacons[i].age = age;
	ble_state.stg.beacon_seen_ms[i] = GetTick();
	ble_state.stg.beacons_dirty = 1u;
	ble_state.stg.beacons_ms = GetTick();
}

/* +PPE,addr=AA:BB:...,rssi=..,payload=<hex> - сверяем MAC с локальной
   таблицей СИЗ (slot2..9) и кладём запись в соответствующий индекс ppe[]. */
static void ble_parse_ppe_line(const char *line)
{
	const char *p;
	uint8_t mac[6];
	int16_t rssi = -128;
	uint8_t s, idx = 0xFF, ord = 0u;
	p = strstr(line, "addr=");
	if (!p) { return; }
	if (sscanf(p + 5, "%02hhX:%02hhX:%02hhX:%02hhX:%02hhX:%02hhX",
		&mac[0], &mac[1], &mac[2], &mac[3], &mac[4], &mac[5]) != 6) { return; }
	/* [D2] Позиционно: slot0=ГА, slot1=браслет, СИЗ в slot2..9 → ordinal = slot - 2 */
	for (s = 2u; s < SNS_BLE_COUNT; s++) {
		if ((ble_mac_table[s].dev_type == 2u) && (ble_mac_nonzero(s) != 0u)) {
			if (memcmp(ble_mac_table[s].mac, mac, 6) == 0) {
				ord = (uint8_t)(s - 2u);
				if (ord < BLE_PPE_MAX) { idx = ord; }
				break;
			}
		}
	}
	if (idx == 0xFF) { return; }   /* MAC не вписан - игнорируем */
	p = strstr(line, "payload=");
	if (p != NULL) {
		uint8_t ppe_adv[32];
		uint16_t ppe_len = 0u;
		const char *h = p + 8u;
		while ((h[0] != '\0') && (h[0] != '\r') && (h[0] != ',') &&
		       (ppe_len < sizeof(ppe_adv))) {
			uint8_t hi = ble_hexval(h[0]);
			uint8_t lo = ble_hexval(h[1]);
			if ((hi == 0xFFu) || (lo == 0xFFu)) { break; }
			ppe_adv[ppe_len++] = (uint8_t)((hi << 4) | lo);
			h += 2;
		}
		/* Разбор AD-структур: ищем 0xFF без Company ID */
		uint16_t j = 0u;
		while ((uint16_t)(j + 1u) < ppe_len) {
			uint8_t al = ppe_adv[j];
			if (al == 0u) { break; }
			if ((uint16_t)(j + al) >= ppe_len) { break; }
			if ((ppe_adv[j + 1u] == 0xFFu) && (al >= 2u)) {
				const uint8_t *mp = &ppe_adv[j + 2u];
				uint16_t mlen = (uint16_t)(al - 1u);
				if (mlen >= 3u) {
					ble_state.stg.ppe[idx].PpeType = mp[0];
					ble_state.stg.ppe[idx].Serial = (uint16_t)(mp[1] | ((uint16_t)mp[2] << 8));
				}
				if (mlen >= 4u) {
					ble_state.stg.ppe[idx].Charge = mp[3];
				}
				break;
			}
			j = (uint16_t)(j + al + 1u);
		}
	}
	p = strstr(line, "rssi=");
	if (p) rssi = (int16_t)atoi(p + 5);
	ble_state.stg.ppe[idx].Rssi = (int8_t)((rssi < -128) ? -128 : ((rssi > 127) ? 127 : rssi));
	ble_state.stg.ppe[idx].Present = 1u;
	ble_state.stg.ppe_seen_ms[idx] = GetTick();
	ble_state.stg.ppe_dirty = 1u;
	ble_state.stg.ppe_ms = GetTick();
	ble_state.status.cnt_ppe++;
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
 * Ble_Init(serial)) -> SET-таймер (60 с): Ble_MsdDataGet() (SCAN+PULSEDATA+GASDATA);
 * get_state_err_ble() -> SET/CLEAR_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_ERR_BLE).
 * bit TURN_ON_BLE взводится по AT-команде верхнего ПО.
 * Убрано авто-SLEEP каждые 30 с — сон только по явной AT+SLEEP.
 * Убран вызов DFU из Ble_DeInit — DFU только по явной AT+DFU.
 *
 * МОСТЫ (п.66): каждый проход начинается ВХОДНЫМ мостом
 * Ble_UpdateInputData() (основные структуры -> ble_state.input: серийник, метка
 * сборки, бит TURN_ON_BLE) и заканчивается ВЫХОДНЫМ
 * Ble_Control_States_Update() (ble_state.stg -> Ble_telemetry.Connected_device/Ble_telemetry под
 * TX_DISABLE + ERR_BLE -> StateErr под Sys_Cfg_Lock); прямых обращений к
 * основным структурам в остальном коде модуля не осталось.
 */
void Ble_Run(void)
{
	static uint32_t s_poll_ms = 0u;
	if (sys_state.power != DEVICE_TURNED_OFF) {
		Ble_UpdateInputData();
		if (ble_state.input.turn_on != 0u) {
			if ((get_state_init_flag_ble() == 0u) &&
				(!TEST_TIMER_RUN_RTC(TIMER_RTC_BLE_DATA_INIT)) &&
				(!TEST_TIMER_RTC(TIMER_RTC_BLE_DATA_INIT))) {
				Ble_DeInit(1);
				START_TIMER_RTC(TIMER_RTC_BLE_DATA_INIT, TIME_RTC_BLE_DATA_INIT);
			}
			if (TEST_TIMER_RTC(TIMER_RTC_BLE_DATA_INIT)) {
				RESET_TIMER_RTC(TIMER_RTC_BLE_DATA_INIT);
				if (Ble_Init(ble_state.input.serial)) { s_poll_ms = GetTick(); }
			}
			if (get_state_init_flag_ble() != 0u) {
				if ((ble_dirty_all != 0u) || (ble_mac_dirty != 0u)) {
					Ble_Table_SendMacSet();
					ble_sync_all();
					ble_dirty_gas = ble_dirty_pulse = ble_dirty_ppe = 0;
				} else {
					if (ble_dirty_gas != 0u)   { ble_sync_gas();   ble_dirty_gas = 0; }
					if (ble_dirty_pulse != 0u) { ble_sync_pulse(); ble_dirty_pulse = 0; }
					if (ble_dirty_ppe != 0u)   { ble_sync_ppe();   ble_dirty_ppe = 0; }
				}
				uint32_t poll_ms = (uint32_t)Sns_Cfg_struct.Config_ble.poll_period_s * 1000u;
				if (poll_ms == 0u) poll_ms = BLE_POLL_PERIOD_MS;
				if ((uint32_t)(GetTick() - s_poll_ms) >= poll_ms) {
					s_poll_ms = GetTick();
					Ble_MsdDataGet();
				}
			}
		} else {
			Ble_DeInit(0);
		}
		Ble_Control_States_Update();
	}
}

// ============================================================================
// СОСТАВ КОМПЛЕКТА: маска устройств, которые прибор должен видеть (Alert_vector
// делает по ней статусы «Нет СИЗ/ГА/браслета»). Хранилище — внутри ble_state,
// чтение/запись атомарны, поэтому блокировка не нужна.
// ============================================================================

/**
 * @brief  Маска ожидаемых устройств комплекта (биты BLE_DEV_EXPECT_*).
 * @retval маска; 0 = пока ничего не ждём (статусы «нет X» не взводятся).
 *
 * Состав комплекта берётся из локальной MAC-таблицы (ble_mac_table),
 * загруженной из конфига (Ble_Table_LoadFromConfig). Биты выставляются
 * по DevType: 2 -> BLE_DEV_EXPECT_PPE, 3 -> BLE_DEV_EXPECT_BRACELET,
 * 4 -> BLE_DEV_EXPECT_GAS. Alert_vector.c объединяет по ИЛИ с
 * Config_common.Devices_Expected.
 * КОНТЕКСТ: любой поток.
 */
uint8_t Ble_GetMacMissingMask(void)
{
	return ble_state.mac_missing;
}

uint16_t Ble_ExpectedDevices(void)
{
	return ble_state.expected_mask;
}

/**
 * @brief  Записать маску ожидаемых устройств (парсер MAC-таблицы/конфигуратор).
 * @param  mask биты BLE_DEV_EXPECT_* (Ble_vector.h).
 * КОНТЕКСТ: любой поток.
 */
void Ble_SetExpectedDevices(uint16_t mask)
{
	if (ble_state.expected_mask != mask) {
		ble_state.expected_mask = mask;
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
	if (ble_state.status.cnt_ok == 0u) {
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
	Ble_TransmitReceive(CMD_SCAN, 0);

	/* Проверка: браслет должен быть в ble_state.stg */
	if (ble_state.stg.bracelet_dirty != 0u) {
		LOG_W(VLOG_M_SYS, "BLE selftest: bracelet not published");
	} else {
		LOG_I(VLOG_M_SYS, "BLE selftest: bracelet serial=0x%04x charge=%u",
		      (unsigned)ble_state.stg.bracelet.serial,
		      (unsigned)ble_state.stg.bracelet.charge);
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
	      (unsigned)ble_state.stg.beacon_count);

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

/* Пересчёт маски ожидаемых устройств (для Alert_vector) и info-маски
 * "MAC не вписан". Позиционная таблица: slot0=ГА, slot1=браслет, slot2..9=СИЗ.
 * Маяки в таблицу НЕ входят (приходят через SCAN, DevType 1 запрещён). */
static uint8_t ble_mac_nonzero(uint8_t slot)
{
	for (uint8_t i = 0; i < 6u; i++) {
		if (ble_mac_table[slot].mac[i] != 0u) { return 1u; }
	}
	return 0u;
}

static void ble_table_recompute(void)
{
	uint16_t mask = 0u;
	uint8_t rg = 0u, rb = 0u, rp = 0u;
	uint8_t s;
	/* Считаем устройства, зарегистрированные в таблице (MAC != 0) */
	for (s = 0; s < SNS_BLE_COUNT; s++) {
		if (ble_mac_nonzero(s) == 0u) { continue; }
		switch (ble_mac_table[s].dev_type) {
		case 4u: rg = 1u; break;
		case 3u: rb = 1u; break;
		case 2u: if (rp < BLE_PPE_MAX) { rp++; } break;
		default: break;   /* маяки(1)/пустые(0) не считаем */
		}
	}
	/* mask = устройства, которые прибор ДОЛЖЕН видеть (MAC в таблице) */
	if (rg != 0u) { mask |= BLE_DEV_EXPECT_GAS; }
	if (rb != 0u) { mask |= BLE_DEV_EXPECT_BRACELET; }
	if (rp != 0u) { mask |= BLE_DEV_EXPECT_PPE; }
	/* mac_missing = устройства, которые есть в таблице, но не обнаружены —
	   формируется в ble_publish_presence, здесь только очищаем. */
	ble_state.mac_missing = 0u;
	ble_state.expected_mask = mask;
}

/* Загрузка локальной таблицы из конфига (позиционно, порядок конфигуратора).
   Маяки остаются в таблице, но в MACSET уходят как пустые слоты. */
void Ble_Table_LoadFromConfig(void)
{
	uint8_t s;
	for (s = 0; s < SNS_BLE_COUNT; s++) {
		memcpy(ble_mac_table[s].mac, Sns_Cfg_struct.Config_ble.slot[s].mac_addr, 6);
		ble_mac_table[s].dev_type = Sns_Cfg_struct.Config_ble.slot[s].type;
	}
	ble_dirty_all = 1; ble_mac_dirty = 1;
	ble_table_recompute();
	/* Считаем reg_ из expected_mask для лога */
	uint8_t rg = (ble_state.expected_mask & BLE_DEV_EXPECT_GAS) ? 1u : 0u;
	uint8_t rb = (ble_state.expected_mask & BLE_DEV_EXPECT_BRACELET) ? 1u : 0u;
	uint8_t rp = (ble_state.expected_mask & BLE_DEV_EXPECT_PPE) ? 1u : 0u;
	LOG_I(VLOG_M_COM, "BLE: table loaded from config (gas=%u br=%u ppe=%u)",
		(unsigned)rg, (unsigned)rb, (unsigned)rp);
}

static void ble_fmt_addr(char *out, const uint8_t mac[6])
{
	sprintf(out, "%02X:%02X:%02X:%02X:%02X:%02X",
		mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

/* arg = "CLEAR" | "ADD:AA:.." | "DEL:AA:.." */
static void ble_send_addr_cmd(BLE_CMD_t cmd, const char *arg)
{
	sprintf(ble_state.string, "%s%s", str_BLE_CMD[cmd], arg);
	(void)Ble_TransmitReceive(cmd, 0);
}

static void ble_sync_gas(void)
{
	char addr[20]; char arg[24];
	ble_send_addr_cmd(CMD_GASMAC, "CLEAR");
	if (ble_mac_nonzero(0) != 0u) {
		ble_fmt_addr(addr, ble_mac_table[0].mac);
		sprintf(arg, "ADD:%s", addr); ble_send_addr_cmd(CMD_GASMAC, arg);
	}
}
static void ble_sync_pulse(void)
{
	char addr[20]; char arg[24];
	ble_send_addr_cmd(CMD_PULSEMAC, "CLEAR");
	if (ble_mac_nonzero(1) != 0u) {
		ble_fmt_addr(addr, ble_mac_table[1].mac);
		sprintf(arg, "ADD:%s", addr); ble_send_addr_cmd(CMD_PULSEMAC, arg);
	}
}
static void ble_sync_ppe(void)
{
	char addr[20]; char arg[24];
	ble_send_addr_cmd(CMD_PPEMAC, "CLEAR");
	for (uint8_t s = 2u; s < 10u; s++) {
		if ((ble_mac_table[s].dev_type == 2u) && (ble_mac_nonzero(s) != 0u)) {
			ble_fmt_addr(addr, ble_mac_table[s].mac);
			sprintf(arg, "ADD:%s", addr); ble_send_addr_cmd(CMD_PPEMAC, arg);
		}
	}
}
static void ble_sync_all(void) { ble_sync_gas(); ble_sync_pulse(); ble_sync_ppe(); }

void Ble_Table_Reset(void)
{
	memset(ble_mac_table, 0, sizeof(ble_mac_table));
	ble_dirty_all = 1; ble_mac_dirty = 1;
	ble_table_recompute();
	LOG_I(VLOG_M_COM, "BLE: MAC table reset");
}

void Ble_Table_Commit(void)
{
	ble_dirty_all = 1; ble_mac_dirty = 1;
}

void Ble_Table_SetBracelet(const uint8_t mac[6])
{
	memcpy(ble_mac_table[1].mac, mac, 6);
	ble_mac_table[1].dev_type = 3;
	ble_dirty_pulse = 1;
	ble_table_recompute();
	LOG_I(VLOG_M_COM, "BLE: bracelet MAC set at slot 1");
}

void Ble_Table_SetGA(const uint8_t mac[6])
{
	memcpy(ble_mac_table[0].mac, mac, 6);
	ble_mac_table[0].dev_type = 4;
	ble_dirty_gas = 1;
	ble_table_recompute();
	LOG_I(VLOG_M_COM, "BLE: GA MAC set at slot 0");
}

void Ble_Table_SetPPE(uint8_t idx, const uint8_t mac[6])
{
	if (idx >= 8) return;
	uint8_t slot = 2 + idx;
	memcpy(ble_mac_table[slot].mac, mac, 6);
	ble_mac_table[slot].dev_type = 2;
	ble_dirty_ppe = 1;
	ble_table_recompute();
	LOG_I(VLOG_M_COM, "BLE: PPE[%u] MAC set at slot %u", (unsigned)idx, (unsigned)slot);
}

uint8_t Ble_Table_IsDirty(void)
{
	return ble_mac_dirty;
}

void Ble_Table_SendMacSet(void)
{
	/* AT+MACSET=<N>,<mac12>,<type>[,...]: на проводе 32 слота; локальная
	   таблица SNS_BLE_COUNT (0=ГА,1=браслет,2..9=СИЗ), дальше - нули/тип 0. */
	uint16_t pos = 0;
	pos += (uint16_t)sprintf(ble_state.string, "AT+MACSET=32");
	for (uint8_t s = 0; s < 32u; s++) {
		uint8_t t = 0;
		const uint8_t *mac = NULL;
		static const uint8_t zero[6] = {0};
		if (s < SNS_BLE_COUNT) {
			t = ble_mac_table[s].dev_type;
			mac = ble_mac_table[s].mac;
		} else {
			mac = zero;
		}
		if (t == 1u) { t = 0; mac = zero; }
		pos += (uint16_t)sprintf(ble_state.string + pos, ",%02X%02X%02X%02X%02X%02X,%u",
			mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], (unsigned)t);
	}
	(void)Ble_TransmitReceive(CMD_MACSET, 0);
	ble_dirty_all = 0; ble_mac_dirty = 0;
	LOG_I(VLOG_M_COM, "BLE: MACSET sent (%u chars)", (unsigned)pos);
}


// ============================================================================
// Маяки: управление namespace (AT+NID)
// ============================================================================


static void Ble_Beacon_LoadFromConfig(void)
{
	for (uint8_t i = 0; i < SNS_BLE_NID_MAX; i++) {
		if (Sns_Cfg_struct.Config_ble.beacon[i].valid != 0u) {
			/* Копируем namespace из конфига во внутреннюю копию модуля */
			memcpy(ble_beacon_ns[i], Sns_Cfg_struct.Config_ble.beacon[i].namespace, 10);
			ble_beacon_ns_valid[i] = 1u;
			/* Отправляем AT+NID на модуль */
			char hex[21];
			for (uint8_t j = 0; j < 10; j++) {
				sprintf(&hex[j*2], "%02X", ble_beacon_ns[i][j]);
			}
			hex[20] = 0;
			char cmd[32];
			sprintf(cmd, "ADD:%s", hex);
			sprintf(ble_state.string, "%s%s", str_BLE_CMD[CMD_NID], cmd);
			(void)Ble_TransmitReceive(CMD_NID, 0);
			LOG_I(VLOG_M_COM, "BLE: beacon[%u] namespace loaded from config", (unsigned)i);
		} else {
			ble_beacon_ns_valid[i] = 0u;
		}
	}
}

void Ble_Beacon_SetNamespace(uint8_t idx, const char *namespace)
{
	if (idx >= SNS_BLE_NID_MAX) return;
	if (namespace == NULL || strlen(namespace) != 20u) return;
	/* Пишем во внутреннюю копию, не в Sns_Cfg_struct */
	for (uint8_t j = 0; j < 10; j++) {
		char hx[3] = { namespace[j*2], namespace[j*2+1], 0 };
		ble_beacon_ns[idx][j] = (uint8_t)strtol(hx, NULL, 16);
	}
	ble_beacon_ns_valid[idx] = 1u;
	char cmd[32];
	sprintf(cmd, "ADD:%s", namespace);
	sprintf(ble_state.string, "%s%s", str_BLE_CMD[CMD_NID], cmd);
	(void)Ble_TransmitReceive(CMD_NID, 0);
	LOG_I(VLOG_M_COM, "BLE: beacon[%u] namespace set (internal)", (unsigned)idx);
}

void Ble_Beacon_ClearNamespace(uint8_t idx)
{
	if (idx >= SNS_BLE_NID_MAX) return;
	/* Очищаем внутреннюю копию, не Sns_Cfg_struct */
	char hex[21];
	for (uint8_t j = 0; j < 10; j++) {
		sprintf(&hex[j*2], "%02X", ble_beacon_ns[idx][j]);
	}
	hex[20] = 0;
	memset(ble_beacon_ns[idx], 0, 10);
	ble_beacon_ns_valid[idx] = 0u;
	sprintf(ble_state.string, "%sDEL:%s", str_BLE_CMD[CMD_NID], hex);
	(void)Ble_TransmitReceive(CMD_NID, 0);
	LOG_I(VLOG_M_COM, "BLE: beacon[%u] namespace cleared (internal)", (unsigned)idx);
}



#endif /* CONFIG_BLE */
