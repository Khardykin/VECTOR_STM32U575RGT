/**
  ******************************************************************************
  * @file    shared_types.h
  * @brief   Общие типы автора: таймеры, статусы, конфиг прибора и каналы
  *
  *          Блоки: ID миллисекундных таймеров (TIMER_*) и секундных
  *          (TIMER_RTC_*) с длительностями (TIME_RTC_*); типы обратного отсчёта
  *          DOWN_TIMER/DOWN_TIMER_RTC и volatile-экземпляры countdown_time/
  *          countdown_time_rtc (пишут Timer_Tick_1ms/1s из TIM3 1 кГц и RTC
  *          wakeup 1 Гц - main_vector.c, читают потоки); DEVICE_TURNED
  *          (включён/выключен); COUNT_CHAN (10, решение автора); пороги
  *          батареи/LED по умолчанию (BAT_*_DEF, TIME_RTC_LED_STATE_*);
  *          SNS_CFG_Type_common/SNS_CFG - конфигурация прибора (хранится во
  *          внешней flash, extstore cfg_save/cfg_load, области
  *          SF_CONFIG_BASE/SF_CONFIG_DEFAULT); SNS_DevChan_Type/SNS_Dev_Type -
  *          данные измерительных каналов (резерв под перенос модулей).
  ******************************************************************************
  */
#ifndef __SHARED_TYPES_H
#define __SHARED_TYPES_H

//===========================================================================================================================
//Таймера в 1mS
enum{
	TIMER_MAIN_SCREEN,                              // Таймер возврата на главный экран
	TIMER_SHUTDOWN,                                 // Таймер выключения прибора
	TIMER_CHARGE_SOUND_VIBRO,						// Таймер включение звука и вибро при зарядке
	TIMER_PRESS_SOS,                                // Обратный отсчёт SOS
	TIMER_END,
};
//===========================================================================================================================
//Таймера в 1S
enum{
	TIMER_RTC_LOG = 0,	                        	// Таймер на старта записи лога
	TIMER_RTC_DATA_EXCHANGE_END,                      // Таймер на вход в сон, когда передача не активна, но включена
	TIMER_RTC_MAIN_RESET,                           // Таймер возврата на главный экран
	TIMER_RTC_WARM,	                                // Таймер
	TIMER_RTC_LOW_BAT,	                            // Таймер индикации низкого уровня батареи
	TIMER_RTC_TWA,	                                // Таймер twa
	TIMER_RTC_DISP_FLASHING_ERR,                    // Таймер переключения ошибок на экране
	TIMER_RTC_DISP_FLASHING_CHARGE,                 // Таймер мигания зарядки
	TIMER_RTC_TIME_WARM_SENSOR,	                    // Таймер прогрев сенсоров при сбросе питания на часах
	TIMER_RTC_BUMP_TEST_L,                          // Таймер BUMP TEST L
	TIMER_RTC_DEPAS_SET,                        	// Таймер start depas или старт измерений батареи
	TIMER_RTC_BLE,                         			// Таймер
	TIMER_RTC_BLE_DATA_SLEEP,                       // Таймер sleep ble
	TIMER_RTC_LORA_DATA_INIT,                       // Таймер init ble
	TIMER_RTC_LORA_DATA_SET,                        // Таймер начала отправки данных по ble
	TIMER_RTC_LORA_DATA_SLEEP,                      // Таймер sleep ble
	TIMER_RTC_LED_STATE_RUN_PERIOD,					// Период индикации зеленого светодиода в режиме работы
	TIMER_RTC_LED_STATE_RUN_PULSE,					// Пульс индикации зеленого светодиода в режиме работы
	TIMER_RTC_LIGHT_RESET,                          // Таймер на выключение подсветки
	TIMER_RTC_SOFT_RESET_PROGRAM, 					// Сброс программы
	TIMER_RTC_TURN_ON_BAT, 							// Таймер на выключение при низком заряде батареи
	TIMER_RTC_OFF_BAT_CRITICAL_LOW, 				// Таймер на включение индикации разряженной батареи при попытке включения(22)
	TIMER_RTC_BLE_DATA_INIT,                        // таймер инициализации BLE
	TIMER_RTC_BLE_DATA_SET,                         // таймер передачи данных BLE
	TIMER_RTC_GPS_DATA_INIT,                        // таймер инициализации GPS
	TIMER_RTC_LORA_DATA_SET_ALARM,                  // таймер аварийного пакета LoRa
	TIMER_RTC_COUNT_PRESS_SOS,                      // Таймер сброса помощи(23)
	TIMER_RTC_END,
};

//===========================================================================================================================
// Язык прибора
typedef enum {
	RUS = 0,
	EN,
}APPLICATIONLANGUAGE;
  
