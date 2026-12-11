/**
 * @file Ble_vector.h
 * @brief BLE-модуль MK01: AT-протокол (сторона УПРАВЛЕНИЯ модулем) + ПРОТОКОЛ
 *        ОБМЕНА v1 (docs/Mirax-Ble-protocol-v1.md).
 *
 * Часть 1 - управление модулем: порт Ble_mk01.c/h из Avis по решению автора
 * (п.2): "полностью копируешь весь функционал, кроме BLE_CMD_ADVMSDDATASET,
 * которую заменяем обычным запросом BLE_CMD_ADVMSDDATAGET, и на которую нам
 * отвечают структурой. И так периодически опрашиваем". Полный набор команд
 * модуля сохранён (AT/имя/период/мощность/старт/сон/DFU/SYSTEMOFF/BLEADDR?/
 * MODINFO?/ADVMSDDATAGET).
 *
 * Часть 2 - ПРОТОКОЛ ДАННЫХ v1: что именно приходит в ответе
 * ADVMSDDATAGET. Трекер читает по BLE данные, которые затем уходят в LoRa v4
 * (Mirax-Lora-protocol-v4.md): BLE-маяки (блок BLEBeacons), СИЗ (блок PPE) и
 * под-устройства (одно из них - газоанализатор AVIS, секция SUB_TYPE_GAS).
 * Первый байт любого пакета - Header: биты 7..4 = тип пакета, биты 3..0 =
 * версия протокола (у нас = BLE_PROTO_VER = 1). Legacy-пакет Avis начинается
 * с 0x02 (data_struct_ver=2, тип 0) - по старшему nibble 0 он однозначно
 * отличается от пакетов v1 и принимается КАК ЕСТЬ (существующие приборы AVIS
 * перепрошивать не нужно). Ограничение автора: пакет <= 256 байт
 * (BLE_DATA_SET_MAX_SIZE); по UART ответ приходит hex-ASCII, поэтому буфер
 * приёма модуля 520 байт.
 *
 * Принятые пакеты раскладываются в промежуточное хранилище ble_stg
 * (Ble_vector.c), а оттуда ВЫХОДНЫМ мостом Ble_Control_States_Update() -
 * в Connected_device (SNS_Dev_Type - каналы AVIS, shared_types.h) и
 * Ble_telemetry (маяки/СИЗ/признак AVIS); ВХОДНОЙ мост
 * Ble_UpdateInputData() читает для модуля серийник/биты State/тип сборки
 * (мосты - п.66, симметрично LoRa п.63). Читатель обоих массивов - LoRa v4
 * (Lora_S7678S.c) и индикация; свежесть данных - по *_ms меткам
 * (BLE_TELEMETRY_TTL_MS).
 *
 * Обмен СО СВОИМ модулем - синхронный (Ble_TransmitReceive: 4 попытки,
 * контроль OK/ERROR, стандартный паттерн). Байты USART3 складывает ISR в ring
 * InputBuffer[TYPE_BLE] (main_vector.c); читает ring ТОЛЬКО Ble_TransmitReceive
 * - публичный Ble_Receive() (вызов из BLE Task, п.65) оставлен пустым, чтобы
 * не выедать ответы модуля (в Avis Receiver Task BLE тоже не обслуживает).
 *
 * Управление: CONFIG_BLE (config_device.h), USART_BLE (huart3, PC4/PC5,
 * 115200), пин BLE_RESET (PC12). Запуск из BLE Task (п.65) - Ble_Run()
 * (переопределяет weak-заглушку main_vector.c), скелет - Avis Ble_Run():
 * INIT-таймер -> Ble_Init(serial); SET-таймер -> Ble_MsdDataGet() (опрос);
 * SLEEP-таймер -> Ble_MsdDataSleep(); ошибка 3 серий подряд ->
 * ST_COMMON_BIT_ERR_BLE (общая ошибка BLE).
 *
 * Имя модуля: BLE_Label[сборка] + серийный номер (SerialHi/SerialLo, формат
 * %04d%04d как у Avis Device2_1). НАБОР МЕТКИ VECTOR - за автором (TODO,
 * временно "VEC").
 *
 * ВНИМАНИЕ: файл реализует ПРЕЖНЮЮ редакцию протокола данных BLE (ответ
 * DATAGET с Header-байтом, пакеты BEACONS/PPE/SUBDEV/AGG + legacy Avis).
 * ДЕЙСТВУЮЩАЯ спецификация - docs/Mirax-Ble-protocol-v1.md (MAC-фильтр по
 * слотам, MSDGETALL/MSDGET, маяки Eddystone, мост конфигуратора Modbus RTU);
 * код будет приведён к ней, комментарии ниже описывают ТЕКУЩЕЕ состояние.
 */
