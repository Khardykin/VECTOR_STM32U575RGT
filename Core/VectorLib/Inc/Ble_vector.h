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
 * ДЕЙСТВУЮЩАЯ спецификация - docs/BLE_MODUL_UART_PROTOCOL.md и
 * docs/BLE_MODUL_PROTOCOL.md (модуль 2.42-noname): слотовый канал
 * MACSET/MSDGETALL снят (2.41-nomsdchannel), списки устройств задаются
 * AT+GASMAC/AT+PULSEMAC/AT+PPEMAC/AT+NID, данные читаются AT+SCAN?
 * (маяки+СИЗ) и AT+PULSEDATA/AT+GASDATA (хранилища приборов).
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

// BLE типы данных (используются внутри библиотеки)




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

// Маска ожидаемых устройств комплекта (используется в mac_missing).
// Биты: BLE_DEV_EXPECT_PPE/GAS/BRACELET — библиотеку BLE, Alert берёт
// готовое и SET/CLEAR ALERT_* биты без TTL-логики.
#define BLE_DEV_EXPECT_PPE       (0x0001u)
#define BLE_DEV_EXPECT_GAS       (0x0002u)
#define BLE_DEV_EXPECT_BRACELET  (0x0004u)

// Период опроса модема (мс) — значение по умолчанию, если в конфиге 0
#define BLE_POLL_PERIOD_MS		(2000u)
// При инициализации брать MAC из ручных массивов внутри Ble_vector.c.
// 0 = таблица из конфига (Sns_Cfg_struct.Config_ble.slot) — рабочий режим.
#define BLE_TEST_STATIC_MACS		(0)