//===========================================================================================================================
//Для статусного байта ошибок, биты ошибок
enum ST_GA_ERR
{
  ST_BIT_LIMIT1 = 0,		                        // бит 0  - Порог 1 +
  ST_BIT_LIMIT2, 		                            // бит 1  - Порог 2 +
  ST_BIT_LIMIT3, 		                            // бит 2  - Порог 3 +
  ST_BIT_LIMIT_STEL, 		                        // бит 3  - Порог STEL +
  ST_BIT_LIMIT_TWA, 		                        // бит 4  - Порог TWA +
  ST_BIT_EXCEEDED_THE_RANGE,                        // бит 5  - Превышение диапазона +
  ST_BIT_SENSOR_FAILED,                             // бит 6  - Сенсор вышел из строя или не подключен
  ST_BIT_AUTO_ZERO_ERR,								// бит 7  - Ошибка при калибровке нуля(выставляется на третий раз как в ТЗ) +
  ST_BIT_AUTO_SPAN_ERR,                             // бит 8  - Ошибка при калибровке диапазона(выставляется на третий раз как в ТЗ) +
  ST_BIT_CALIB_INTERVAL,                            // бит 9  - Время калибровки(err) +
  ST_BIT_ERR_ADC,                           	 	// бит 10 - Ошибка микросхемы ADC
  ST_BIT_ERR_MCP4652,                           	// бит 11 - Ошибка микросхемы mcp4652
  ST_BIT_ERR_MCP47,                           	 	// бит 12 - Ошибка микросхемы mcp47c
};

//--------------------------------------------------------------------------------------------------------------
//Для общего статусного байта ошибок, биты статуса ошибок
enum ST_COMMON_ERR
{
  ST_COMMON_BIT_CRITICAL_LOW_BATTERY,               // Критично низкий заряд аккумулятора(err) +
  ST_COMMON_BIT_ERR_STS4,                           // Ошибка микросхемы температуры
  ST_COMMON_BIT_ERR_NBIOT,                          // Ошибка NB Iot
  ST_COMMON_BIT_ERR_BLE,                            // Ошибка BLE
  ST_COMMON_BIT_ERR_GPS,                            // Ошибка GPS
  ST_COMMON_BIT_ERR_GSM,                            // Ошибка GSM
  ST_COMMON_BIT_ERR_LORA,                           // Ошибка LORA
  ST_COMMON_BIT_ERR_LCD, 							// Ошибка LCD
  ST_COMMON_BIT_CRITICAL_BATTERY,					// Критическое состояние батареи +
  ST_COMMON_BIT_SOS,                              // SOS (зеркало ST_LORA_BIT_SOS из ControlLora)
  ST_COMMON_BIT_EVACUATION,                      // Эвакуация (зеркало ST_LORA_BIT_EVACUATION)
  ST_COMMON_BIT_NO_GAS,                          // Нет связи с газоанализатором
  ST_COMMON_BIT_NO_PPE,                          // Нет связи с СИЗ
  ST_COMMON_BIT_NO_BRACELET,                     // Нет связи с браслетом
  ST_COMMON_BIT_GA_SENSOR_FAIL,                  // Отказ сенсора ГА (бит 6 ST_GA_ERR любого канала)
  ST_COMMON_BIT_SOS_GROUP,                       // SOS группы (от сервера, бит SOS_GROUP ControlLora)
  ST_COMMON_BIT_IMMOBILITY,                      // Неподвижность/отсутствие активности (LIS3DH)
  ST_COMMON_BIT_GAS_ALARM,                       // Тревога по газу (пороги Avis / сервер)
};
//--------------------------------------------------------------------------------------------------------------
enum ST_COMMON
{
  ST_COMMON_BIT_BLOCK_SOUND = 0,                    // бит 0  - Блокировка звука +
  ST_COMMON_BIT_TURN_STATE_RUN_LED,                 // бит 1  - Включение green run led
  ST_COMMON_BIT_DATA_EXCHANGE,                      // бит 2  - Режим обмена данными +
  ST_COMMON_BIT_BAT_CHARGE,                         // бит 3  - Режим зарядки устройства +
  ST_COMMON_BIT_TURN_ON_NBIOT,                 		// бит 4 - Включение NB Iot
  ST_COMMON_BIT_TURN_ON_BLE, 						// бит 5 - Включение BLE
  ST_COMMON_BIT_TURN_ON_GPS,                        // бит 6 - Включение GPS
  ST_COMMON_BIT_TURN_ON_GSM,                        // бит 7 - Включение GSM
  ST_COMMON_BIT_TURN_ON_LORA,                       // бит 8 - Включение LORA
  ST_COMMON_BIT_TURN_OFF = 31,                      // бит 31 - Прибор выключен(Не ведутся логи в режиме выключения)+
};

//===========================================================================================================================
//--------------------------------------------------------------------------------------------------------------
//Колличество таймеров------------------------------------------------------------------------------------------
#define COUNT_TIMERS			(TIMER_END)
#define COUNT_TIMERS_RTC        (TIMER_RTC_END)
//Колличество каналов прибора. LoRa-драйвер строит по нему COUNT_CHAN_LORA и массив sensors[] (Lora_S7678S.h)
#define COUNT_CHAN				(10)
//--------------------------------------------------------------------------------------------------------------
typedef struct
{
  uint16_t	        Timers[COUNT_TIMERS];
  uint16_t	        TimerIsEnd;		          		// Тест на конец таймера (побитно)
} DOWN_TIMER;