#ifndef __BLE_VECTOR_H
#define __BLE_VECTOR_H

#ifdef __cplusplus
extern "C" {
#endif

#include "stm32u5xx_hal.h"
#include "config_device.h"   /* CONFIG_BLE - ОБЯЗАТЕЛЬНО до #if (без него
                                макрос не определён в точке #if и весь модуль
                                молча вырезается даже при CONFIG_BLE=1)       */
#include <stdint.h>
#include <string.h>

#if CONFIG_BLE
#include "shared_types.h"    /* ble_beacon_t/ble_ppe_item_t/BLE_TELEMETRY  */

#define BLE_TRANSMIT_REPEAT		(4)			// Количество попыток отправить пакет
#define BLE_ERROR_DATA_REPEAT	(3)			// Допустимое количество серий с ошибками

// Максимальный размер пакета протокола v1 (ограничение автора). Ответ
// ADVMSDDATAGET приходит hex-ASCII (2 символа на байт + эхо + "OK") - буфер
// приёма модуля 520 байт (см. Ble_vector.c).
#define BLE_DATA_SET_MAX_SIZE	(256)

#define BLE_WAIT_UART_TIMEOUT	(35u)		// мс ожидания ответа модуля (стандартный паттерн)
#define BLE_WAIT_UART_DELAY		(5u)		// мс добавки на дотекание хвоста ответа

// Метки ответа модуля на AT-команду (в Avis - массивы AdvOK/AdvERROR;
// спецификация Mirax-Ble-protocol-v1 §4.0: ответ = [данные + 0x0D], затем
// «OK» или «ERROR»). Ищутся strstr() в Ble_ReadAnswer - см. BLE_RES_*.
#define BLE_RES_OK				("OK")
#define BLE_RES_ERROR			("ERROR")

// Период опроса модема (мс) — тестовое значение
#define BLE_POLL_PERIOD_MS		(2000u)
// При инициализации брать MAC из ручных массивов внутри Ble_vector.c
#define BLE_TEST_STATIC_MACS		(1)

// Команды AT-протокола модуля MK01 (строковый индекс = BLE_CMD_t)
typedef enum {
	CMD_AT = 0,
	CMD_MACSET,
	CMD_SCAN,
	CMD_ADVMSDDATASET,
	CMD_ADVSTART,
	CMD_ADVSTOP,
	CMD_ADVPERIODMS,
	CMD_ADVPOWER,
	CMD_SLEEP,
	CMD_SYSTEMOFF,
	CMD_DFU,
	CMD_BLEADDR,
	CMD_ADVBLENAMESET,
	CMD_NID,
	CMD_PPEMAC,
	CMD_PULSEMAC,
	CMD_GASMAC,
	CMD_PULSEDATA,
	CMD_GASDATA,
	CMD_COUNT,
	CMD_UNKNOWN
} BLE_CMD_t;

