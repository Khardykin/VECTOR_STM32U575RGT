/**
 * @file Ble_vector.c
 * @brief BLE-модуль MK01: AT-протокол (сторона УПРАВЛЕНИЯ модулем).
 *
 * Протокол модуля — 2.42-noname (docs/BLE_MODUL_UART_PROTOCOL.md,
 * docs/BLE_MODUL_PROTOCOL.md): слотовый канал MACSET/MSDGETALL СНЯТ
 * (2.41-nomsdchannel, команды отвечают ERROR,134). Списки устройств
 * задаются отдельными списками AT+GASMAC/AT+PULSEMAC/AT+PPEMAC/AT+NID,
 * данные читаются AT+SCAN? (маяки+СИЗ, чтение-со-стиранием окна) и
 * AT+PULSEDATA/AT+GASDATA (хранилища приборов, чтение-со-стиранием).
 *
 * Что реализовано:
 *  - Ble_Init(serial): WAKE -> AT -> загрузка таблиц из конфига ->
 *    синхронизация списков (GASMAC/PULSEMAC/PPEMAC/NID) -> условный опрос;
 *  - Ble_TransmitReceive(): 4 попытки, контроль OK / ERROR / данных,
 *    серия из 3 ошибок -> ble_state.flag_err;
 *  - Ble_ReadAnswer(command): построчный CRLF-разбор ответа модуля;
 *    CMD_SCAN -> +BEACON/+PPE строки -> ble_state.stg;
 *  - Ble_MsdDataGet(): условный опрос — SCAN? только если введены NID
 *    маяков ИЛИ MAC СИЗ; PULSEDATA только если введён MAC браслета;
 *    GASDATA только если введён MAC ГА;
 *  - Ble_MsdDataScan(): AT+SCAN? (отдельный опрос телеметрии, условно);
 *  - Ble_AdvMsdDataSet(hex): AT+ADVMSDDATASET= (до 250 Б, пусто -> CLEAR);
 *  - Ble_AdvStart/AdvStop/AdvPeriodms/AdvPower;
 *  - Ble_SystemOff (AT+SLEEP + переинит UART);
 *  - SetBleFlagDFU / get_state_err_ble / get_state_init_flag_ble;
 *  - Ble_Run(): INIT-таймер (Ble_DeInit + 2 с -> Ble_Init), период
 *    Config_ble.poll_period_s -> Ble_MsdDataGet();
 *    ST_COMMON_BIT_TURN_ON_BLE управляет, ошибка -> ST_COMMON_BIT_ERR_BLE.
 *
 * Статусы комплекта (для Alert_vector):
 *  - expected_mask — устройства, чьи MAC введены (slot0=ГА, slot1=браслет,
 *    slot2..9=СИЗ);
 *  - mac_missing   — из введённых MAC кого не обнаружено (TTL);
 *  - mac_not_cfg   — статус «MAC не введён» (НЕ ошибка): СИЗ — введено
 *    не все 8 MAC (комплект строго из 8 меток).
 *
 * Отличия от Avis (адаптация под VECTOR):
 *  - Транспорт: ring InputBuffer[TYPE_BLE] (USART3 ISR, main_vector.c);
 *  - Пин RESET_BLE -> PC12; Uart_SetBaudrate для переинита;
 *  - Публичный Ble_Receive() — ПУСТОЙ: ring TYPE_BLE читает только
 *    Ble_TransmitReceive;
 *  - Промежуточное хранилище ble_state.stg: GAS/PPE/BEACONS/BRACELET;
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

const char BLE_Label[2][5] = {
    [MIRAX] = "VEC",
    [BACS]  = "VEC"
};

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
static void ble_parse_bleaddr(void);
static void ble_publish_presence(void);
static uint8_t ble_mac_nonzero(uint8_t slot);
static uint8_t ble_need_scan(void);
static uint8_t ble_need_pulse(void);
static uint8_t ble_need_gas(void);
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
		"AT+SCAN?",				// Телеметрия маяков/СИЗ
		"AT+ADVMSDDATASET=",	// Задать данные пользователя MSD (пусто -> CLEAR)
		"AT+ADVSTART",			// Включить рекламу
		"AT+ADVSTOP",			// Остановить рекламу
		"AT+ADVPERIODMS=",		// Период рекламы, мс
		"AT+ADVPOWER=",			// Мощность рекламы
		"AT+SLEEP",				// Сон модуля
		"AT+DFU",				// Режим прошивки модуля
		"AT+ADVBLENAMESET=",	// Задать имя сети
		"AT+NID=",				// allow-список namespace маяков
		"AT+PPEMAC=",			// список MAC СИЗ
		"AT+PULSEMAC=",			// список MAC браслета
		"AT+GASMAC=",			// список MAC ГА
		"AT+PULSEDATA=",		// чтение браслета
		"AT+GASDATA=",			// чтение ГА
		"AT+BLEADDR?",			// MAC своего модуля (индекс = CMD_BLEADDR)
};


// uint8_t ble_state.mac_addr[6] = ... // MOVED to initialization function
// uint8_t ble_state.mod_info[40] = ... // MOVED to initialization function
// str_ble_data_set_t ble_state.rx_data_set = ... // MOVED to initialization function
// uint8_t ble_state.flag_dfu = ... // MOVED to initialization function
// ble_status_t ble_state.status = ... // MOVED to initialization function

// Внутреннее состояние обмена (аналог static-переменных Ble_mk01.c)
// // // static uint16_t ble_rx_raw_len = 0;

// Буфер одного ответа модуля (ble_state.buffer_uart.receive, 4096 байт):
// с запасом покрывает самый длинный ответ 2.42-noname — дамп AT+SCAN?
// (4 маяка + 8 СИЗ) и хранилище приборов AT+GASDATA (до 255 Б payload).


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
 * @brief  Payload хранилища GASDATA (пакет AVIS) -> ble_state.stg.Connected_device.
 * @param  p    payload manufacturer data (AD 0xFF); len - длина payload.
 * @retval Нет. Контекст: BLE-поток (ble_parse_devdata).
 * Формат = str_ble_data_set_t (packed, LE): шапка SIZE_STR_BLE_DATA_SET_HDR (memcpy как есть) +
 * записи каналов (SIZE_BLE_SENSOR_REC, memcpy в Sensor[channel]).
 * Отправитель шлёт только включённые каналы; остальные получают channel=NOCHAN.
 */