//--------------------------------------------------------------------------------------------------------------
typedef struct
{
  uint16_t	        Timers[COUNT_TIMERS_RTC];
  uint32_t	        TimerIsEnd;		              // Тест на конец таймера (побитно)
} DOWN_TIMER_RTC;
//--------------------------------------------------------------------------------------------------------------
typedef struct
{
	uint32_t 	count_1ms;
	uint32_t 	count_10ms;
	uint32_t 	count_100ms;
	uint32_t 	count_1s;
	uint8_t	 	flag_1ms;
	uint8_t		flag_10ms;
	uint8_t		flag_100ms;
	uint8_t 	flag_1s;
	uint8_t    	flag_start_work;			// флаг старта работы
	uint8_t 	flag_start_work_bat_sys;
}Timer_variables;

extern volatile Timer_variables 	timer;
extern volatile DOWN_TIMER 			countdown_time;		 /* миллисекундные (TIM3 1 кГц)     */
extern volatile DOWN_TIMER_RTC 		countdown_time_rtc;	 /* секундные (RTC wakeup 1 с)      */
/* Текущий экран для слоя индикации: макросы IS_STATE_SCREEN()/
   TO_GO_STATE_SCREEN() (shared_macros.h). Зеркало menu_status.screen: пишет
   меню (Menu_Init/Menu_GoTo), читает LCD_Fill_Template (выбор экрана по
   таблице scr_map). Экземпляр - main_vector.c (рядом с countdown_time, чтобы
   ссылка линковалась и при CONFIG_DISPLAY=0).                                */
extern volatile uint8_t state_screen;
//--------------------------------------------------------------------------------------------------------------
/* Длительности секундных таймеров, с: START_TIMER_RTC(TIMER_RTC_x, TIME_RTC_x).
   Значения стартовые - подберите под свои модули.                                  */
#define TIME_RTC_BLE_DATA_INIT		(2u)
#define TIME_RTC_BLE_DATA_SET			(60u)
#define TIME_RTC_BLE_DATA_SLEEP		(30u)
#define TIME_RTC_LORA_DATA_INIT		(3u)
#define TIME_RTC_LORA_DATA_SET		(120u)
#define TIME_RTC_LORA_DATA_SLEEP	(60u)
/* Держать питание/приём после принятого downlink (mac rx), с: окно RX2 +
   запас; Lora_Receive() взводит TIMER_RTC_LORA_DATA_SLEEP этим значением. */
#define TIME_RTC_LORA_DATA_SLEEP_AFTER_DL	(10u)
#define TIME_RTC_LED_STATE_RUN_PULSE	(1u)	// пульс зеленого светодиода, с
#define TIME_RTC_LED_STATE_RUN_PERIOD	(5u)	// период зеленого светодиода, с
#define TIME_RTC_DISP_FLASHING_CHARGE	(1u)	// период мигания зарядки/ошибок на экране, с (Avis: TIME_RTC_DISP_FLASHING_ERR)
/* Заставка/прогрев (SCREEN_START): сколько прибор стоит на стартовом экране до
   перехода в рабочий режим (sys_state.power = DEVICE_TURNED_ON + SCREEN_MEASURE).
   Таймер - TIMER_RTC_WARM, взводит Button_Run_Start() при включении прибора
   (Menu_vector.c), проверяет Menu_Run(). В Avis этой паре соответствовал
   TIME_RTC_WARM из Screen_status_flip/Warm_Screen_statuses.               */
#define TIME_RTC_START				(6u)
#define TIME_RTC_DATA_EXCHANGE_END	(30u)	/* 30 сек без байтов -> окончание обмена */
#define TIME_RTC_SOFT_RESET_PROGRAM	(2u)	/* 2 сек на завершение операций перед сбросом */
/* Чередование страницы измерений со строкой ошибки (режим MEAS_ERR), с: пока
   error_queue_count != 0, LCD_MeasureScreen() раз в TIME_RTC_DISP_FLASHING_ERR
   секунд показывает вместо текущей страницы ошибку (и обратно). Таймер -
   TIMER_RTC_DISP_FLASHING_ERR («Таймер переключения ошибок на экране»).   */
#define TIME_RTC_DISP_FLASHING_ERR	(3u)
/* Батарея (Avis): окно до АВТОВЫКЛЮЧЕНИЯ при критическом заряде
   (TIMER_RTC_TURN_ON_BAT) и время показа заряда в ВЫКЛЮЧЕННОМ состоянии до
   отпускания кнопки (TIMER_RTC_OFF_BAT_CRITICAL_LOW). */