//===========================================================================================================================
// ПРОТОКОЛ ДАННЫХ v1 (docs/Mirax-Ble-protocol-v1.md)
// Header каждого пакета: биты 7..4 = тип (BLE_PKT_*), биты 3..0 = версия.
// Пакет Avis (str_ble_data_set_t) начинается с байта data_struct_ver: тип 0
// (GAS_LEGACY). ВЕРСИЯ 3 = канал 6 байт (Setting_channel u16, решение автора,
// п.65); версия 2 (5 байт/канал) - старые приборы AVIS, принимается как есть.
//===========================================================================================================================
#define BLE_PROTO_VER			(1u)	// версия протокола v1 (нижний nibble Header)

typedef enum {
	BLE_PKT_GAS_LEGACY = 0,		// пакет Avis v2 (str_ble_data_set_t, байт 0x02)
	BLE_PKT_BEACONS    = 1,		// список видимых маяков (модуль -> MCU), Header 0x11
	BLE_PKT_PPE        = 2,		// список видимых СИЗ (модуль -> MCU), Header 0x21
	BLE_PKT_SUBDEV     = 3,		// расширенный пакет под-устройства (с серийником), Header 0x31
	BLE_PKT_BEACON_ADV = 4,		// реклама ОДНОГО маяка (маяк -> модуль), Header 0x41
	BLE_PKT_PPE_ADV    = 5,		// реклама ОДНОЙ метки СИЗ (метка -> модуль), Header 0x51
	BLE_PKT_AGG        = 15		// агрегат: BlockMask + блоки (всё одним пакетом), Header 0xF1
} BLE_PKT_TYPE;

#define BLE_PKT_HEADER(type)	((uint8_t)(((type) << 4) | BLE_PROTO_VER))

#define COUNT_CHAN_BLE			(7u)	// каналов в газовом пакете (как COUNT_CHAN_BLE в Avis)

// Один канал газового пакета - 6 БАЙТ (решение автора, PLAN п.65): как
// sensor_data_t Avis (код газа + концентрация LE + состояние), НО установки
// канала - 2 байта LE: в них живут биты DEVICE_SETTING_CHAN (8..12: EC/
// OXYGEN/FID/UART/TK) и маски MEASURE_*/дискретность - в u8 биты 8..12 не
// помещались. Legacy-пакеты ver 2 (5 байт/канал, Setting u8) трекер
// по-прежнему принимает (Ble_ParsePacket): Setting = младший байт.
typedef struct
{
	uint8_t Type_gas;			// Код типа газа/канала (num_formula_gas отправителя)
	uint8_t Concentration[2];	// Концентрация LE (единицы отправителя: он уже
								//  применил Discreteness*conversion_factor_rf)
	uint8_t State_channel;		// Статус канала отправителя (StateErr & 0x7F)
	uint16_t Setting_channel;	// Установки канала LE: DEVICE_SETTING_CHAN + MEASURE_* (shared_types.h)
} ble_sensor_data_t;			// 6 байт

// Пакет под-устройства AVIS (наследник str_ble_data_set_t Avis): шапка 6 байт
// (версия, id, версии железа/ПО, заряд, маска каналов) + 6 байт на канал
// (Setting_channel u16 - п.65). Максимум 6 + 6*7 = 48 байт; отправитель
// передаёт 6 + 6*popcount(sensors_enabled). Первый байт = Header v1-стиля
// (тип 0 GAS_LEGACY): 0x03 = текущий формат; 0x02 = legacy 5 байт/канал
// (старые приборы AVIS - разбираются отдельной веткой Ble_ParsePacket).
typedef struct __attribute__((packed)) str_ble_data_set_t
{
	uint8_t data_struct_ver;	// = 3 (BLE_DATA_STRUCT_VER); 2 = legacy (5 байт/канал)
	uint8_t dev_id;				// идентификатор модели отправителя (DIVICE_ID_BLE Avis)
	uint8_t dev_hw_ver;			// версия железа отправителя
	uint8_t dev_fw_ver;			// версия ПО отправителя
	uint8_t charge;				// заряд батареи отправителя, %
	uint8_t sensors_enabled:5;	// битовая маска включённых каналов (бит0 = канал0)
	uint8_t rfu:3;				// резерв
	ble_sensor_data_t sensors[COUNT_CHAN_BLE];
} str_ble_data_set_t;