// Команды AT-протокола модуля MK01 (строковый индекс = BLE_CMD_t).
// Протокол 2.42-noname: MACSET/MSDGETALL сняты (2.41-nomsdchannel, ERROR,134),
// BLEADDR?/SYSTEMOFF в текущем наборе нет — списки задаются GASMAC/PULSEMAC/
// PPEMAC/NID, данные читаются SCAN?/PULSEDATA/GASDATA.
typedef enum {
	CMD_AT = 0,
	CMD_SCAN,
	CMD_ADVMSDDATASET,
	CMD_ADVSTART,
	CMD_ADVSTOP,
	CMD_ADVPERIODMS,
	CMD_ADVPOWER,
	CMD_SLEEP,
	CMD_DFU,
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
#define BLE_PROTO_VER			(1u)	// версия протокола v1 (нижний nibble Header)
#define COUNT_CHAN_BLE			(COUNT_CHAN)	// каналов в газовом пакете (как COUNT_CHAN_BLE в Avis)

// Один канал газового пакета - 6 БАЙТ (решение автора, PLAN п.65): как
// sensor_data_t Avis (код газа + концентрация LE + состояние), НО установки
// канала - 2 байта LE: в них живут биты DEVICE_SETTING_CHAN (8..12: EC/
// OXYGEN/FID/UART/TK) и маски MEASURE_*/дискретность - в u8 биты 8..12 не
// помещались. Legacy-пакеты ver 2 (5 байт/канал, Setting u8) трекер
// по-прежнему принимает (Ble_ParsePacket): Setting = младший байт.
typedef struct
{
	uint8_t           	channel;
	uint32_t	        Setting;
	uint16_t			num_formula_gas;
	uint32_t            StateErr;
	float               ConcentrationVal;
} ble_sensor_data_t;			// 6 байт

// Пакет под-устройства AVIS (наследник str_ble_data_set_t Avis): шапка 6 байт
// (версия, id, версии железа/ПО, заряд) + 6 байт на канал.
// Каждый канал содержит номер канала (байт 0 записи) + данные.
// Отправитель передаёт только включённые каналы — трекер раскладывает
// по индексам Sensor[channel_num]. Первый байт = Header v1-стиля
// (тип 0 GAS_LEGACY): 0x03 = текущий формат; 0x02 = legacy 5 байт/канал
// (старые приборы AVIS - разбираются отдельной веткой Ble_ParsePacket).
typedef struct __attribute__((packed)) str_ble_data_set_t
{
	uint8_t             data_struct_ver;   // версия формата пакета
	uint16_t            dev_id;            // номер модели
	uint16_t            battery_charge_percent; // заряд %
	uint16_t            HardwareVersion;   // версия железа
	uint16_t            FirmwareVersion;   // версия прошивки
	uint32_t            State;             // состояние
	uint32_t            StateErr;          // ошибки
	ble_sensor_data_t	Sensor[COUNT_CHAN_BLE];
} str_ble_data_set_t;

#define BLE_DATA_STRUCT_VER			(3u)	// текущая версия пакета AVIS (Setting u16, п.65)
#define SIZE_STR_BLE_DATA_SET_HDR	(9u)	// шапка пакета AVIS (без каналов): ver+dev_id+charge+HW_ver+FW_ver
#define SIZE_BLE_SENSOR_REC_V3		(6u)	// канал ver 3 (Setting_channel u16)
#define SIZE_BLE_SENSOR_REC_V2		(5u)	// канал ver 2 legacy (Setting_channel u8)
#define NOCHAN						(0xAAu)	// канал не присутствует


// Пакет PPE (модуль -> MCU): список видимых меток СИЗ. Запись 6 байт.

// Реклама ОДНОЙ метки СИЗ (метка -> модуль, в manufacturer data).

// Пакет SUBDEV (расширенный, под-устройство -> MCU): то же, что пакет Avis,
// ПЛЮС заводской серийник (legacy его не несёт). Каналы - 6 байт (Setting
// u16, п.65); трекер принимает и legacy Avis ver 2/3, и SUBDEV.

// Пакет AGG (модуль -> MCU): всё одним пакетом (предпочтительный вариант
// автора). BlockMask: бит0 = GAS (str_ble_data_set_t ЦЕЛИКОМ, до 48 байт),
// бит1 = BEACONS (Count + 4×Count, БЕЗ байта Header), бит2 = PPE
// (Count + 6×Count, БЕЗ байта Header). Блоки по возрастанию битов.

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
#define BLE_MAX_INFO_LINES  (20u)
#define BLE_HEX_STR_SIZE    (2048u)

// Буфер одного ответа модуля (4096 байт - с запасом под дамп AT+SCAN?
// и хранилище приборов AT+GASDATA, протокол 2.42-noname).
typedef struct {
	uint8_t receive[4096];
	uint8_t check;
	uint16_t len;
} buffer_uart_ble_t;

// Результат построчного CRLF-разбора ответа модуля.
typedef struct {
	uint8_t  info_lines[BLE_MAX_INFO_LINES][200];
	uint8_t  info_count;
	/* uint8_t  hex_str[BLE_HEX_STR_SIZE]; */ /* [B5] удалён */
	/* uint16_t hex_len; */ /* [B5] удалён */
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

// Промежуточное хранилище принятых данных (писатель - только BLE-поток).

//--------------------------------------------------------------------------------------------------------------
// BLE типы данных и единая телеметрия (внутри библиотеки).
typedef struct
{
	uint16_t	ShortID;
	int8_t		Rssi;
	uint8_t		Battery;
	uint8_t		age;
} __attribute__ ((__packed__)) ble_beacon_t;

typedef struct __attribute__((packed))
{
	uint8_t		PpeType;
	uint16_t	Serial;
	uint8_t		Charge;
	int8_t		Rssi;
	uint8_t		Present;
} ble_ppe_item_t;

typedef struct __attribute__((packed))
{
	uint16_t	serial;
	uint8_t		charge;
	uint8_t		pulse;
	uint8_t		spo2_flags;
	uint8_t		online;
	uint32_t	ms;
	uint8_t		battery;
} ble_bracelet_t;

typedef struct
{
	ble_beacon_t	beacons[BLE_BEACONS_MAX];
	uint8_t		beacon_count;
	uint8_t		beacons_dirty;
	uint32_t	beacons_ms;
	uint32_t	beacon_seen_ms[BLE_BEACONS_MAX];
	ble_ppe_item_t	ppe[BLE_PPE_MAX];
	uint8_t		ppe_count;
	uint8_t		ppe_dirty;
	uint32_t	ppe_ms;
	uint32_t	ppe_seen_ms[BLE_PPE_MAX];
	uint8_t		gas_online;
	uint8_t		gas_dirty;
	uint32_t	gas_ms;
	uint16_t	gas_serial;
	ble_bracelet_t	bracelet;
	uint8_t		bracelet_dirty;
	uint32_t	bracelet_ms;
	uint8_t		own_mac[6];
	uint8_t		own_mac_valid;
	str_ble_data_set_t	Connected_device;
} ble_stage_t;

extern ble_stage_t		Ble_telemetry;

// Единая структура состояния BLE-модуля (бывшие разрозненные глобалы).
typedef struct {
	uint8_t mac_addr[6];                    // было MACAddrBle
	uint8_t mod_info[40];                   // было ModInfo
	uint8_t flag_dfu;                       // было BleFlagDFU
	ble_status_t status;                    // было ble_status
	uint8_t init_flag;                      // было Ble_init_flag
	uint8_t flag_err;                       // было Ble_flag_err
	uint8_t counter_err;                    // было Ble_counter_err
	char string[520];                       /*  было 512: переполнение при ADVMSDDATASET=500hex */
	uint8_t rx_raw[BLE_DATA_SET_MAX_SIZE];  // было ble_rx_raw
	buffer_uart_ble_t buffer_uart;          // было buffer_uart_ble
	ble_input_t input;                      // было ble_in
	ble_stage_t stg;                        // было ble_stg
	ble_parse_result_t parse_res;           // было ble_parse_res
	uint8_t mac_missing;                    // info: из ВВЕДЁННЫХ MAC кого не видно (TTL)
	uint8_t mac_not_cfg;                    // info: биты BLE_DEV_EXPECT_* с НЕВВЕДЁННЫМ MAC
	uint16_t expected_mask;                 // маска ожидаемых устройств (BLE_DEV_EXPECT_*)
} ble_state_t;

extern ble_state_t ble_state;

// Совместимость со старыми именами глобалов (внешние модули).
#define ble_status      (ble_state.status)
#define MACAddrBle      (ble_state.mac_addr)
#define ModInfo         (ble_state.mod_info)
#define BleFlagDFU      (ble_state.flag_dfu)

// --- API -------------------------------------------------------------------
extern uint8_t Ble_Init(uint32_t serial);
extern void Ble_DeInit(uint8_t init);
extern void Ble_MsdDataGet(void);		// условный опрос: SCAN?/PULSEDATA/GASDATA
extern void Ble_MsdDataScan(void);		// отдельный условный опрос SCAN?
extern void Ble_AdvMsdDataSet(const char *hex_str);	// данные MSD (пусто -> CLEAR)
extern void Ble_AdvStart(uint8_t data);
extern void Ble_AdvStop(uint8_t data);
extern void Ble_AdvPeriodms(uint16_t data);
extern void Ble_AdvPower(uint8_t data);
extern void Ble_SystemOff(void);
extern void BLE_InitName(uint32_t serial);	/*  */
extern void Ble_SystemDFU(void);			/*  */
extern void Ble_MsdDataSleep(void);			/*  */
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
// expected_mask  - какие устройства прибор ДОЛЖЕН видеть (MAC введён в таблицу:
//                  slot0=ГА, slot1=браслет, slot2..9=СИЗ; состав из конфига
//                  Sns_Cfg_struct.Config_ble.slot, Ble_Table_LoadFromConfig).
// mac_missing    - из ВВЕДЁННЫХ MAC кого не обнаружено (TTL BLE_TELEMETRY_TTL_MS,
//                  считается в ble_publish_presence) -> биты ST_COMMON_BIT_NO_*.
// mac_not_cfg    - статус «MAC не введён» (НЕ ошибка): ГА/браслет - свой слот
//                  пуст; СИЗ - введено НЕ все BLE_PPE_MAX (8) MAC (комплект
//                  строго из 8 меток; неполный ввод - статус для будущих
//                  алгоритмов, тревогу не поднимает).
// Alert_vector.c объединяет expected_mask по ИЛИ с Config_common.Devices_Expected.
// КОНТЕКСТ: любой поток (только чтение/запись одного uint16_t / uint8_t).
extern uint16_t Ble_ExpectedDevices(void);
extern uint8_t Ble_GetMacMissingMask(void);
extern uint8_t Ble_GetMacNotCfgMask(void);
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

#endif /* CONFIG_BLE */

#ifdef __cplusplus
}
#endif

#endif /* __BLE_VECTOR_H */