#define TIME_RTC_TURN_ON_BAT			(60u)	/* 1 мин до автовыключения     */
#define TIME_RTC_OFF_BAT_CRITICAL_LOW	(6u)	/* 6 с: показ заряда в OFF     */
//--------------------------------------------------------------------------------------------------------------
/* Пороги сигнализации батареи, мВ (Li-ion) - заводские значения DefaultConfig(). */
#define BAT_MAX_DEF				(4200u)
#define BAT_MIN_DEF				(3300u)
#define BAT_MIN                 (Sns_Cfg_struct.Config_common.battery_charge_volt_min)//
#define BAT_MAX                 (Sns_Cfg_struct.Config_common.battery_charge_volt_max)//

#define BAT_LIM_1_DEF			(3500u)
#define BAT_LIM_2_DEF			(3400u)
#define BAT_LIM_1               (Sns_Cfg_struct.Config_common.battery_charge_volt_lim_1)//
#define BAT_LIM_2               (Sns_Cfg_struct.Config_common.battery_charge_volt_lim_2)//
#define DEL_BAT_PERCENT         (100.0/(BAT_MAX - BAT_MIN))
#define BAT_LIM_PERCENT(x)		((uint16_t)(x - BAT_MIN)*DEL_BAT_PERCENT)
//--------------------------------------------------------------------------------------------------------------
/* Данные измерительных каналов (добавлено автором) - РЕЗЕРВ под перенос
   модели каналов с другого прибора (Avis/газоанализатор): экземпляр пока не
   создан. SNS_DevChan_Type - ОДИН канал (номер, настройки, формула газа,
   ошибки/пороги, концентрация), SNS_Dev_Type - свод устройства:
   Sensor[COUNT_CHAN] + общие статусы/батарея/версии. Понадобятся модулям
   измерения и слою индикации TFT_indicator.c (PLAN.md п.29, этапы 3-4);
   до тех пор в SNS_CFG и во flash не участвуют.                            */
// Биты Setting канала (авторские, из Avis DeviceSetting). Setting_channel по
// BLE - 2 БАЙТА (решение автора, п.65): биты 8..12 в u8 не помещались,
// SNS_DevChan_Type.Setting расширен до uint16.
enum DEVICE_SETTING_CHAN
{
	BIT_SET_EC_SENSOR     = 8,
	BIT_SET_OXYGEN_SENSOR = 9,
	BIT_SET_FID_SENSOR    = 10,
	BIT_SET_UART_SENSOR   = 11,
	BIT_SET_TK_SENSOR     = 12,
};

//--------------------------------------------------------------------------------------------------------------
// Единицы измерения и дискретизация канала (авторские маски из Avis): в
// Setting ДВЕ пары полей - «основная» (BASIC: единицы биты 2-3, дискретность
// биты 6-7) и «дисплейная» (DISP: единицы биты 0-1, дискретность биты 4-5).
#define MEASURE_CONC_PPM        (0)                     // Измерения в ppm
#define MEASURE_CONC_MG_M3      (1)                     // Измерения в мг/м3
#define MEASURE_CONC_NKPR       (2)                     // Измерения в НКПР
#define MEASURE_CONC_OB_D       (3)                     // Измерения в об/д
//--------------------------------------------------------------------------------------------------------------
#define MEASURE_MASK            (0x0003)                // Маска измерений (DISP)
#define MEASURE_DISK            (0x0030)                // Маска дискретизации (DISP)
#define OFFSET_DISK             (4)                     // Смещение маски дискретизации
#define MEASURE_OFFSET_BASIC    (2)                     // Смещение маски основной единицы измерения
#define MEASURE_MASK_BASIC      (0x000C)                // Маска измерений (BASIC)
#define MEASURE_DISK_BASIC      (0x00C0)                // Маска дискретизации (BASIC)

// Селектор пары полей для calculating_the_discreteness (в Avis - num1).
enum {
	MEASURE_SEL_BASIC = 0,      // основная единица/дискретность (RF/журнал/пороги)
	MEASURE_SEL_DISP  = 1,      // дисплейная (индикация)
};

typedef struct//
{
	uint8_t           	channel;
	uint16_t	        Setting;													// DEVICE_SETTING_CHAN + MEASURE_* (2 байта по BLE, решение автора)
	uint16_t			num_formula_gas;										// Номер формулы газа
	uint32_t            StateErr;                                               // Ошибки, пороги
	float               ConcentrationVal;                                       // Концентрация
}SNS_DevChan_Type;

typedef struct//
{
	SNS_DevChan_Type	Sensor[COUNT_CHAN];
	uint16_t 			dev_id;
	uint32_t            State;                                                  // Состояние системы(Общий)
	uint32_t            StateErr;                                               // Ошибки
	uint16_t            battery_charge_percent;
	uint16_t            HardwareVersion;                                        // Аппаратная версия
	uint16_t            FirmwareVersion;
}SNS_Dev_Type;

//--------------------------------------------------------------------------------------------------------------
/* Типы оборудования */
typedef enum
{
  CONNECT_NO = 0,
  CONNECT_DEV_BEACON,       /* маяки                                         */
  CONNECT_DEV_PPE,          /* СИЗ                                           */
  CONNECT_DEV_BRACELET,     /* браслет (пульсометр)                          */
  CONNECT_DEV_GAS,        	/* газоанализатор                                */
  CONNECT_DEV_COUNT
} connect_dev_type_t;