#define BLE_DATA_STRUCT_VER			(3u)	// текущая версия пакета AVIS (Setting u16, п.65)
#define SIZE_STR_BLE_DATA_SET_HDR	(6u)	// шапка пакета AVIS (без каналов)
#define SIZE_BLE_SENSOR_REC_V3		(6u)	// канал ver 3 (Setting_channel u16)
#define SIZE_BLE_SENSOR_REC_V2		(5u)	// канал ver 2 legacy (Setting_channel u8)

// Пакет BEACONS (модуль -> MCU): список маяков, отфильтрованных по нашему
// UUID. Запись ble_beacon_t (shared_types.h) = 4 байта и БАЙТ-В-БАЙТ совпадает
// с ble_beacon_t LoRa v4 п.4.7 (ShortID u16 LE + Rssi i8 + Battery u8).
typedef struct __attribute__((packed))
{
	uint8_t Header;					// 0x11 = BLE_PKT_HEADER(BLE_PKT_BEACONS)
	uint8_t Count;					// число маяков в пакете (<= BLE_BEACONS_MAX)
	ble_beacon_t Beacons[BLE_BEACONS_MAX];
} ble_pkt_beacons_t;

// Реклама ОДНОГО маяка (маяк -> модуль, в manufacturer data): наш общий UUID
// (фильтр модуля) + этот пакет. ShortID зашит при монтаже, RSSI добавляет
// модуль-приёмник (в список BEACONS).
typedef struct __attribute__((packed))
{
	uint8_t  Header;				// 0x41 = BLE_PKT_HEADER(BLE_PKT_BEACON_ADV)
	uint16_t ShortID;				// короткий ID (minor/instance), LE
	uint8_t  Battery;				// 0 разряжен / 1 предупреждение / 2 норма
} ble_pkt_beacon_adv_t;				// 4 байта

// Пакет PPE (модуль -> MCU): список видимых меток СИЗ. Запись 6 байт.
typedef struct __attribute__((packed))
{
	uint8_t  PpeType;				// тип СИЗ (приложение LoRa v4: 0 каска, 1 привязь...)
	uint16_t Serial;				// заводской идентификатор единицы, LE
	uint8_t  Charge;				// 0 разряжен / 1 предупреждение / 2 норма
	int8_t   Rssi;					// уровень сигнала, дБм
	uint8_t  Flags;					// бит0 = СИЗ надето/присутствует (Present)
} ble_ppe_wire_t;

typedef struct __attribute__((packed))
{
	uint8_t Header;					// 0x21 = BLE_PKT_HEADER(BLE_PKT_PPE)
	uint8_t Count;					// число меток (<= BLE_PPE_MAX)
	ble_ppe_wire_t Items[BLE_PPE_MAX];
} ble_pkt_ppe_t;

// Реклама ОДНОЙ метки СИЗ (метка -> модуль, в manufacturer data).
typedef struct __attribute__((packed))
{
	uint8_t  Header;				// 0x51 = BLE_PKT_HEADER(BLE_PKT_PPE_ADV)
	uint8_t  PpeType;				// тип СИЗ
	uint16_t Serial;				// заводской идентификатор, LE
	uint8_t  State;					// биты 0..1 = заряд (0/1/2), бит7 = надето
} ble_pkt_ppe_adv_t;				// 5 байт

// Пакет SUBDEV (расширенный, под-устройство -> MCU): то же, что пакет Avis,
// ПЛЮС заводской серийник (legacy его не несёт). Каналы - 6 байт (Setting
// u16, п.65); трекер принимает и legacy Avis ver 2/3, и SUBDEV.
typedef struct __attribute__((packed))
{
	uint8_t  Header;				// 0x31 = BLE_PKT_HEADER(BLE_PKT_SUBDEV)
	uint16_t SerialLo;				// заводской номер (младшая часть), LE
	uint16_t SerialHi;				// заводской номер (старшая часть), LE
	uint8_t  dev_hw_ver;
	uint8_t  dev_fw_ver;
	uint8_t  charge;
	uint8_t  sensors_enabled:5;
	uint8_t  rfu:3;
	ble_sensor_data_t sensors[COUNT_CHAN_BLE];
} ble_pkt_subdev_t;					// 51 байт (9 + 6*7)