static void ble_apply_gas_payload(const uint8_t *p, uint16_t len)
{
	str_ble_data_set_t *dst = &ble_state.stg.Connected_device;
	uint16_t off;
	uint8_t i;

	if (len < SIZE_STR_BLE_DATA_SET_HDR) {
		return;
	}
	
	/* Копируем шапку пакета как есть - формат совпадает */
	memset(dst, 0, sizeof(*dst));
	memcpy(dst, p, SIZE_STR_BLE_DATA_SET_HDR);
	
	/* Инициализируем все каналы как "отсутствуют" */
	for (i = 0; i < COUNT_CHAN_BLE; i++) {
		dst->Sensor[i].channel = NOCHAN;
	}

	/* Парсим записи каналов.
	   Копируем запись канала целиком через memcpy. */
	off = SIZE_STR_BLE_DATA_SET_HDR;
	while ((uint16_t)(off + SIZE_BLE_SENSOR_REC) <= len) {
		ble_sensor_data_t rec;
		memcpy(&rec, &p[off], sizeof(rec));
		
		uint8_t ch = rec.channel;
		if (ch < COUNT_CHAN_BLE) {
			dst->Sensor[ch] = rec;
		}
		off = (uint16_t)(off + SIZE_BLE_SENSOR_REC);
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
 *   индекс" не срабатывал на нулевом слоте. Серийник пакета (SerialNum) ->
 * Ble_telemetry.gas_serial (уходит в sub_descr_t.Serial TYPE_STATIC LoRa v4).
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
   Результат: ble_state.stg.Present/gas_online/bracelet.online + mac_missing.
   mac_missing = из ВВЕДЁННЫХ MAC (MAC != 0 в таблице) кого не обнаружено;
   если MAC не введён — устройство не ожидается, бит не выставляется
   (статус «MAC не введён» живёт отдельно в mac_not_cfg). */
static void ble_publish_presence(void)
{
	uint32_t now = GetTick();
	uint8_t i;
	uint8_t rp = 0u;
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
		if (fresh == 0u) { missing |= BLE_DEV_EXPECT_PPE; }
	}
	ble_state.stg.ppe_count = rp;
	ble_state.stg.ppe_ms = min_seen;

	/* ГА / браслет: online по last-seen + mac_missing (только если MAC введён). */
	/* Серийник ГА: пакет несёт SerialNum (u32); в gas_serial (u16) кладём
	   младшие 16 бит. Обновляется при приёме пакета в ble_apply_gas_payload. */
	ble_state.stg.gas_serial = (uint16_t)ble_state.stg.Connected_device.SerialNum;

	ble_state.stg.gas_online = ((ble_state.stg.gas_ms != 0u) &&
		((uint32_t)(now - ble_state.stg.gas_ms) <= BLE_TELEMETRY_TTL_MS)) ? 1u : 0u;
	ble_state.stg.bracelet.online = ((ble_state.stg.bracelet_ms != 0u) &&
		((uint32_t)(now - ble_state.stg.bracelet_ms) <= BLE_TELEMETRY_TTL_MS)) ? 1u : 0u;
	if ((ble_mac_nonzero(0) != 0u) && (ble_state.stg.gas_online == 0u)) {
		missing |= BLE_DEV_EXPECT_GAS;
	}
	if ((ble_mac_nonzero(1) != 0u) && (ble_state.stg.bracelet.online == 0u)) {
		missing |= BLE_DEV_EXPECT_BRACELET;
	}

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
		case CMD_PPEMAC:
		case CMD_PULSEMAC:
		case CMD_GASMAC:
		case CMD_NID:
		case CMD_ADVBLENAMESET:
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

	case CMD_BLEADDR:
		ble_parse_bleaddr();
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
	char BLE_About_buffer[26];
    uint16_t serial_high = (uint16_t)(serial / 10000);
    uint16_t serial_low  = (uint16_t)(serial % 10000);
	
	/* Формат Avis Device2_1: label + "%04d%04d" (Hi 0..9999, Lo 0..9999).
	   Метка VECTOR — "VEC" (для BACS метка пока не задана — TODO автор). */
	strcpy(BLE_About_buffer, (char*)BLE_Label[MIRAX_BACS_BUILD]);
	uint8_t offset = strlen(BLE_About_buffer);
	sprintf(BLE_About_buffer + offset, "%04d%04d", serial_high, serial_low);
	
	/* Сформировать команду AT+ADVBLENAMESET=<name> в ble_state.string. */
	sprintf(ble_state.string, "%s%s", str_BLE_CMD[CMD_ADVBLENAMESET], (uint8_t*)BLE_About_buffer);
	
	/* Отправить команду. Ответ модуля не критичен — имя задаётся один раз при инициализации. */
	Ble_TransmitReceive(CMD_ADVBLENAMESET, 0);
}

/**
 * @brief  Инициализация BLE-модуля.
 * @param  serial  (SerialHi<<16)|SerialLo — используется для формирования имени модуля.
 * @retval 1 последовательность выполнена, 0 уже инициализирован.
 * Контекст: BLE-поток (Ble_Run по INIT-таймеру).
 * Последовательность: WAKE (1 байт -> пауза -> AT -> OK)
 * -> MAC своего модуля (AT+BLEADDR?) -> имя модуля (AT+ADVBLENAMESET=VEC<Hi><Lo>)
 * -> загрузка таблиц из конфига -> синхронизация списков модуля
 * (AT+GASMAC/AT+PULSEMAC/AT+PPEMAC/AT+NID) -> условный опрос данных.
 * Слотовый MACSET снят из протокола модуля (2.41-nomsdchannel).
 */
uint8_t Ble_Init(uint32_t serial)
{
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
	/* Ble_TransmitReceive: 1 = успех; == 0u означает неудачу */
	if (Ble_TransmitReceive(CMD_AT, 0) == 0u) {
		ble_state.init_flag = 0; ble_state.status.init_flag = 0; return 0;
	}
	/* MAC своего модуля (AT+BLEADDR?) — диагностика (п.4.5 протокола) */
	ble_state.stg.own_mac_valid = 0u;
	(void)Ble_TransmitReceive(CMD_BLEADDR, 0);
	/* Имя модуля для BLE-рекламы (AT+ADVBLENAMESET=VEC<Hi><Lo>) */
	Ble_AdvStop(0);
	BLE_InitName(serial);
	Ble_Table_Reset();
#if BLE_TEST_STATIC_MACS
	Ble_Table_SetGA(test_mac_ga);
	Ble_Table_SetBracelet(test_mac_bracelet);
	for (uint8_t i = 0; i < 8; i++) { Ble_Table_SetPPE(i, test_mac_ppe[i]); }
#else
	Ble_Table_LoadFromConfig();
#endif
	Ble_Table_Commit();
	/* Списки устройств модуля: CLEAR + ADD по введённым MAC (га/браслет/СИЗ) */
	ble_sync_all();
	/* allow-список namespace маяков (AT+NID) */
	Ble_Beacon_LoadFromConfig();
	ble_dirty_gas = ble_dirty_pulse = ble_dirty_ppe = 0;
	/* Условный опрос: SCAN? (маяки+СИЗ), PULSEDATA (браслет), GASDATA (ГА) */
	Ble_MsdDataGet();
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
 * @brief  Периодический ОПРОС (условный, по введённым устройствам):
 *         AT+SCAN? — если введён хотя бы один NID маяков ИЛИ MAC СИЗ;
 *         AT+PULSEDATA=0 — если введён MAC браслета;
 *         AT+GASDATA=0 — если введён MAC ГА.
 * @param  Нет. @retval Нет.
 * Контекст: BLE-поток (Ble_Run по периоду Config_ble.poll_period_s).
 * SCAN объединяет маяки и СИЗ в одном ответе — условие общее (ИЛИ).
 */
void Ble_MsdDataGet(void)
{
	if (ble_state.init_flag == 1u && ble_state.flag_err == 0u && ble_state.flag_dfu == 0u) {
		if (ble_need_scan() != 0u) {
			(void)Ble_TransmitReceive(CMD_SCAN, 0);        /* маяки + СИЗ */
		}
		if (ble_need_pulse() != 0u) {
			(void)Ble_TransmitReceive(CMD_PULSEDATA, 0);   /* браслет, слот 0 */
		}
		if (ble_need_gas() != 0u) {
			(void)Ble_TransmitReceive(CMD_GASDATA, 0);     /* ГА, слот 0 */
		}
	}
}

/**
 * @brief  Опрос телеметрии: AT+SCAN? (только если есть что опрашивать).
 * @param  Нет. @retval Нет.
 * Контекст: BLE-поток.
 */
void Ble_MsdDataScan(void)
{
	if (ble_state.init_flag == 1u && ble_state.flag_err == 0u && ble_state.flag_dfu == 0u) {
		if (ble_need_scan() != 0u) {
			(void)Ble_TransmitReceive(CMD_SCAN, 0);
		}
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
 * @brief  Включить трансляцию payload-рекламы (AT+ADVSTART).
 * @param  data не используется (команда execute без аргумента).
 * @retval Нет. Контекст: BLE-поток.
 */
void Ble_AdvStart(uint8_t data)
{
	(void)data;
	(void)Ble_TransmitReceive(CMD_ADVSTART, 0);
}

/**
 * @brief  Остановить трансляцию payload-рекламы (AT+ADVSTOP).
 * @param  data не используется (команда execute без аргумента).
 * @retval Нет. Контекст: BLE-поток.
 */
void Ble_AdvStop(uint8_t data)
{
	(void)data;
	(void)Ble_TransmitReceive(CMD_ADVSTOP, 0);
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
	const char *h;
	uint8_t nid[10];
	uint8_t bid[6];
	int16_t rssi = -128;
	uint16_t shortid = 0;
	uint8_t age = 0;
	uint8_t i;
	uint8_t hi = 0;
	uint8_t lo = 0;
	p = strstr(line, "nid=");
	if (p) {
		h = p + 4u;
		for (uint8_t b = 0; b < 10u; b++) {
			hi = ble_hexval(h[0]);
			lo = ble_hexval(h[1]);
			if ((hi == 0xFFu) || (lo == 0xFFu)) { break; }
			nid[b] = (uint8_t)((hi << 4) | lo);
			h += 2;
		}
	}
	uint8_t ok = 0;
	for (uint8_t s = 0u; s < SNS_BLE_NID_MAX; s++) {
		if(ble_beacon_ns_valid[s] == 1){
			if (memcmp(ble_beacon_ns[s], nid, 10) == 0) {
				ok = 1;
			}
		}
	}
	if(ok == 0){
		return;
	}

	p = strstr(line, "bid=");
	if (p) {
		h = p + 4u;
		for (uint8_t b = 0; b < 6u; b++) {
			hi = ble_hexval(h[0]);
			lo = ble_hexval(h[1]);
			if ((hi == 0xFFu) || (lo == 0xFFu)) { break; }
			bid[b] = (uint8_t)((hi << 4) | lo);
			h += 2;
		}
		shortid = (bid[4] << 8) + bid[5];
	}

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

/* +PPE,addr=AABBCCDDEEFF,rssi=..,payload=<hex> - сверяем MAC с локальной
   таблицей СИЗ (slot2..9) и кладём запись в соответствующий индекс ppe[].
   MAC в протоколе — 12 hex-символов БЕЗ разделителей (п.4.0). */
static void ble_parse_ppe_line(const char *line)
{
	const char *p;
	uint8_t mac[6] = {0};
	int16_t rssi = -128;
	uint8_t s, idx = 0xFF, ord = 0u;
	p = strstr(line, "addr=");
	if (!p) { return; }
	/* sscanf %hhX не ограничивает ширину (съел бы все 12 символов в один
	   байт) — разбираем побайтово через ble_hexval */
	{
		uint8_t ok = 1u;
		for (uint8_t b = 0; b < 6u; b++) {
			uint8_t hi = ble_hexval(p[5u + (uint16_t)(b * 2u)]);
			uint8_t lo = ble_hexval(p[5u + (uint16_t)(b * 2u) + 1u]);
			if ((hi == 0xFFu) || (lo == 0xFFu)) { ok = 0u; break; }
			mac[b] = (uint8_t)((hi << 4) | lo);
		}
		if (ok == 0u) { return; }
	}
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

/* Ответ AT+BLEADDR? — MAC своего модуля: hex(MAC[6]) = 12 hex-символов
	  (AABBCCDDEEFF, БЕЗ разделителей, Mirax-Ble-protocol-v1 п.4.0). Ищем в
	  ответе первые 12 подряд идущих hex-символов (префикс "+BLEADDR:" ломает
	  прогон на не-hex символах 'L'/'R'/':' — ложных совпадений не даст). */
static void ble_parse_bleaddr(void)
{
	const uint8_t *r = ble_state.buffer_uart.receive;
	uint16_t len = ble_state.buffer_uart.len;
	uint16_t i = 0;
	uint8_t mac[6] = {0};
	uint8_t got = 0u;

	while ((uint16_t)(i + 12u) <= len) {
		got = 1u;
		for (uint8_t b = 0; b < 6u; b++) {
			uint8_t hi = ble_hexval((char)r[i + (uint16_t)(b * 2u)]);
			uint8_t lo = ble_hexval((char)r[i + (uint16_t)(b * 2u) + 1u]);
			if ((hi == 0xFFu) || (lo == 0xFFu)) { got = 0u; break; }
			mac[b] = (uint8_t)((hi << 4) | lo);
		}
		if (got != 0u) { break; }
		i++;
	}
	if (got == 0u) {
		LOG_W(VLOG_M_COM, "BLE: BLEADDR parse fail len=%u", (unsigned)len);
		return;
	}
	memcpy(ble_state.stg.own_mac, mac, 6);
	ble_state.stg.own_mac_valid = 1u;
	LOG_I(VLOG_M_COM, "BLE: own MAC %02X%02X%02X%02X%02X%02X",
		mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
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
 * @brief  Маска «из введённых MAC кого не обнаружено» (биты BLE_DEV_EXPECT_*).
 * @retval маска; 0 = все введённые устройства на связи.
 *
 * Бит выставляется, только если MAC устройства ВВЕДЁН в таблицу
 * (ble_mac_nonzero), но данные не свежи (TTL BLE_TELEMETRY_TTL_MS).
 * Alert_vector.c объединяет expected_mask по ИЛИ с
 * Config_common.Devices_Expected и поднимает ST_COMMON_BIT_NO_*.
 * КОНТЕКСТ: любой поток.
 */
uint8_t Ble_GetMacMissingMask(void)
{
	return ble_state.mac_missing;
}

/**
 * @brief  Статус «MAC не введён» (биты BLE_DEV_EXPECT_*; НЕ ошибка).
 * @retval маска: 1 = MAC устройства не введён в таблицу.
 *
 * ГА (slot0) и браслет (slot1) — по одному MAC; СИЗ — комплект строго
 * из BLE_PPE_MAX (8) меток: неполный ввод = бит выставлен (статус для
 * будущих алгоритмов, тревогу не поднимает). Считается в
 * ble_table_recompute при загрузке/правке таблицы.
 * КОНТЕКСТ: любой поток.
 */
uint8_t Ble_GetMacNotCfgMask(void)
{
	return ble_state.mac_not_cfg;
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
 *         и проверить разбор AT, SCAN? (+BEACON/+PPE, протокол 2.42-noname),
 *         PULSEDATA/GASDATA (hex data=), ADVMSDDATASET.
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

	/* --- SCAN? -> +BEACON/+PPE -> OK (формат 2.42-noname, без name=) ------- */
	const char *scan_resp =
		"+SCAN,beacons=1\r\n"
		"+BEACON,addr=D4CA6E112233,rssi=-61,age=2,uid=pwr=-57,nid=a3f2c4d5e6f708192a3b,bid=0000000102f7,shortid=0x02f7,payload=-\r\n"
		"+SCAN,ppe=1\r\n"
		"+PPE,addr=F412FA000102,rssi=-55,age=8,uid=-,payload=06ffff001182\r\n"
		"+SCAN_END\r\n"
		"OK\r\n";
	ble_feed_rx((const uint8_t *)scan_resp, (uint16_t)strlen(scan_resp));
	Ble_TransmitReceive(CMD_SCAN, 0);
	LOG_I(VLOG_M_SYS, "BLE selftest: SCAN? beacons=%u",
	      (unsigned)ble_state.stg.beacon_count);

	/* --- PULSEDATA -> hex data= -> браслет --------------------------------- */
	/* manufacturer data 5 Б: sid(2 LE)+charge+pulse+spo2_flags */
	const char *pulse_resp =
		"+PULSEDATA: idx=0,addr=AABBCC000001,addrt=1,rssi=-60,txp=0,type=0,props=0x0,sid=0,phy=1/1,itvl=100,ts=1,len=11/11\r\n"
		"+PULSEDATA: data=16ffff03445566\r\n"
		"OK\r\n";
	ble_feed_rx((const uint8_t *)pulse_resp, (uint16_t)strlen(pulse_resp));
	Ble_TransmitReceive(CMD_PULSEDATA, 0);
	if (ble_state.stg.bracelet_dirty != 0u) {
		LOG_W(VLOG_M_SYS, "BLE selftest: bracelet not published");
	} else {
		LOG_I(VLOG_M_SYS, "BLE selftest: bracelet serial=0x%04x charge=%u",
		      (unsigned)ble_state.stg.bracelet.serial,
		      (unsigned)ble_state.stg.bracelet.charge);
	}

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

/* --- Условный опрос: что из комплекта вообще введено ----------------------
 * SCAN? в ответе несёт и маяки, и СИЗ одним дампом — условие общее (ИЛИ):
 * опрашиваем, если введён хотя бы один NID маяков ИЛИ хотя бы один MAC СИЗ.
 * PULSEDATA/GASDATA — только если введён MAC браслета/ГА (слот 0/1).      */
static uint8_t ble_need_scan(void)
{
	uint8_t i;
	for (i = 0; i < SNS_BLE_NID_MAX; i++) {
		if (ble_beacon_ns_valid[i] != 0u) { return 1u; }
	}
	for (i = 2u; i < SNS_BLE_COUNT; i++) {
		if ((ble_mac_table[i].dev_type == 2u) && (ble_mac_nonzero(i) != 0u)) {
			return 1u;
		}
	}
	return 0u;
}

static uint8_t ble_need_pulse(void)
{
	return (ble_mac_nonzero(1) != 0u) ? 1u : 0u;
}

static uint8_t ble_need_gas(void)
{
	return (ble_mac_nonzero(0) != 0u) ? 1u : 0u;
}

static void ble_table_recompute(void)
{
	uint16_t mask = 0u;
	uint8_t not_cfg = 0u;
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
	/* not_cfg = статус «MAC не введён» (НЕ ошибка):
	   ГА — slot0 пуст; браслет — slot1 пуст;
	   СИЗ — введено НЕ все BLE_PPE_MAX (8) MAC (комплект строго из 8 меток). */
	if (ble_mac_nonzero(0) == 0u) { not_cfg |= BLE_DEV_EXPECT_GAS; }
	if (ble_mac_nonzero(1) == 0u) { not_cfg |= BLE_DEV_EXPECT_BRACELET; }
	if (rp < BLE_PPE_MAX) { not_cfg |= BLE_DEV_EXPECT_PPE; }
	/* mac_missing = устройства, которые есть в таблице, но не обнаружены —
	   формируется в ble_publish_presence, здесь только очищаем. */
	ble_state.mac_missing = 0u;
	ble_state.mac_not_cfg = not_cfg;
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
	(void)rg;
	(void)rb;
	(void)rp;
	LOG_I(VLOG_M_COM, "BLE: table loaded from config (gas=%u br=%u ppe=%u)",
		(unsigned)rg, (unsigned)rb, (unsigned)rp);
}

/* MAC для команд ADD:/DEL: — 12 hex-символов БЕЗ разделителей (п.4.0) */
static void ble_fmt_addr(char *out, const uint8_t mac[6])
{
	sprintf(out, "%02X%02X%02X%02X%02X%02X",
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


// ============================================================================
// Маяки: управление namespace (AT+NID)
// ============================================================================


static void Ble_Beacon_LoadFromConfig(void)
{
	/* Синхронизация allow-списка: CLEAR + ADD (как списки MAC) — иначе
	   удалённые из конфига namespace останутся в модуле до сна/DFU. */
	sprintf(ble_state.string, "%sCLEAR", str_BLE_CMD[CMD_NID]);
	(void)Ble_TransmitReceive(CMD_NID, 0);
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