#define CONNECT_DEV_MAC_EDIT(dev) \
  (((dev) == CONNECT_DEV_PPE) || ((dev) == CONNECT_DEV_BRACELET))

//--------------------------------------------------------------------------------------------------------------
// Функция перевода вывода дискретности по настройкам.
// Возврат: 1/10/100/1000; 0 = степень вне диапазона (невалидные биты дискретности).
// ОПРЕДЕЛЕНИЕ - shared_types.c
extern uint16_t calculating_the_discreteness(uint16_t device_setting, uint16_t sel);

//--------------------------------------------------------------------------------------------------------------
/* ТЕЛЕМЕТРИЯ BLE-ОКРУЖЕНИЯ - хранилище данных, которые BLE-модуль читает
   из эфира и которые затем уходят в КОНТЕЙНЕРНЫЕ блоки LoRa v4
   (Mirax-Lora-protocol-v4.md пп. 4.6-4.7) и в TYPE_STATIC (п. 6):
   - beacons[]  -> блок BLEBeacons (бит 8 ContainerMask): видимые маяки нашей
     инфраструктуры (ShortID из рекламы + RSSI + состояние заряда); раскладка
     ble_beacon_t БАЙТ-В-БАЙТ как ble_beacon_t LoRa v4 (4 байта);
   - ppe[]      -> блок PPE (бит 7): единицы СИЗ (тип/серийник для TYPE_STATIC,
     присутствие и заряд для динамики);
   - gas_*      -> секция под-устройства AVIS (SUB_TYPE_GAS): признак "данные
     свежие" и серийник (0 = legacy-пакет Avis без серийника).
   Заполняет Ble_vector.c (CONFIG_BLE), читает Lora_S7678S.c (CONFIG_LORA) -
   поэтому типы/экземпляр живут ЗДЕСЬ, вне обоих CONFIG. Экземпляр -
   main_vector.c. Свежесть: потребитель сравнивает *_ms (GetTick, мс) с
   BLE_TELEMETRY_TTL_MS. Протокол BLE - docs/Mirax-Ble-protocol-v1.md.       */
#define BLE_BEACONS_MAX		(16u)
#define SNS_BLE_NID_MAX		(2u)	// число namespace-фильтров маяков (AT+NID)	// маяков в хранителе (ограничение блока LoRa)
#define BLE_PPE_MAX			(8u)	// единиц СИЗ (LoRa v4: PresenceMask 8 бит)
#define BLE_TELEMETRY_TTL_MS	(300000u)	// 5 мин: данные старше - не свежие

typedef struct
{
	uint16_t	ShortID;	// короткий ID маяка из рекламы (minor/instance)
	int8_t		Rssi;		// уровень сигнала, дБм
	uint8_t		Battery;	// заряд маяка: 0 разряжен, 1 предупреждение, 2 норма
	uint8_t		age;	// возраст маяка из SCAN age=
} __attribute__ ((__packed__)) ble_beacon_t;	// 4 байта = ble_beacon_t LoRa v4

typedef struct
{
	uint8_t		PpeType;	// тип СИЗ (LoRa v4 приложение: 0 каска, 1 привязь...)
	uint16_t	Serial;		// заводской идентификатор единицы (для TYPE_STATIC)
	uint8_t		Charge;		// заряд: 0 разряжен, 1 предупреждение, 2 норма
	int8_t		Rssi;		// уровень сигнала, дБм
	uint8_t		Present;	// 1 = метка видна сейчас (присутствует/надета)
} __attribute__ ((__packed__)) ble_ppe_item_t;

typedef struct
{
	ble_beacon_t	beacons[BLE_BEACONS_MAX];	// видимые маяки (пакет BLE_PKT_BEACONS)
	uint8_t			beacon_count;
	uint32_t		beacon_ms;					// GetTick() последнего обновления
	ble_ppe_item_t	ppe[BLE_PPE_MAX];			// единицы СИЗ (пакет BLE_PKT_PPE)
	uint8_t			ppe_count;
	uint32_t		ppe_ms;
	uint8_t			gas_online;					// 1 = AVIS подключён/данные свежие
	uint32_t		gas_ms;						// GetTick() последнего пакета AVIS
	uint16_t		gas_serial;					// серийник AVIS (0 = legacy, TODO)
	/* --- браслет (пульсометр) -------------------------------------------------
	   В BLE-протоколе v1 это DevType 3 (п.5: таблица MAC задаётся конфигуратором,
	   приём - MSDGETALL/ADV), а Ble_vector.c пока разбирает GAS/SUBDEV/BEACONS/
	   PPE/AGG, то есть транспорт браслета ещё не реализован. Поля заведены, чтобы
	   статус «Нет браслета» (Alert_vector) заработал сразу, как только появится
	   парсер: достаточно обновлять bracelet_online/bracelet_ms при приёме пакета. */
	uint8_t			bracelet_online;			// 1 = браслет на связи (данные свежие)
	uint32_t		bracelet_ms;					// GetTick() последнего пакета браслета
	uint16_t		bracelet_serial;			// серийный номер браслета
	uint8_t			bracelet_battery;			// заряд, % (0xFF = нет данных)
	/* --- СВОЙ BLE-модуль (состояние прибора, а не окружения) ------------------
	   MAC читается у модуля командой AT+BLEADDR? (Ble_vector.c, CMD_BLEADDR)
	   и дублируется сюда, чтобы карта регистров (Command_vector.c, in_map) не
	   зависела от CONFIG_BLE. own_mac_valid = 0, пока ответ не получен
	   (own_mac при этом = нули).                                              */
	uint8_t			own_mac[6];					// MAC своего BLE-модуля
	uint8_t			own_mac_valid;				// 1 = MAC считан с модуля
	/* --- Подключённое под-устройство (AVIS) ---------------------------------- */
	SNS_Dev_Type	Connected_device;
} BLE_TELEMETRY;
extern BLE_TELEMETRY		Ble_telemetry;