// Пакет AGG (модуль -> MCU): всё одним пакетом (предпочтительный вариант
// автора). BlockMask: бит0 = GAS (str_ble_data_set_t ЦЕЛИКОМ, до 48 байт),
// бит1 = BEACONS (Count + 4×Count, БЕЗ байта Header), бит2 = PPE
// (Count + 6×Count, БЕЗ байта Header). Блоки по возрастанию битов.
#define BLE_AGG_BLOCK_GAS		(1u << 0)
#define BLE_AGG_BLOCK_BEACONS	(1u << 1)
#define BLE_AGG_BLOCK_PPE		(1u << 2)
typedef struct __attribute__((packed))
{
	uint8_t Header;					// 0xF1 = BLE_PKT_HEADER(BLE_PKT_AGG)
	uint8_t BlockMask;				// BLE_AGG_BLOCK_*
	uint8_t Blocks[BLE_DATA_SET_MAX_SIZE - 2];
} ble_pkt_agg_t;

// Строки команд модуля MK01
extern const char *str_BLE_CMD[];
// MAC-адрес своего модуля (ответ на BLEADDR?)
// Информация о модуле (ответ на MODINFO?)
// Данные, принятые последним успешным опросом ADVMSDDATAGET (сырьё пакета AVIS)
// Флаг режима прошивки модуля (DFU)
// Состояние BLE-подсистемы (диагностика/отладка, поле "ble" в tasks_status)
typedef struct {
	uint32_t cnt_tx;			// отправлено AT-команд (Ble_TransmitReceive)
	uint32_t cnt_ok;			// получено OK
	uint32_t cnt_error;			// получено ERROR от модуля
	uint32_t cnt_noanswer;		// нет ответа за BLE_WAIT_UART_TIMEOUT
	uint32_t cnt_unknown;		// прочий мусор вместо OK/ERROR
	uint32_t cnt_datasets;		// успешно принятых пакетов AVIS (legacy/SUBDEV)
	uint32_t cnt_beacons;		// принятых пакетов BEACONS/AGG с маяками
	uint32_t cnt_ppe;			// принятых пакетов PPE/AGG с СИЗ
	uint8_t  init_flag;			// модуль инициализирован (Ble_Init вернул 1)
	uint8_t  flag_err;			// ошибка обмена (Avis: Ble_flag_err)
	uint8_t  counter_err;		// серии ошибок подряд (>= BLE_ERROR_DATA_REPEAT -> общая ошибка)
	uint8_t  cmd_last;			// последняя команда (BLE_CMD_t)
	uint8_t  last_pkt_type;		// тип последнего разобранного пакета (BLE_PKT_TYPE)
	uint8_t  last_rx_len;		// длина последнего сырого ответа
	uint8_t  last_rx[32];		// последний сырой ответ (диагностика, ASCII)
} ble_status_t;

// --- Служебные структуры модуля (перенесены из Ble_vector.c) ----------------
// ВАЖНО: объявлены ПОСЛЕ протокольных типов (str_ble_data_set_t,
// ble_pkt_subdev_t, ble_status_t), на которые они опираются.
#define BLE_MAX_INFO_LINES  (8u)
#define BLE_HEX_STR_SIZE    (2048u)

// Буфер одного ответа модуля (4096 = полный AT+MSDGETALL hex-образ).
typedef struct {
	uint8_t receive[4096];
	uint8_t check;
	uint16_t len;
} buffer_uart_ble_t;