typedef struct//
{
	/* --- журнал (использует Config_save_read.c) */
	uint32_t            CurrentAddrFile;                                        // журнал: логический счётчик записей
	uint32_t            BegginAddrFile;                                         // журнал: начало доступного диапазона
	uint8_t             ArchiveRecording;                                       // 1 = запись архива разрешена
	uint16_t            Archiveinterval;                                        // (мин<<8)|с - период архива, стандартный паттерн
}SNS_Archive_Type;

typedef struct//
{
	  volatile  uint32_t    working_hours;      // ЧАСЫ (время), секунды: +1 каждый секундный такт
	  uint32_t              working_hours_offset;// сдвиг часового пояса СМЕЩЕНИЕ, а не часы
}SNS_Working_Type;

/*--------------------------------------------------------------------------------------------------------------
   LoRa: ключи OTAA и параметры модуля, сохраняемые в конфиге.
   appkey_com/deveui_com - то, что читает/пишет COM (Command_vector.c,
   регистры 0x002E/0x0036); рабочую копию внутри модуля держит
   lora_internal_state_t (Lora_S7678S.c). Размеры фиксированы протоколом
   (AppKey 16 Б, DevEUI 8 Б), AppEUI в конфиг не входит - он константа модуля.
   PeriodTimeLora: младший байт - обычный период, старший - аварийный (x10 с). */
#define SNS_LORA_APPKEY_SIZE	(16u)
#define SNS_LORA_DEVEUI_SIZE	(8u)

typedef struct//
{
	uint8_t					appkey_com[SNS_LORA_APPKEY_SIZE];	// AppKey OTAA (копия для COM)
	uint8_t					deveui_com[SNS_LORA_DEVEUI_SIZE];	// DevEUI (копия для COM)
	uint16_t				PeriodTimeLora;						// периоды передачи (норм./авар.)
	uint16_t				Lora_Config_Flags;					// класс/регион/DR/gpsfix
	uint32_t				Lora_freq_rx2;						// частота RX2, Гц
	uint16_t				Lora_dr_rx2;						// DR RX2
}SNS_Lora_Type;

/*--------------------------------------------------------------------------------------------------------------
   BLE-конфигурация: Sns_Cfg_struct.Config_ble - ОДНА структура (вариант C).
   Глобальные параметры модуля (период опроса, мощность) хранятся один раз,
   таблица фильтра - массивом записей "MAC + тип". В com_map структура НЕ
   расписывается поэлементно: COM-адреса 0x0100.. - линейное байтовое окно на
   sizeof(Config_ble) (Command_vector.c, ble_reg_access), поэтому структура
   может расти без правки карты.

   SNS_BLE_COUNT - ёмкость таблицы комплекта: BLE_BEACONS_MAX маяков +
   BLE_PPE_MAX единиц СИЗ + AVIS + браслет. Это состав комплекта, а НЕ лимиты
   блоков LoRa; факт занятости слотов - SNS_Ble_Type.slot_count.

   ТИП СЛОТА: хранится в нумерации connect_dev_type_t (CONNECT_DEV_*), как
   порядок строк экрана "Контроль оборудования". В протоколе BLE (MACSET/
   MSDGET, Mirax-Ble-protocol-v1 п.5) DevType ДРУГОЙ: 1 маяк, 2 СИЗ,
   3 браслет, 4 AVIS. Конвертация - при сборке MACSET/разборе MSDGET.
   Пустой слот = MAC из нулей (тип при этом не значим).                       */
#define SNS_BLE_COUNT (BLE_PPE_MAX + 2u)	/*  */

/* Одна запись таблицы фильтра: MAC + тип, 7 байт (кратно 1).
   type - uint8_t, а НЕ enum: enum в этом проекте занимает 4 байта RAM и
   раздул бы запись/конфиг; значения - connect_dev_type_t. */
/* Маяк: namespace 10 байт (Eddystone UID). Отдельно от MAC-таблицы, AT+NID. */
typedef struct
{
	uint8_t				namespace[10];
	uint8_t				valid;
}SNS_Ble_Beacon_Type;