// Результат построчного CRLF-разбора ответа модуля.
typedef struct {
	uint8_t  info_lines[BLE_MAX_INFO_LINES][80];
	uint8_t  info_count;
	uint8_t  hex_str[BLE_HEX_STR_SIZE];
	uint16_t hex_len;
	uint8_t  got_ok;
	uint8_t  got_error;
	uint8_t  error_code;
} ble_parse_result_t;

// Входной мост (снимок основных структур, читает Ble_UpdateInputData).
typedef struct {
	uint32_t serial;
	uint8_t  label;
	uint8_t  turn_on;
} ble_input_t;

// Браслет (DevType 3): 5 байт manufacturer data.
typedef struct __attribute__((packed)) {
	uint16_t serial;
	uint8_t  charge;
	uint8_t  pulse;
	uint8_t  spo2_flags;
} ble_bracelet_t;

// Промежуточное хранилище принятых данных (писатель - только BLE-поток).
typedef struct {
	uint8_t  gas_dirty;
	uint32_t gas_ms;
	ble_pkt_subdev_t subdev;
	uint16_t subdev_len;
	uint8_t  subdev_dirty;
	uint32_t subdev_ms;
	uint16_t gas_serial;
	ble_beacon_t beacons[BLE_BEACONS_MAX];
	uint8_t  beacon_count;
	uint8_t  beacons_dirty;
	uint32_t beacons_ms;
	ble_ppe_item_t ppe[BLE_PPE_MAX];
	uint8_t  ppe_count;
	uint8_t  ppe_dirty;
	uint32_t ppe_ms;
	ble_bracelet_t bracelet;
	uint8_t  bracelet_dirty;
	uint32_t bracelet_ms;
	uint32_t ppe_seen_ms[BLE_PPE_MAX];
	uint32_t beacon_seen_ms[BLE_BEACONS_MAX];
} ble_stage_t;

// Единая структура состояния BLE-модуля (бывшие разрозненные глобалы).
typedef struct {
	uint8_t mac_addr[6];                    // было MACAddrBle
	uint8_t mod_info[40];                   // было ModInfo
	str_ble_data_set_t rx_data_set;         // было ble_rx_data_set
	uint8_t flag_dfu;                       // было BleFlagDFU
	ble_status_t status;                    // было ble_status
	uint8_t init_flag;                      // было Ble_init_flag
	uint8_t flag_err;                       // было Ble_flag_err
	uint8_t counter_err;                    // было Ble_counter_err
	char string[512];                        // было Ble_string
	uint8_t rx_raw[BLE_DATA_SET_MAX_SIZE];  // было ble_rx_raw
	buffer_uart_ble_t buffer_uart;          // было buffer_uart_ble
	ble_input_t input;                      // было ble_in
	ble_stage_t stg;                        // было ble_stg
	ble_parse_result_t parse_res;           // было ble_parse_res
	uint8_t mac_missing;                    // info: биты ALERT_DEV_EXPECT_* без MAC
	uint8_t reg_gas;
	uint8_t reg_bracelet;
	uint8_t reg_ppe;
} ble_state_t;

extern ble_state_t ble_state;

// Совместимость со старыми именами глобалов (внешние модули).
#define ble_status      (ble_state.status)
#define MACAddrBle      (ble_state.mac_addr)
#define ModInfo         (ble_state.mod_info)
#define ble_rx_data_set (ble_state.rx_data_set)
#define BleFlagDFU      (ble_state.flag_dfu)

// --- API -------------------------------------------------------------------
extern uint8_t Ble_Init(uint32_t serial);
extern void Ble_DeInit(uint8_t init);
extern void Ble_MsdDataGet(void);		// периодический опрос MSDGETALL+SCAN
extern void Ble_MsdDataScan(void);		// отдельный опрос SCAN?
extern void Ble_AdvMsdDataSet(const char *hex_str);	// данные MSD (пусто -> CLEAR)
extern void Ble_AdvStart(uint8_t data);
extern void Ble_AdvStop(uint8_t data);
extern void Ble_AdvPeriodms(uint16_t data);
extern void Ble_AdvPower(uint8_t data);
extern void Ble_SystemOff(void);
extern void SetBleFlagDFU(uint8_t data);
extern uint8_t get_state_err_ble(void);
extern uint8_t get_state_init_flag_ble(void);

// Публичная заглушка для BLE Task (ring TYPE_BLE читает только
// Ble_TransmitReceive - см. комментарий файла).
extern void Ble_Receive(void);
// Периодика из BLE Task (переопределяет weak из main_vector.c).
extern void Ble_Run(void);

// --- Mock-транспорт для тестов (BLE_TRANSPORT_MOCK) ------------------------
// Подменить UART-приём: скормить модулю ответ «как с эфира».
#ifdef BLE_TRANSPORT_MOCK
extern void ble_feed_rx(const uint8_t *data, uint16_t len);
#endif

// --- BLE-самотест (BLE_SELFTEST) -------------------------------------------
#ifdef BLE_SELFTEST
extern void Ble_RunSelftest(void);
#endif

// --- Мосты с основными структурами (п.66, симметрично LoRa п.63/65) ---------
// ВХОДНОЙ: единственное чтение основных структур в модуль - серийник
// (Sns_Cfg_struct), метка сборки (current_build_type), бит TURN_ON_BLE ->
// ble_in. Вызывается из Ble_Run() каждый проход, ПЕРЕД остальным кодом.
extern void Ble_UpdateInputData(void);
// ВЫХОДНОЙ: единственная запись принятых данных в основные массивы -
// ble_stg -> Connected_device/Ble_telemetry (целыми блоками под TX_DISABLE)
// и ERR_BLE -> Config_common.StateErr (RMW под Sys_Cfg_Lock). Вызывается
// из Ble_Run() каждый проход, ПОСЛЕ остального кода.
extern void Ble_Control_States_Update(void);

// --- Состав комплекта для статусов «Нет СИЗ/ГА/браслета» (Alert_vector) -----
// Маска битов ALERT_DEV_EXPECT_* (Alert_vector.h): какие устройства прибор
// ДОЛЖЕН видеть. Решение автора - брать состав АВТОМАТИЧЕСКИ из MAC-таблицы
// BLE-модуля (docs/Mirax-Ble-protocol-v1.md п.5): таблицу задаёт конфигуратор
// командой MACSET, читается она MSDGETALL, в записи есть DevType (1 маяк,
// 2 СИЗ, 3 браслет-пульсометр, 4 AVIS-газоанализатор).
// Разбора MAC-таблицы в модуле пока нет (см. TODO в Ble_ExpectedDevices),
// поэтому маска пустая и статусы «нет X» не взводятся. Alert_vector.c
// объединяет её по ИЛИ с Config_common.Devices_Expected (ручная маска).
// КОНТЕКСТ: любой поток (только чтение/запись одного uint16_t).
extern uint16_t Ble_ExpectedDevices(void);
extern uint8_t Ble_GetMacMissingMask(void);
extern void Ble_SetExpectedDevices(uint16_t mask);

// --- API для локальной таблицы MAC (Modbus/Menu пишут сюда, без UART) ---
extern void Ble_Table_Reset(void);
extern void Ble_Table_Commit(void);

// --- Маяки: управление namespace (AT+NID) ---
extern void Ble_Beacon_SetNamespace(uint8_t idx, const char *namespace);
extern void Ble_Beacon_ClearNamespace(uint8_t idx);
extern void Ble_Table_LoadFromConfig(void);
extern void Ble_Table_SetBracelet(const uint8_t mac[6]);
extern void Ble_Table_SetGA(const uint8_t mac[6]);
extern void Ble_Table_SetPPE(uint8_t idx, const uint8_t mac[6]);
extern uint8_t Ble_Table_IsDirty(void);
extern void Ble_Table_SendMacSet(void);

#endif /* CONFIG_BLE */

#ifdef __cplusplus
}
#endif

#endif /* __BLE_VECTOR_H */