typedef struct
{
	uint8_t				mac_addr[6];	// MAC BLE-устройства
	uint8_t				type;			// connect_dev_type_t (CONNECT_DEV_*)
}SNS_Ble_Slot_Type;

/* Конфигурация BLE-модуля: глобальные параметры + таблица слотов.
   Сохраняется в SNS_CFG (внешняя flash, область CONFIG). */
typedef struct
{
	uint16_t			poll_period_s;	// период опроса кэша MSDGETALL, с
	uint8_t				adv_power;		// мощность рекламы своего модуля (ADVPOWER)
	SNS_Ble_Slot_Type	slot[SNS_BLE_COUNT];
	uint8_t				beacon_count;
	SNS_Ble_Beacon_Type	beacon[SNS_BLE_NID_MAX];
}SNS_Ble_Type;

typedef struct//
{
	uint16_t			Build_type;
  uint32_t              State;                                                  // Состояние системы(Общий)
  uint32_t              StateErr;                                               // Ошибки

  uint16_t              TimeLedStatePulse;
  uint16_t              TimeLedStatePeriod;

  uint16_t				battery_charge_volt_max;
  uint16_t				battery_charge_volt_min;
  uint16_t				battery_charge_volt_lim_1;
  uint16_t				battery_charge_volt_lim_2;
  
  uint16_t	        	SerialLo;                                               // Заводской номер
  uint16_t	        	SerialHi;                                               // Заводской номер
  
  uint16_t              HardwareVersion;                                        // Аппаратная версия
  uint32_t              ProductionDate;                                         // Дата производства

  uint32_t				Gps_type_nav;

  uint16_t				current_build_type;

  /* --- НЕПОДВИЖНОСТЬ (обездвиженность) и ОЖИДАЕМЫЕ УСТРОЙСТВА КОМПЛЕКТА --- */
  uint16_t              Immobility_Enable;      // 1 = функция «Обездвиженность» включена (Alert_vector)
  uint16_t              Immobility_Window_s;    // сек без движения -> статус «неподвижность» + индикация
  uint16_t              Immobility_PreAlarm_s;  // сек на реакцию сотрудника; истекло -> инцидент на сервер
  uint16_t              Immobility_Ths_mg;      // порог движения, мг (0 = ALERT_MOTION_THS_MG_DEF)
  uint16_t              Devices_Expected;       // маска ALERT_DEV_EXPECT_*: СИЗ/ГА/браслет в настройках трекера
  uint16_t              Alert_Flags;            // биты ALERT_CFG_*: мастер-режим, звук при неподвижности
  uint16_t              Reserve[4];
}SNS_CFG_Type_common; //Общая струкрутра для сенсоров

/*--------------------------------------------------------------------------------------------------------------
   Калибровка BME280 (SNS_CFG: поправки сохраняются в конфиге).
   temperature/pressure - эталонные значения, введённые при калибровке:
     температура - °C (как comp_data.temperature драйвера Bosch);
     давление    - гПа (как sensors_status.Pressure = comp_data.pressure/1000).
   *_calib_offset - вычисленные поправки, прибавляются к измерению.
   flag_temp/flag_pressure - 1 = запрос калибровки .
   КОНТЕКСТ: пишет Measure Task (bme280_measure), читает COM (Command_vector). */
typedef struct//
{
 float		temperature;				// эталон температуры, °C
 float		temperature_calib_offset;	// поправка температуры, °C
 float		pressure;					// эталон давления, гПа
 float		pressure_calib_offset;		// поправка давления, гПа
 uint16_t 	flag_temp;					// 1 = запрос калибровки температуры
 uint16_t 	flag_pressure;				// 1 = запрос калибровки давления
}TEMPSENSOR_CALIB;

typedef struct
{
	SNS_CFG_Type_common   	Config_common;
	SNS_Lora_Type			Config_lora;
	SNS_Ble_Type			Config_ble;
	TEMPSENSOR_CALIB		Config_tempcal;
	SNS_Archive_Type 		Config_archive;
	SNS_Working_Type		Working_data;
	APPLICATIONLANGUAGE   	application_language;
	uint16_t	        	CRC_CONFIG;
}SNS_CFG; //Общая струкрутра для сенсоров
extern SNS_CFG Sns_Cfg_struct;
extern SNS_CFG Cfg_structdef_read;
//===========================================================================================================================
/* ==========================================================================
 * Единое состояние системы (заменяет sys_state.power/sys_state.soft_reset/sys_state.process)
 * ========================================================================== */
// Состояние прибора (машина состояний).
// СТАРТОВОЕ значение - DEVICE_TURNED_OFF_PRE_INIT: ни один поток НЕ входит в
// рабочий цикл, пока Vector_Run_Pre_Init() не завершится и не выставит
// DEVICE_TURNED_ON (в Avis эту роль играл sys_state.power_to_freertos).
// Конкретно это закрывает стартовую гонку сверки календаря RTC (PLAN п.59):
// receiver (Vector_Options_System) не может записать в календарь working_hours
// ДО того, как Pre_Init перекрыл его значением RTC_ReadTime().
typedef enum {
	DEVICE_TURNED_ON = 0,	             			// Включен
	DEVICE_TURNED_OFF,		                        // Выключен
	DEVICE_TURNED_OFF_PRE_INIT,                     // Выключен: предварительная инициализация (старт; потоки ждут)
	DEVICE_TURNED_ON_1,		                        // Включен, без индикации(звук, вибро..)Используется для прогрева и авт выкл.
//    DEVICE_TURNED_SAVE_BATTERY_POWER,             // Включен, Используется для режима сохранения энергии
//  DEVICE_TURNED_END,
}DEVICE_TURNED;

/* Процесс работы с внешней памятью
   По нему экран показывает что сейчас идёт: прошивка или архив. */
typedef enum
{
  SYS_PROC_IDLE = 0,      /* ничего не происходит */
  SYS_PROC_FW,            /* прошивка: загрузка / стирание / применение */
  SYS_PROC_ARCHIVE        /* архив: логи, конфиги, звуки */
} sys_process_t;

typedef struct
{
  volatile DEVICE_TURNED power;         /* было sys_state.power */
  volatile sys_process_t process;       /* было sys_state.process */
  volatile uint8_t       soft_reset;    /* было sys_state.soft_reset */
  volatile uint8_t       data_exchange; /* 1 = идёт обмен */
  volatile uint8_t       block_sound;   /* 1 = звук заблокирован */
  volatile uint8_t       fw_pending;    /* 1 = прошивка ждёт применения */
} sys_state_t;

extern sys_state_t sys_state;

//===========================================================================================================================
/* ==========================================================================
 * Датчики на I2C1: BME280 (0x76), LIS3DH (0x19), MAX17048 (0x36).
 * Перенесено из main_vector.h: тип нужен карте COM-регистров
 * (Command_vector.c) и слою индикации, поэтому живёт вместе с общими типами.
 * Владелец шины - поток Measure Task: чтение только из sensors_read(),
 * мьютекс не нужен. Микросхемы выключаются CONFIG_BME / CONFIG_LIS3DH /
 * CONFIG_MAX17048. Всё состояние - ОДНА структура sensors_status:
 * счётчики диагностики шины + runtime-данные, которые НЕ хранятся в
 * конфигурации (оси акселерометра, падение, ориентация/поворот экрана).
 * Экземпляр - main_vector.c.
 * ========================================================================== */

/* Биты sensors_status.Sensors_ok: какие микросхемы ответили при init. */
#define SENSORS_OK_BME        (1u)
#define SENSORS_OK_LIS3DH     (2u)
#define SENSORS_OK_MAX17048   (4u)

typedef struct
{
  volatile uint32_t cnt_init_ok;        /* сколько модулей поднялось         */
  volatile uint32_t cnt_bme_reads;      /* успешных чтений BME280            */
  volatile uint32_t cnt_accel_reads;    /* обновлений кэша акселерометра     */
  volatile uint32_t cnt_battery_reads;  /* чтений MAX17048                   */
  volatile uint32_t cnt_rotation_events;/* событий смены ориентации          */
  volatile uint32_t cnt_read_ms;        /* длительность последнего чтения, мс*/
  volatile uint32_t last_read_ms;       /* метка последнего sensors_read()   */

  /* LIS3DH: последние оси, g (+-4g, HR 12 бит). Runtime-данные: во flash не
     сохраняются, читаются LVGL/COM-модулем напрямую, без I2C.              */
  volatile float    Accel_x;
  volatile float    Accel_y;
  volatile float    Accel_z;

  /* Ориентация и поворот экрана - источник истины ЗДЕСЬ (из SNS_CFG
     перенесены сюда); Screen_rotation читает TFT_Rotation() в Measure Task. */
  volatile uint8_t  Orientation;        /* lis3dh_orientation_t              */
  volatile uint8_t  Screen_rotation;    /* 0 или 2 -> TFT_Rotation()         */

  /* Падение (free-fall, генератор INT2 LIS3DH, латч): fall_detected ставит
     sensors_read(), снимает sensors_fall_event(); счётчик - с включения.   */
  volatile uint8_t  fall_detected;
  volatile uint32_t cnt_fall_events;

  /* --- ИЗМЕРЕННЫЕ ДАННЫЕ  */
  volatile uint16_t battery_charge_percent; /* MAX17048: заряд, %            */
  volatile uint16_t battery_charge_volt;    /* MAX17048: напряжение, мВ      */
  volatile uint8_t  Sensors_ok;             /* биты SENSORS_OK_*             */
  volatile uint8_t  Sensors_reserve;
  volatile float    Temperature;            /* BME280: °C×100 (индикация /100) */
  volatile float    Humidity;               /* BME280: %×1024                */
  volatile float    Pressure;               /* BME280: гПа×10                */
} sensors_status_t;

extern volatile sensors_status_t sensors_status;

#endif /* __SHARED_TYPES_H */
