/**
  ******************************************************************************
  * @file    main_vector.c
  * @brief   Потоки прибора (аналог Avis_main.c): приём/парсинг UART и периодика
  *
  *          КАРТА ФАЙЛА
  *            vector_tasks_init()        создать потоки (из tx_application_define):
  *                                       receiver/measure - всегда; потоки модулей
  *                                       ble/lora/lte - только при CONFIG_BLE /
  *                                       CONFIG_LORA / CONFIG_G4 (NB-IoT добавится
  *                                       аналогично)
  *            receiver_task_function()   ПОТОК "Receiver Task": приём и парсинг
  *                                       ПО КАЖДОМУ UART (COM, LoRa - Lora_Receive,
  *                                       BLE - Ble_Receive (заглушка), LTE -
  *                                       Lte_Receive, GPS, сенсоры)
  *            measure_task_function()    ПОТОК "Measure Task": периодика
  *                                       такту timer.flag_1s (1 с от TIM3)
  *                                       + Vector_Options_System() (сервис)
  *            ble_task_function()        ПОТОК "BLE Task" (CONFIG_BLE): Ble_Run
  *            lora_task_function()       ПОТОК "LoRa Task" (CONFIG_LORA): Lora_Run
  *            lte_task_function()        ПОТОК "LTE Task" (CONFIG_G4): Lte_Run
  *            Vector_Run_Pre_Init()      однократно при старте (аналог
  *                                       Vector_Run_Pre_Init)
  *            Vector_Run_Measure()       измерения прибора + Gps_Run (аналог
  *                                       Avis_Run_Measure); BLE/LoRa/LTE Run -
  *                                       в своих потоках модулей
  *            Vector_RunFlashMemory()    журнал/конфиг во внешней flash
  *            Vector_Options_System()    сервис (аналог Vector_Options_System),
  *                                       поток Measure Task
  *            command_message(), Ble_Receive(), Lte_Receive(),
  *            Uart_Channel_Receive(), Ble_Run(), Lora_Run(), Lte_Run(),
 *            Gps_Run()
  *                                       СЛАБЫЕ заглушки модулей: ваша
  *                                       реализация в файле модуля заменит их
  *                                       при линковке сама
  *
  *          ЧТО НАПОЛНЯТЬ: всё, что помечено TODO. Каркас потоков, счётчики
  *          (tasks_status) и порядок вызовов уже рабочие.
  *
  *          ПРАВИЛО ВЛАДЕЛЬЦА КОЛЬЦА (buffer.h, SPSC): у каждого UART ровно
  *          ОДИН потребитель-поток. Кольцо TYPE_BLE читает только
  *          Ble_TransmitReceive (BLE Task). Кольцо TYPE_LORA в рабочем режиме
  *          читает Lora_Receive() (Receiver Task); во время инициализации
  *          AT-обмен Lora_TransmitReceive (LoRa Task) тоже читает его -
  *          Lora_Receive() в это время не пускает гейт
  *          get_state_init_flag_lora() (решение автора, «не ломается»).
  *          Из прочих потоков/таймеров в InputBuffer[] не лазить.
  *
  *          КОНТЕКСТ: все потоки - обычные потоки ThreadX, здесь можно
  *          блокироваться (мьютексы, сон, лог). Из ISR сюда не заходить.
  ******************************************************************************
  */
/* Инклуды проекта - В ОДНОМ МЕСТЕ: main_vector.h (агрегатор) содержит всё -
   CubeMX/HAL, конфигурацию, стандарт, ядро (shared_ и vector_ заголовки,
   tx_api), модули, память/журнал, звук, потоки и экран (TFT.h и
   TFT_indicator.h при CONFIG_TYPE_LCD_TFT). Здесь использовались: rand()
   (stdlib), sf_probe/SF_CONFIG_BASE (spiflash/sfmap), TFT_Rotation (TFT.h),
   button1..3 (stm32u5xx_it.h), TX_DISABLE (tx_api) - всё из агрегатора.   */
#include "main_vector.h"
#include "Command_vector.h"

/* Глобальные переменные состояния */
uint16_t FlashErase = 0;   /* 1 = стереть, 2 = стереть + перезаписать */


sys_state_t sys_state = {
  .power         = DEVICE_TURNED_OFF_PRE_INIT,
  .process       = SYS_PROC_IDLE,
  .soft_reset    = 0,
  .data_exchange = 0,
  .block_sound   = 0,
  .fw_pending    = 0
};

/* ============================================================================
 *                                 МАКРОСЫ
 * Своих макросов у main_vector.c нет: приоритеты/стеки/задержки потоков -
 * vector_config.h (VECTOR_TASKS_*), типы и макросы состояния прибора -
 * shared_types.h/shared_macros.h, инклуды - main_vector.h (агрегатор).
 * Новый макрос ЭТОГО файла добавлять СЮДА - до блока переменных.
 * Порядок в файле (указание автора): МАКРОСЫ -> ПЕРЕМЕННЫЕ -> ФУНКЦИИ.
 * ============================================================================ */

/* ============================================================================
 *                                ПЕРЕМЕННЫЕ
 * ВСЕ определения файла - в одном месте (раньше были разбросаны по разделам:
 * такты в начале, данные прибора и потоки в середине, датчики в конце).
 * Порядок блоков: такты/таймеры -> данные прибора -> потоки (дескрипторы,
 * стеки, мьютекс конфига, состояние) -> датчики -> объявления функций.
 * Внешние объявления: shared_types.h (Sns_Cfg_struct, sys_state.power, ...),
 * vector_tasks.h (tasks_status), main_vector.h (sensors_status).
 * ============================================================================ */

/* -------------------------------------------------- такты и таймеры прибора ---
 * Три источника времени и назначение каждого - в баннере у функций
 * Countdown_Timer()/Timer_Tick_1ms()/Timer_Tick_1s() ниже.                   */
volatile Timer_variables timer = {0};
volatile DOWN_TIMER      countdown_time = {0};
volatile DOWN_TIMER_RTC  countdown_time_rtc = {0};
/* Текущий экран (IS_STATE_SCREEN/TO_GO_STATE_SCREEN - shared_macros.h):
   зеркало menu_status.screen для слоя индикации (LCD_Fill_Template). Пишет
   меню (Menu_Init/Menu_GoTo в Menu_vector.c); экземпляр здесь, чтобы символ
   линковался при любой конфигурации.                                        */
volatile uint8_t state_screen = 0;
/* Метка быстрого ритма Measure Task (ALERT_MOTION_POLL_MS = 100 мс): опрос
   детектора движения lis3dh_motion_poll() + движок статусов Alert_Tick().
   Свой отсчёт по VTICK_MS, потому что timer.flag_100ms принадлежит LVGL Task
   (Menu_Run/Vector_Run_Indication) - два потребителя одного флага дали бы
   гонку и «проглоченные» такты.                                              */
static uint32_t alert_tick_ms = 0;

#if VECTOR_TASKS_ENABLE

/* ------------------------------------------------------- данные прибора ---
 * Экземпляры структур, которые объявляет shared_types.h (в Avis они жили в
 * Avis_main.c). Определены ЗДЕСЬ, в файле приложения: если заведёте отдельный
 * модуль конфигурации прибора - перенесите определения туда и удалите эти.
 *
 *   Sns_Cfg_struct      рабочий конфиг и состояние: Status/StateErr, данные
 *                       датчиков (Temperature/Humidity/Pressure), батарея,
 *                       серийный номер, параметры LoRa и калибровка BME280
 *                       (Config_tempcal). Сюда пишет bme280_measure(),
 *                       отсюда читают модули обмена.
 *   sys_state.power         прибор включён/выключен (DEVICE_TURNED).
 *
 * ВАЖНО: до Vector_Run_Pre_Init() Sns_Cfg_struct zero-init (статусы сброшены).
 * Pre_Init грузит конфиг из внешней flash (read_param, CRC) либо пишет
 * заводской (DefaultConfig + save_param); биты включения модулей обмена
 * дополнительно выставляются по флагам сборки CONFIG_*.                   */
SNS_CFG          Sns_Cfg_struct;
SNS_CFG          Cfg_structdef_read;
BLE_TELEMETRY    Ble_telemetry;      /* телеметрия BLE: окружение + Connected_device */
/* DevEUI/AppKey для COM теперь живут в конфиге: Sns_Cfg_struct.Config_lora
   (appkey_com/deveui_com, shared_types.h). */

/* --------------------------------------------------------------- потоки ----
 * Приоритеты (в ThreadX МЕНЬШЕ = выше): Audio Player = 10, Receiver = 12,
 * Measure = 13, LVGL = 15. Обмен данными не должен обгонять звук.
 * Стек - в БАЙТАХ (в FreeRTOS xTaskCreate считает слова: 512 слов там =
 * 2048 байт здесь).                                                          */
static TX_THREAD receiver_task_handler;
static TX_THREAD measure_task_handler;
static uint8_t   receiver_task_stack[VECTOR_TASKS_RECEIVER_STACK] __attribute__((aligned(8)));
static uint8_t   measure_task_stack[VECTOR_TASKS_MEASURE_STACK]   __attribute__((aligned(8)));
#if CONFIG_BLE                          /* п.65: отдельные потоки BLE и LoRa  */
static TX_THREAD ble_task_handler;
static uint8_t   ble_task_stack[VECTOR_TASKS_BLE_STACK]           __attribute__((aligned(8)));
#endif
#if CONFIG_LORA
static TX_THREAD lora_task_handler;
static uint8_t   lora_task_stack[VECTOR_TASKS_LORA_STACK]         __attribute__((aligned(8)));
#endif
#if CONFIG_G4                           /* «для Lte_Run тоже нужен свой поток» (автор); NB-IoT - аналогично */
static TX_THREAD lte_task_handler;
static uint8_t   lte_task_stack[VECTOR_TASKS_LTE_STACK]           __attribute__((aligned(8)));
#endif
/* LVGL Task (дисплей/индикация): создавался отдельно в app_azure_rtos.c -
   перенесён сюда, в общий ряд потоков прибора (вопрос автора п.1).           */
static TX_THREAD lvgl_task_handler;
static uint8_t   lvgl_task_stack[VECTOR_TASKS_LVGL_STACK]         __attribute__((aligned(8)));

static void receiver_task_function(ULONG thread_input);
static void measure_task_function(ULONG thread_input);
static void lvgl_task_function(ULONG thread_input);
#if CONFIG_BLE
static void ble_task_function(ULONG thread_input);
#endif
#if CONFIG_LORA
static void lora_task_function(ULONG thread_input);
#endif
#if CONFIG_G4
static void lte_task_function(ULONG thread_input);
#endif

/* Функции модулей обмена зовутся из потоковых функций НИЖЕ, а определены ещё
   ниже (weak-заглушки ~1000) либо в файлах модулей при CONFIG_*=1 (их
   заголовки включены в main_vector.h ПОД ТЕМИ ЖЕ гейтами). Объявления здесь -
   иначе при CONFIG_BLE=0/CONFIG_LORA=0 компилятор даст implicit-declaration:
   заголовки модулей выключены, а weak-заглушка ещё не объявлена.
   (Lora_Receive объявлен в Lora_S7678S.h - вызов в receiver_task закрыт
   гейтом CONFIG_LORA, заголовок включён тем же гейтом; Ble_Receive/
   Lte_Receive/Lte_Run - в vector_tasks.h.)                                  */
void Ble_Run(void);
void Ble_Receive(void);
void Lora_Run(void);

/* Блокировка конфигурации (п.65): Sns_Cfg_struct пишут НЕСКОЛЬКО потоков
   (LoRa-downlink, будущий конфигуратор COM/BLE, меню/LVGL, сброс к заводским
   в receiver). Под мьютексом выполняются только RMW-секции (биты State,
   PeriodTimeLora/флаги, копирование структуры); одиночные чтения выровненных
   u16/u32 на Cortex-M33 атомарны - читатели блокировку не берут. Создан в
   vector_tasks_init() ДО потоков; до создания (Pre-SMP старт) - no-op.   */
static TX_MUTEX cfg_mtx;
static volatile uint8_t cfg_mtx_ok = 0;

/* ------------------------------------------------------------- состояние ---
 * ВСЁ состояние потоков и счётчики модулей - в ОДНОЙ структуре tasks_status
 * (в отладчике достаточно одной строки `tasks_status`). Начальные значения
 * задаются здесь, дальше поля правят потоки и заглушки модулей.
 * ВНИМАНИЕ: определение было случайно удалено в коммите 6b3df8b - сборка
 * теряла линковку (undefined reference to `tasks_status` во всех потоках);
 * восстановлено ранее. Экземпляр объявляет vector_tasks.h (extern).         */
volatile tasks_status_t tasks_status =
{
  .receiver_running   = 0u,
  .measure_running    = 0u,
  .cnt_pre_init       = 0u
};

/* ---------------------------------------------------------- датчики (I2C1) ---
 * BME280 / LIS3DH / MAX17048: как устроен опрос и поворот экрана - в баннере
 * у sensors_init()/sensors_read() ниже.                                     */
volatile sensors_status_t sensors_status = {0};

/* Флаг "ориентация изменилась, поворот не применён": ставится в sensors_read(),
   снимается в sensors_rotation_changed().                                    */
static volatile uint8_t rotation_pending = 0u;

#endif /* VECTOR_TASKS_ENABLE */

/* ============================================================================
 *                                 ФУНКЦИИ
 * ============================================================================ */

/* ============================================================================
 *  ТАКТЫ ПРИБОРА И БОРД-ИНИЦИАЛИЗАЦИЯ
 *  Вне #if VECTOR_TASKS_ENABLE: их зовут прерывания (TIM3, RTC wakeup) и
 *  main() - они обязаны существовать всегда.
 *
 *  ТРИ ИСТОЧНИКА ВРЕМЕНИ В ПРОЕКТЕ (каждый для своего):
 *    тик ThreadX (10 мс, vector_tick.h) - VTICK_MS/VTICK_SLEEP_MS: сны потоков,
 *        таймауты модулей (SPI-DMA, экран, watchdog звука);
 *    TIM3 1 кГц  - countdown_time[] (мс) и флаги timer.flag_1ms/10ms/100ms/1s:
 *        логика прибора и таймауты кадров UART;
 *    RTC wakeup 1 с - countdown_time_rtc[] (с): то, что должно жить и во сне
 *        (периоды передачи LoRa/BLE, часы working_hours - время в секундах).
 *  Макросы START/TEST/RESET/END_TIMER[_RTC] - в shared_macros.h.
 * ============================================================================ */

/* Декремент миллисекундных таймеров. КОНТЕКСТ: прерывание TIM3. */
static void Countdown_Timer(void)
{
	uint8_t i = 0;
	for(i = 0; i < COUNT_TIMERS; i++)
	{
		if(countdown_time.Timers[i])
		{
			countdown_time.Timers[i] --;
			if(!countdown_time.Timers[i])
				END_TIMER(i);
		}
	}
}

/* Декремент секундных таймеров. КОНТЕКСТ: прерывание RTC wakeup. */
static void Countdown_Timer_Rtc(void)
{
	uint8_t i = 0;
	for(i = 0; i < COUNT_TIMERS_RTC; i++)
	{
		if(countdown_time_rtc.Timers[i])
		{
			countdown_time_rtc.Timers[i] --;
			if(!countdown_time_rtc.Timers[i])
				END_TIMER_RTC(i);
		}
	}
}

/* Сбросить все секундные таймеры (например, при пробуждении из сна). */
void Clear_Timer_Rtc(void)
{
	uint8_t i = 0;
	for(i = 0; i < COUNT_TIMERS_RTC; i++)
	{
		if(countdown_time_rtc.Timers[i])
		{
			countdown_time_rtc.Timers[i] = 0;
			END_TIMER_RTC(i);
		}
	}
}

/* Такт 1 мс: таймеры, флаги 1/10/100/1000 мс, счётчики кнопок, таймауты
   кадров UART. Звать из HAL_TIM_PeriodElapsedCallback(TIM3) - одна строка.
   КОНТЕКСТ: прерывание, только счёт и флаги.                                */
void Timer_Tick_1ms(void)
{
	Countdown_Timer();

	timer.flag_1ms = 1;
	timer.count_1ms++;
	if(timer.count_1ms >= 10){
		timer.count_1ms = 0;
		timer.flag_10ms = 1;
		timer.count_10ms++;
		if((timer.count_10ms % 10) == 0){
			timer.flag_100ms = 1;
			timer.count_100ms++;
			if(timer.count_100ms >= 10){
				timer.count_10ms = 0;
				timer.count_100ms = 0;
				timer.flag_1s = 1;
				timer.count_1s++;
			}
		}
	}

	/* длинное нажатие: счётчик растёт, пока кнопка удерживается */
	if(button1.button_flag){
		button1.button_count++;
	}
	if(button2.button_flag){
		button2.button_count++;
	}
	if(button3.button_flag){
		button3.button_count++;
	}
	/* SOS: button_sos - зеркала Button1 (EXTI в stm32u5xx_it.c ставит его
	   button_flag/button_count вместе с button1), но счётчик СВОЙ и растёт
	   отдельно: порог SOS (VECTOR_MENU_PRESS_SOS_MS, 3 с) длиннее обычного
	   LONG (1.5 с), а decode_button() в Menu_vector.c обнуляет button1.
	   Читает счётчик Button_Sos() (Menu_vector.c, стандартная практика Button_Sos). */
	if(button_sos.button_flag){
		button_sos.button_count++;
	}

	/* таймауты кадров периферийных UART */
#if CONFIG_UART
	Uart_Command_Receive_Timer_Inc();
#endif
#if CONFIG_GPS
	Uart_Gps_Receive_Timer_Inc();
#endif
#if CONFIG_LORA
	Uart_Lora_Receive_Timer_Inc();
#endif
}

/* Такт 1 с: секундные таймеры, часы (working_hours += 1), флаг старта, таймер окончания
   режима обмена данными. Звать из HAL_RTCEx_WakeUpTimerEventCallback() - одна
   строка. Источник такта: RTC WakeUp (CK_SPRE, ровно 1 Гц) - куб запускает его
   с _IT и разрешает RTC_IRQn (rtc.c), колбэк живёт в stm32u5xx_it.c.
   КОНТЕКСТ: прерывание.                                                     */
void Timer_Tick_1s(void)
{
	timer.flag_start_work = 1;
	timer.flag_start_work_bat_sys = 1;

	Sns_Cfg_struct.Working_data.working_hours += 1;

	/* Часы: +1 каждую секунду (автор). В резервный регистр RTC BKP0 счётчик
	   из ISR НЕ пишем: сверку и запись раз в секунду делает
	   Vector_Options_System() по flag_start_work_bat_sys через
	   RTC_WriteTime() (vector_macros.c) - поток, а не прерывание.
	   При включении Pre_Init читает BKP0 ПОСЛЕ конфигурации.                */

	Countdown_Timer_Rtc();
}

/* Таймаут кадра COM-порта. Weak-заглушка: реализация появится вместе с
   command_message() (её счётчик - в buffer_uart_command или подобном).       */
__attribute__((weak)) void Uart_Command_Receive_Timer_Inc(void)
{
}

/* ============================================================================
 *  БОРДОВАЯ ИНИЦИАЛИЗАЦИЯ ДО RTOS  (бывший vector_board.c)
 *  Звать из main() (USER CODE BEGIN 2) ОДНИМ вызовом - до MX_ThreadX_Init().
 *  КОНТЕКСТ: стек MSP, планировщика нет - спать нельзя, паузы только
 *  DelayInt() (цикл ядра), лог работает (vlog_init ещё не вызван - печатает
 *  без мьютекса).
 * ============================================================================ */
void Vector_Run_Board_Init(void)
{
  fw_update_init();  /* PWR + BKP-доступ */

#if VECTOR_AUDIO_SELFTEST
  uint32_t i;
#endif

  /* 0b. Разрешить доступ к backup-домену (снять PWR DBP): ранее часы прибора
        working_hours - Unix-секунды из КАЛЕНДАРЯ RTC (RTC_ReadTime/
        RTC_WriteTime из vector_macros.c, подход автора; календарь живёт от
        VBAT). Без этого бита запись в календарь/BKP МОЛЧА игнорируется.
        На U5 функция HAL_PWR_EnableBkUpAccess (PWR-модуль, не Ex).
        КОНТЕКСТ: до RTOS.                                                  */
  HAL_PWR_EnableBkUpAccess();

#if VECTOR_DBG_FREEZE_TICK
  /* Остановка тайм-базы HAL (TIM6), пока ядро стоит на брейкпоинте: иначе
     внутренние таймауты HAL "сгорают" за один останов. На боевой прошивке
     (без отладчика) ни на что не влияет.                                     */
  DBGMCU->APB1FZR1 |= DBGMCU_APB1FZR1_DBG_TIM6_STOP;
#endif

  /* 1. Оконечный усилитель: SD_MODE (PC9) в low = shutdown, звука не будет.
        Правильное место - CubeMX (PC9 -> GPIO output level = High), тогда шаг
        убирается; до тех пор страховка здесь.                               */
  GPIO_WritePin(SD_MODE_GPIO_Port, SD_MODE_Pin, PIN_SET);
  DelayInt(5);

  /* 2. Проба внешней SPI flash: sf_jedec = { C2 28 17 } (MX25R6435F),
        sf_probe_rc = 0. Чистый опрос, RTOS не нужен.                        */
  (void)sf_probe();
  LOG_I(VLOG_M_SYS, "probe rc=%d jedec=%x %x %x", (int32_t)sf_probe_rc,
        (uint32_t)sf_jedec[0], (uint32_t)sf_jedec[1], (uint32_t)sf_jedec[2]);

#if VECTOR_AUDIO_SELFTEST
  /* 3. Прямая проверка звукового тракта (const-PCM -> SAI DMA -> усилитель),
        без очереди/потока/внешней flash. 0 = тракт работает.                */
  for (i = 0; i < (uint32_t)VECTOR_AUDIO_SELFTEST; i++)
  {
    if (audio_selftest() != 0)
    {
      break;
    }
    DelayInt(300);
  }
#endif
}

#if VECTOR_TASKS_ENABLE

/* коэффициент пересчёта концентрации для RF-пакетов (LoRa/BLE). В Avis -
   таблица conversion_factor_rf[] из Menu_vector_Functionality.c (пересчёт
   мг/м³ <-> PPM <-> %НКПР по настройкам канала); порт таблицы - за автором.
   Слабая заглушка: 1.0 (данные AVIS приходят по BLE УЖЕ масштабированными -
   Ble_CompleteDataSet отправителя применяет ту же формулу, поэтому для
   pass-through в LoRa v4 коэффициент не нужен). КОНТЕКСТ: Measure Task.
   TODO надо отовсюду убрать, так как у нас нет коэфф перевода*/
__attribute__((weak)) float Get_Conversion_factor_rf(uint8_t chan)
{
  (void)chan;
  return 1.0f;
}

void Sys_Cfg_Lock(void)
{
  if ((cfg_mtx_ok != 0u) && (tx_thread_identify() != (TX_THREAD *)0))
  {
    (void)tx_mutex_get(&cfg_mtx, 50);
  }
}

void Sys_Cfg_Unlock(void)
{
  if ((cfg_mtx_ok != 0u) && (tx_thread_identify() != (TX_THREAD *)0))
  {
    (void)tx_mutex_put(&cfg_mtx);
  }
}

/* Отметить вызов приёма/обмена модуля: счётчик + метка времени (тик RTOS).
   КОНТЕКСТ: потоки прибора.                                                   */
static void mod_receive_call(task_module_t mod)
{
  tasks_status.mod[mod].cnt_receive_calls++;
  tasks_status.mod[mod].last_receive_ms = VTICK_MS();
}

static void mod_run_call(task_module_t mod)
{
  tasks_status.mod[mod].cnt_run_calls++;
  tasks_status.mod[mod].last_run_ms = VTICK_MS();
}

/* ============================================================================
 * ПОТОК ПРИЁМА: здесь принимается и парсится ВСЁ, что приходит по UART'ам.
 * Порядок вызовов - как в receiver_task_function() на другом приборе:
 * сначала COM (режим обмена данными), затем радио-модули, затем сенсорный
 * UART, в конце сервисные действия.
 *
 * Ритм: VTICK_SLEEP_MS(VECTOR_TASKS_RECEIVER_DELAY_MS). В Avis там
 * vTaskDelay(2) при тике 1 мс; здесь тик RTOS = 10 мс (TX_TIMER_TICKS_PER_SECOND
 * = 100), поэтому меньше одного тика спать не получится - это и есть минимальная
 * пауза. Приём байтов из колец при этом не теряется: их копит ISR.            */
static void receiver_task_function(ULONG thread_input)
{
  (void)thread_input;

  tasks_status.receiver_running = 1u;
  LOG_I(VLOG_M_TASKS, "receiver task: com=%u lora=%u ble=%u lte=%u gps=%u (delay %u ms)",
        (uint32_t)CONFIG_UART, (uint32_t)CONFIG_LORA, (uint32_t)CONFIG_BLE,
        (uint32_t)CONFIG_G4, (uint32_t)CONFIG_GPS,
        (uint32_t)VECTOR_TASKS_RECEIVER_DELAY_MS);

  /* В рабочий режим НЕ входим, пока Vector_Run_Pre_Init() (поток measure)
     не выставит DEVICE_TURNED_ON - логика автора из Avis (ни один поток не
     работает до пред-инита). Секундная сверка календаря RTC из
     Vector_Options_System() (теперь в потоке measure) до Pre_Init так же
     не начинается: working_hours ещё может нести ПРОШЛОЕ значение из конфига,
     и сверка отравила бы backup-домен (стартовая гонка, PLAN п.59); в measure
     порядок гарантирован вызовом Pre_Init в том же потоке до цикла.        */
  while (sys_state.power == DEVICE_TURNED_OFF_PRE_INIT)
  {
    VTICK_SLEEP_MS(VECTOR_TASKS_RECEIVER_DELAY_MS);
  }

  while (1)
  {
    tasks_status.cnt_receiver_passes++;

    /* --- COM/терминал: команды обмена данными ------------------------------
     * В Avis вызов закрыт статусом режима обмена:
     *   if (TEST_STATUS_COMMON_BIT(ST_COMMON_BIT_DATA_EXCHANGE)) command_message();
     * Макросы и Sns_Cfg_struct определены (shared_macros.h/shared_types.h), но
     * бит ST_COMMON_BIT_DATA_EXCHANGE ставить пока некому: модуль COM
     * (command_message) не перенесён - guard раскомментируется вместе с ним.  */
#if CONFIG_UART
    /* if (TEST_STATUS_COMMON_BIT(ST_COMMON_BIT_DATA_EXCHANGE)) */
    {
      mod_receive_call(TASK_MOD_COM);
//      uint8_t test_req[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x01, 0x84, 0x0A};
//      for (int i = 0; i < sizeof(test_req); i++) {
//          InputBuffer[TYPE_USART].buffer[InputBuffer[TYPE_USART].end] = test_req[i];
//          InputBuffer[TYPE_USART].end = (InputBuffer[TYPE_USART].end + 1) % 255;
//      }
      command_message();
    }
#endif

    /* --- LoRa/BLE: приём вернулся в receiver (решение автора; Run-циклы -
     * в своих потоках ble_task/lora_task). AT-обмену Lora_TransmitReceive
     * не мешает: до инициализации модуля Lora_Receive() не пускает гейт
     * get_state_init_flag_lora() == 1, а обмен идёт как раз ДО выставления
     * флага; в рабочем режиме гейт - TimeFlagRX (кадр по тишине 50 мс).
     * Ble_Receive() - заглушка: кольцо TYPE_BLE читает Ble_TransmitReceive
     * в BLE Task.                                                           */
#if CONFIG_LORA
    mod_receive_call(TASK_MOD_LORA);
    Lora_Receive();
#endif
#if CONFIG_BLE
    Ble_Receive();
#endif
    /* --- LTE/GSM ------------------------------------------------------------ */
#if CONFIG_G4
    mod_receive_call(TASK_MOD_LTE);
    Lte_Receive();
#endif
    /* --- GPS/GNSS: приём и разбор NMEA ------------------------------------- */
#if CONFIG_GPS
    /* if (TEST_STATUS_COMMON_BIT(ST_COMMON_BIT_TURN_ON_GPS)) */
    {
      mod_receive_call(TASK_MOD_GPS);
      Gps_Receive();
    }
#endif

    /* Сервис Vector_Options_System() перенесён в measure_task (решение автора). */

    VTICK_SLEEP_MS(VECTOR_TASKS_RECEIVER_DELAY_MS);
  }
}

/* ============================================================================
 * ПОТОК ИЗМЕРЕНИЙ/ПЕРИОДИКИ: аналог measure_task_function() в Avis_main.c.
 * Один раз делает Vector_Run_Pre_Init(), затем по флагу timer.flag_1s
 * (такт 1 с от TIM3) вызывает Vector_Run_Measure() и
 * Vector_RunFlashMemory().                                                    */
static void measure_task_function(ULONG thread_input)
{
  (void)thread_input;

  /* Однократная инициализация прибора */
  Vector_Run_Pre_Init();
  tasks_status.cnt_pre_init++;

  tasks_status.measure_running = 1u;
  LOG_I(VLOG_M_TASKS, "measure task: 1 s tick, delay %u ms",
        (uint32_t)VECTOR_TASKS_MEASURE_DELAY_MS);

  while (1)
  {
    tasks_status.cnt_measure_passes++;

    if(sys_state.power != DEVICE_TURNED_OFF){
		/* Такт 1 с ставит Timer_Tick_1ms() (TIM3); флаг сбрасываем сами - как в
		   measure_task_function на других приборах.                            */
		if (timer.flag_1s)
		{
		  timer.flag_1s = 0;

		  tasks_status.cnt_measure_runs++;
		  tasks_status.last_measure_ms = VTICK_MS();

		  Vector_Run_Measure();
	#if VECTOR_SND_LOG_TEST
		  SndLogTest_Run1s();   /* [ВРЕМЕННЫЙ ТЕСТ] звук+журнал - удалить после проверки */
	#endif
		}
		Vector_RunFlashMemory();

		/* --- быстрый ритм 100 мс (ALERT_TICK_MS): детектор движения + статусы ---
		   Опрос акселерометра именно здесь: владелец шины I2C1 - Measure Task
		   (sensors_init/sensors_read), а генераторы INT1/INT2 уже заняты
		   6D-ориентацией и free-fall, поэтому движение ловим опросом 10 Гц.
		   Alert_Tick() ведёт счёт неподвижности (окно + предаварийный таймер),
		   свежесть устройств комплекта (СИЗ/ГА/браслет), забирает downlink LoRa
		   (бит эвакуации + блок Message), считает ошибки прибора/батарею и
		   решает, КАКОЙ статус сейчас оповещает (арбитраж), а сами фазы
		   свет/звук/вибро крутит Alert_IndicationTick() в LVGL Task.
		   Из секундного такта это не сделать: снятие статуса движением и отсчёт
		   «времени на реакцию» запаздывали бы до 1 с.                          */
		if (VTICK_ELAPSED_MS(alert_tick_ms) >= ALERT_MOTION_POLL_MS)
		{
		  alert_tick_ms = VTICK_MS();
	#if CONFIG_LIS3DH
		  (void)lis3dh_motion_poll();
	#endif
		  Alert_Tick();
		}
  }

    /* --- сервис: soft reset, стирание flash, конец режима обмена, батарея и
       сверка часов раз в секунду. Перенесено из receiver_task (решение автора);
       заодно «предсмертная» запись save_event_type_2 перед NVIC_SystemReset
       теперь соответствует правилу «во flash пишет только Measure Task».   */
    Vector_Options_System();

    /*  (замечание автора п.5): меню/индикация здесь НЕ живут - они в
       потоке LVGL Task по образцу indication_task_function из Avis_main.c
       (timer.flag_100ms -> Vector_Run_Indication(), затем lv_timer_handler).
       См. lvgl_task_function (этот файл) и Menu_vector.c.                               */

    VTICK_SLEEP_MS(VECTOR_TASKS_MEASURE_DELAY_MS);
  }
}

/* ============================================================================
 * ПОТОК BLE (п.65, решение автора: «отдельные потоки ble и lora друг от
 * друга»): цикл AT «запрос-ответ» с модулем MK01 - запросов много, они
 * последовательные, ждать ответы прерываниями не получается, поэтому свой
 * частый ритм VECTOR_TASKS_BLE_DELAY_MS (5 мс). Ble_Run() держит ритм
 * (INIT/SET/SLEEP-таймеры, ADVMSDDATAGET, мосты п.66: Ble_UpdateInputData ->
 * ble_in в начале прохода, Ble_Control_States_Update -> Connected_device/
 * Ble_telemetry под TX_DISABLE и ERR_BLE под Sys_Cfg_Lock в конце).
 * Ble_Receive() (заглушка) зовётся из receiver_task (решение автора);
 * ring TYPE_BLE читает Ble_TransmitReceive здесь. Поток создаётся ТОЛЬКО
 * при CONFIG_BLE (vector_tasks_init).
 * КОНТЕКСТ: поток "BLE Task".
 * ============================================================================ */
#if CONFIG_BLE
static void ble_task_function(ULONG thread_input)
{
  (void)thread_input;

  /* В рабочий режим НЕ входим до конца Vector_Run_Pre_Init (sys_state.power,
     п.60) - как receiver.                                                    */
  while (sys_state.power == DEVICE_TURNED_OFF_PRE_INIT)
  {
    VTICK_SLEEP_MS(VECTOR_TASKS_BLE_DELAY_MS);
  }

  while (1)
  {
    mod_run_call(TASK_MOD_BLE);
    Ble_Run();

    VTICK_SLEEP_MS(VECTOR_TASKS_BLE_DELAY_MS);
  }
}
#endif /* CONFIG_BLE */

/* ============================================================================
 * ПОТОК LoRa (п.65): Lora_Run() - мост Lora_UpdateInputData, ритм
 * TIMER_RTC_LORA_DATA_*, сборка/передача. Приём Lora_Receive() - в
 * receiver_task (решение автора). Приоритет 12 = receiver: оба потока спят
 * каждый проход, друг друга не глушат. Поток создаётся ТОЛЬКО при CONFIG_LORA
 * (vector_tasks_init).
 * КОНТЕКСТ: поток "LoRa Task".
 * ============================================================================ */
#if CONFIG_LORA
static void lora_task_function(ULONG thread_input)
{
  (void)thread_input;

  while (sys_state.power == DEVICE_TURNED_OFF_PRE_INIT)
  {
    VTICK_SLEEP_MS(VECTOR_TASKS_LORA_DELAY_MS);
  }

  while (1)
  {
    mod_run_call(TASK_MOD_LORA);
    Lora_Run();

    VTICK_SLEEP_MS(VECTOR_TASKS_LORA_DELAY_MS);
  }
}
#endif /* CONFIG_LORA */

/* ============================================================================
 * ПОТОК LTE (решение автора: «для Lte_Run тоже нужен свой поток»): AT-диалог
 * модема - регистрация в сети, передача данных (Lte_Run - пока weak-заглушка,
 * наполнить переносом с Avis). Приём Lte_Receive() - в receiver_task, НЕ здесь.
 * Поток создаётся ТОЛЬКО при CONFIG_G4 (vector_tasks_init); когда появится
 * NB-IoT - ему такой же слот (свой CONFIG_* и поток).
 * КОНТЕКСТ: поток "LTE Task".
 * ============================================================================ */
#if CONFIG_G4
static void lte_task_function(ULONG thread_input)
{
  (void)thread_input;

  while (sys_state.power == DEVICE_TURNED_OFF_PRE_INIT)
  {
    VTICK_SLEEP_MS(VECTOR_TASKS_LTE_DELAY_MS);
  }

  while (1)
  {
    mod_run_call(TASK_MOD_LTE);
    Lte_Run();

    VTICK_SLEEP_MS(VECTOR_TASKS_LTE_DELAY_MS);
  }
}
#endif /* CONFIG_G4 */

/* ============================================================================
 * ПОТОК ДИСПЛЕЯ/ИНДИКАЦИИ (LVGL Task) - перенесён из app_azure_rtos.c:
 * создание потоков теперь ЕДИНООБРАЗНО в vector_tasks_init() (вопрос автора
 * п.1: «у остальных модулей - внутри их файлов, а у LVGL прямо в
 * tx_application_define»). Тело прежнее (app_azure_rtos.c lvgl_thread_entry):
 *   100 мс (timer.flag_100ms от TIM3) - Vector_Run_Indication() (CONFIG_DISPLAY);
 *   каждый цикл (~10 мс)              - Alert_IndicationTick(): движок фаз
 *                                       свет/звук/вибро (и при выключенном
 *                                       приборе - сценарий включения);
 *   TFT+LVGL                          - lv_timer_handler() под гейтом
 *                                       TFT_Initialized == 1 (панель поднята
 *                                       ui_lv_init по нажатию кнопки питания).
 * Работает только после Vector_Run_Pre_Init (cnt_pre_init != 0) - до него
 * конфиг/журнал не готовы, индикацию рисовать нечем.
 * КОНТЕКСТ: поток "LVGL Task".
 * ============================================================================ */
static void lvgl_task_function(ULONG thread_input)
{
  (void)thread_input;

  while (1)
  {
    if (tasks_status.cnt_pre_init != 0u)    /* Pre_Init завершён */
    {
      if (timer.flag_100ms != 0u)
      {
        timer.flag_100ms = 0u;
#if CONFIG_DISPLAY
        Vector_Run_Indication();
#endif
      }
      /* Движок индикации (Alert_vector): тик ~каждые 10 мс.
         Вне гейта flag_100ms и вне CONFIG_DISPLAY: работает и при выключенном
         приборе - сценарий включения (Button_Run_Start -> AlertSeq_PowerOn)
         стартует как раз в состоянии OFF. Реестр статусов (Alert_Tick) живёт
         в Measure Task, а фазы свет/звук/вибро - здесь: владелец аудио-плеера
         и LVGL именно этот поток. */
      Alert_IndicationTick();
#if (CONFIG_TYPE_LCD_TFT && VECTOR_LCD_USE_LVGL)
      if (TFT_Initialized == 1u)
      {
        lv_timer_handler();
      }
#endif
    }
    VTICK_SLEEP_MS(VECTOR_TASKS_LVGL_DELAY_MS);              /* 10 мс = 1 тик RTOS */
  }
}

/* ============================================================================
 *                               НАПОЛНЕНИЕ ПРИБОРА
 * ============================================================================ */

/* Однократная инициализация при старте потока измерений.
   КОНТЕКСТ: поток measure_task (планировщик уже запущен - можно спать и
   брать мьютексы).                                                           */
void Vector_Run_Pre_Init(void)
{
  LOG_I(VLOG_M_TASKS, "pre init");
  //----------------------------------------------------------------------------
  // Для уменьшения потребления, пин PWR_WAKEUP_PIN4_LOW_1 на всякий случай, так как в слип наврятли мы войдем
	HAL_PWR_EnableWakeUpPin(PWR_WAKEUP_PIN4_LOW_1);
	HAL_FLASHEx_ConfigLowPowerRead(FLASH_LPM_ENABLE);
	HAL_PWREx_EnableUltraLowPowerMode();
	__HAL_RCC_MSIKSTOP_DISABLE();
	__HAL_RCC_HSISTOP_DISABLE();
  //----------------------------------------------------------------------------
  /* Конфигурация прибора - внешняя flash (extstore: рабочая область
     SF_CONFIG_BASE 0x400000, CRC32 extstore + CRC16 внутри SNS_CFG; заводская
     область SF_CONFIG_DEFAULT 0x401000 - см. Vector_RunFlashMemory). Первый
     пуск или битые данные -> заводской конфиг в RAM и сразу сохранение.
     read_param также восстанавливает working_hours_offset (СМЕЩЕНИЕ; часы -
     это working_hours, см. shared_types.h) и AppKey (CONFIG_LORA).
     КОНТЕКСТ: поток (мьютекс extstore уже создан в tx_application_define). */
  uint8_t cfg_ok = (uint8_t)((read_param((uint8_t *)&Sns_Cfg_struct,
                        (uint16_t)sizeof(SNS_CFG), SF_CONFIG_BASE) != 0u) ? 1u : 0u);
  if (cfg_ok != 0u)
  {
    /* %x БЕЗ флагов ширины: форматтер vlog свой (vector_log.c) и поддерживает
       только %s %d %u %x %X %c %% - "%04x" печатался бы как есть, ломая
       строку и порядок аргументов (PLAN.md п.55).                          */
    LOG_I(VLOG_M_SYS, "config: loaded (wh_off=%u s, serial=%x%x)",
          (uint32_t)Sns_Cfg_struct.Working_data.working_hours,
          (uint32_t)Sns_Cfg_struct.Config_common.SerialHi,
          (uint32_t)Sns_Cfg_struct.Config_common.SerialLo);
  }
  else
  {
    LOG_W(VLOG_M_SYS, "config: load/CRC fail -> DefaultConfig + save");
    DefaultConfig(&Sns_Cfg_struct);
    /* Прогон 2 теста «звук + журнал» (PLAN.md п.55): DefaultConfig() флаг
       SaveConfig НЕ взводит - конфиг фактически никогда не сохранялся
       (сообщение выше лукавило), каждый старт шёл с "cfg not found" и
       CurrentAddrFile=0: журнал начинался заново СО СТИРАНИЕМ сектора
       0x402000 (история терялась). Взводим запрос - штатный
       Vector_RunFlashMemory() запишет конфиг в первое окно тишины.       */
    cmd_state.save_config = 1u;
  }

  /* Бренд прибора (MIRAX/BACS) из последней страницы внутренней flash -
     первой строкой, как Init_Build_Type() в Vector_Run_Pre_Init.      */
  Init_Build_Type();

  /*  (замечание автора п.4): указатели архива хранятся ОТДЕЛЬНО от конфига
     в странице-кольце SF_LOG_PTR и сохраняются после каждой записи журнала.
     При старте страница сканируется всегда (позиция следующей записи), а в
     конфиг cur/beg переносятся только если конфиг прочитался - аналог
     ReadCurrentAddrFile() в Vector_Run_Pre_Init (в else-ветке Avis он
     закомментирован).                                                      */
  (void)log_ptr_load(&Sns_Cfg_struct, cfg_ok);

  Sns_Cfg_struct.Working_data.working_hours = RTC_ReadTime();
  /* Часы перекрыты календарём - с этого момента сверка в receiver безопасна;
     сам receiver ещё спит на гейте sys_state.power (включится в конце Pre_Init,
     ниже) - стартовая гонка «старый wh из конфига -> календарь» закрыта
     состоянием прибора (PLAN п.59-60).                                    */

  /* Период архивных записей: Archiveinterval = (мин<<8)|сек (LOG_FORMAT.md
     §5; прежний «только младший байт» терял минуты). Событие "включение"
     ставится в КОНЦЕ Pre_Init (log_post) - чтобы снимок TURN_ON нёс живые
     показания батареи/сенсоров, а не нули до sensors_init().             */
  START_TIMER_RTC(TIMER_RTC_LOG,
                  log_archive_period_s(Sns_Cfg_struct.Config_archive.Archiveinterval));

  /* Биты включения модулей обмена. Конфиг уже прочитан выше, но биты TURN_ON_*
     в сохранённом State могут отсутствовать (первый пуск / сброс конфига),
     поэтому выставляем их по флагам сборки - иначе *_Run() ничего не делают
     (проверяют TEST_STATUS_COMMON_BIT). Позже источник - конфиг и команды BLE. */
#if CONFIG_GPS
  SET_STATUS_COMMON_BIT(ST_COMMON_BIT_TURN_ON_GPS);
#endif
#if CONFIG_LORA
  SET_STATUS_COMMON_BIT(ST_COMMON_BIT_TURN_ON_LORA);
#endif
#if CONFIG_BLE
  SET_STATUS_COMMON_BIT(ST_COMMON_BIT_TURN_ON_BLE);
#endif
#if CONFIG_G4
  SET_STATUS_COMMON_BIT(ST_COMMON_BIT_TURN_ON_GSM);
#endif

  /* Датчики I2C1 (BME280/LIS3DH/MAX17048) - на СТАРТЕ, до гейта power:
     монитор батареи (Battery_System) должен читать заряд и в выключенном
     приборе (блокировка включения при критическом заряде). Раньше sensors_init
     звался только при включении (Button_Run_Start).                        */
  sensors_init();

#if CONFIG_DISPLAY
  /* Основа меню: машина экранов + декодер жестов кнопок. Экраны/статусы
     определит автор - каркас уже считает кнопки и ходит по screen_t.        */
  Menu_Init();
#endif

  /* ЕДИНЫЙ модуль индикации (Alert_vector): реестр статусов (неподвижность,
     нет СИЗ/ГА/браслета, «ОСТОРОЖНО! ГАЗ!», «ВСЕМ НА ВЫХОД», сообщение
     сервера, ошибки прибора и батарея) + движок свет/звук/вибро. Alert_Init()
     сбрасывает ОБА: и статусы, и машину фаз (бывший Notify_Init удалён из
     Menu_Init). Конфиг к этому моменту прочитан, поэтому сразу применяется
     порог детектора движения (Immobility_Ths_mg). Дальше реестр крутит
     Alert_Tick() (100 мс) в measure_task_function, а движок -
     Alert_IndicationTick() (~10 мс) в lvgl_task_function.                    */
  /* Блокировка звука: в конфиге бит State мог «залипнуть» с прошлого
     выключения/обмена. Гасим все источники ДО запуска индикации, иначе
     первый же статус прозвучит в тишину.                                   */
  audio_sound_block_reset();

  Alert_Init();

#if (CONFIG_TYPE_LCD_TFT != 0) && VECTOR_LCD_USE_LVGL
  ui_lv_init();
#endif

  /* TODO: по образцу Vector_Run_Pre_Init():
     - включить питание/сброс модулей: LTE_EN, LTE_RESET, BLE_RESET, GNSS_RST;
     - инициализировать модули: Lora_Init(&Sns_Cfg_struct), Ble_Init(serial);
     - взвести статусы ST_COMMON (TURN_ON_BLE/LORA/GPS/GSM) из конфига.        */

  /* Событие "включение" в журнал - v2 (LOG_FORMAT.md §6): снимок в RAM-
     очередь В КОНЦЕ Pre_Init (датчики инициализированы - power-payload
     TURN_ON несёт настоящие battery_pct/mv). Во flash перенесёт штатный
     писатель Vector_RunFlashMemory() в первый же проход (~50 мс).        */
//  log_post(TYPE_TURN_ON);

  /* Конец предварительной инициализации: потоки (receiver; LVGL Task)
     допускаются в рабочие циклы - гейт DEVICE_TURNED_OFF_PRE_INIT снят.
     Порядок важен: сначала журнал/часы, потом состояние.
     Прибор ВЫКЛЮЧЕН (указание автора к SCREEN_START): включение - долгое
     нажатие Button1, его обрабатывает Button_Run_Start() (Menu_vector.c) из
     Vector_Run_Indication() при sys_state.power == DEVICE_TURNED_OFF - там же
     инициализируется ПАНЕЛЬ (LCD_Init; сам LVGL/UI создан выше, до потоков),
     звучит AlertSeq_PowerOn и взводится TIMER_RTC_WARM (TIME_RTC_START, 60 с).
     До конца прогрева sys_state.power = DEVICE_TURNED_ON_1 и экран SCREEN_START,
     по истечении Menu_Run() ставит DEVICE_TURNED_ON и SCREEN_MEASURE.
     Прежнее DEVICE_TURNED_ON здесь означало бы «включён без инициализации
     экрана»: LCD_Init() кроме Button_Run_Start не зовёт никто, а Menu_Draw()
     при LCD_Get_flag_init() == 0 выходит сразу - картинки бы не было.     */
#if 1
  sys_state.power = DEVICE_TURNED_OFF;
#else
  sys_state.power = DEVICE_TURNED_ON;
#if (CONFIG_TYPE_LCD_TFT != 0)
		if (LCD_Get_flag_init() == 0u){
			LCD_Init();
		}
#endif
#endif
}

/* Периодика прибора (1 с): измерения, затем модули обмена.
   Аналог Avis_Run_Measure(). КОНТЕКСТ: поток measure_task.                   */
void Vector_Run_Measure(void)
{
  /* TODO: измерения прибора - сенсоры/каналы, пределы и BumpTest, батарея,
     температура/влажность/давление (в Avis: PosChannel_board_init,
     BatChargeCount, Run_Measure, Avis_Run_Temp, lis3dh_update_all,
     Setting_system/LimitProcessing/BumpTest по каналам).
     Звук/индикация по статусам - только через API плеера: audio_play_now(idx),
     audio_set_loop(1), с учётом ST_COMMON_BIT_BLOCK_SOUND (PLAN.md раздел 4).*/

  /* Датчики: BME280 (T/H/P), LIS3DH (ускорение + 6D-ориентация), MAX17048
     (батарея). Значения уходят в Sns_Cfg_struct.Config_common и в
     sensors_status; ошибки шины - в ST_COMMON_BIT_ERR_*.                   */
  sensors_read();

  /* BLE/LoRa/LTE ВЫНЕСЕНЫ в свои потоки (ble_task/lora_task/lte_task; п.65 +
     решение автора «для Lte_Run тоже нужен свой поток») - здесь остался GPS;
     свой ритм каждый модуль держит внутри (RTC-таймеры TIMER_RTC_*).
     Счётчики TASK_MOD_* ведутся в потоках модулей.                          */
  mod_run_call(TASK_MOD_GPS);
  Gps_Run();
}

/* Журнал и конфигурация во внешней flash. Аналог Avis_RunFlashMemory().
   КОНТЕКСТ: поток measure_task, каждый проход (VECTOR_TASKS_MEASURE_DELAY_MS
   = 50 мс). Шина flash защищена мьютексом extstore (ext_mtx).

   ПИСАТЕЛЬ ЖУРНАЛА v2 (LOG_FORMAT.md §6 - RAM-очередь со снимком на момент
   события; прежний внешний гейт audio_is_busy() СНЯТ):
   - program (1-6 мс) разрешён ПОД ЗВУКОМ: 93-мс запас буфера дозагрузки
     плеера поглощает обращение к шине; сериализация - мьютекс extstore
     (try-lock: занято -> EXT_BUSY, записи ЖДУТ В ОЧЕРЕДИ, повтор через
     50 мс - порядок FIFO и время событий не страдают);
   - erase (40-100 мс) под звук не начинается: ext_erase_sector/cfg_save/
     log_ptr_save сами проверяют erase_allowed() и возвращают EXT_BUSY -
     пачка откладывается в окно тишины (пауза повтора плеера 1 с);
   - архивный тик обрабатывается КАЖДЫЙ проход (не gated звуком): набор
     SNAPSHOT+READINGS+PPE ставится в очередь в момент истечения таймера,
     якорь периода - событие, а не запись (log_archive_tick);
   - флаги конфига гасятся ТОЛЬКО после успеха; жёсткая ошибка (-1) гасит и
     считается в tasks_status.cnt_flash_errors (LOG_E - один раз внутри);
   - записи последовательные (sf_program/sf_sector_erase - опрос, без DMA):
     пока мы внутри, поток плеера либо спит до конца паузы, либо ждёт
     мьютекс (TX_INHERIT ускоряет владельца до приоритета звука).           */
void Vector_RunFlashMemory(void)
{
  tasks_status.cnt_flash_runs++;

#if CONFIG_SAVE_PARAM_LOG
  /* ЖУРНАЛ v2 (LOG_FORMAT.md §6): архивный тик -> RAM-очередь (снимок на
     момент события, набор SNAPSHOT+READINGS+PPE); очередь -> flash каждый
     проход. program разрешён ПОД ЗВУКОМ (мьютекс extstore, try-lock:
     EXT_BUSY -> записи ждут в очереди), erase сам ждёт окно тишины,
     LOG_PTR - один раз на пачку. Детали писателя - Config_save_read.c
     (log_archive_tick/log_flush); прежний однослотовый SaveEvent/TypeLogEvent
     и внешний гейт audio_is_busy() удалены (время записи больше не живёт
     сеткой окон - «то 5, то 6 секунд» между записями ушло).               */
  log_archive_tick(&Sns_Cfg_struct);
  (void)log_flush(&Sns_Cfg_struct);

  /* Сохранение конфигурации по запросу (решение автора, области sfmap.h):
     SaveConfig        - записать ТЕКУЩИЙ конфиг в РАБОЧУЮ область
                         SF_CONFIG_BASE (оттуда же загрузка при старте);
     SaveConfigDefault - записать ТЕКУЩИЙ конфиг в ЗАВОДСКУЮ область
                         SF_CONFIG_DEFAULT («что было с завода» для меню/COM;
                         с дефолтами первого пуска НЕ связана).              */
  if (cmd_state.save_config_default != 0u)
  {
    int rc;

    cmd_state.save_config_default = 0u;
    rc = save_param((uint8_t *)&Sns_Cfg_struct, (uint16_t)sizeof(SNS_CFG), SF_CONFIG_DEFAULT);
    if (rc == EXT_BUSY)
    {
      tasks_status.cnt_flash_defers++;
      if (cmd_state.save_config_default == 0u) { cmd_state.save_config_default = 1u; }  /* вернуть */
    }
    else if (rc == 0)
    {
      LOG_I(VLOG_M_SYS, "config: saved to factory area");
    }
    else
    {
      tasks_status.cnt_flash_errors++;
    }
  }
  else if (cmd_state.save_config != 0u)
  {
    int rc;

    cmd_state.save_config = 0u;
    rc = save_param((uint8_t *)&Sns_Cfg_struct, (uint16_t)sizeof(SNS_CFG), SF_CONFIG_BASE);
    if (rc == EXT_BUSY)
    {
      tasks_status.cnt_flash_defers++;
      if (cmd_state.save_config == 0u) { cmd_state.save_config = 1u; }   /* вернуть запрос */
    }
    else if (rc == 0)
    {
      LOG_I(VLOG_M_SYS, "config: saved");
    }
    else
    {
      tasks_status.cnt_flash_errors++;
    }
  }
  else if (cmd_state.load_config_default != 0u)
  {
    /* СБРОС К ЗАВОДСКИМ (подтверждено автором): заводской конфиг из
       области SF_CONFIG_DEFAULT читается в РАБОЧИЙ Sns_Cfg_struct. Область
       пуста/бита (заводские ещё не записывались, либо шина была занята -
       EXT_BUSY) -> рабочий конфиг НЕ изменяется (read_param/cfg_load буфер
       не трогают), в лог уходит предупреждение. CRC16 проверяется внутри
       read_param. В РАБОЧУЮ область сброс автоматически не сохраняется:
       чтобы закрепить его во flash, вызывающий дополнительно взводит
       SaveConfig. Чтение через flash: под звуком возможен EXT_BUSY (ветка
       больше НЕ за внешним гейтом) - запрос в этом случае не выполняется,
       повтор - из меню/COM.                                               */
	  cmd_state.load_config_default = 0u;
    if (read_param((uint8_t *)&Cfg_structdef_read, (uint16_t)sizeof(SNS_CFG),
                   SF_CONFIG_DEFAULT) != 0u)
    {
      /* Часы при сбросе СОХРАНЯЕМ (уточнение автора): время - это
         Working_data.working_hours (секунды, +1/с из Timer_Tick_1s),
         заводская область его затирать не должна. working_hours_offset -
         СМЕЩЕНИЕ (не часы), оно заменяется вместе с остальным конфигом.
         Потеря ≤1 с из-за гонки с RTC-ISR здесь допустима.
         Указатели КОЛЬЦА ЖУРНАЛА сохраняем по той же логике: журнал -
         история, а не настройка; заводские CurrentAddrFile/BegginAddrFile
         отмотали бы кольцо (вплоть до Beggin > Current и поломки инварианта
         стираний).                                                          */
      uint32_t wh  = Sns_Cfg_struct.Working_data.working_hours;
      uint32_t cur = Sns_Cfg_struct.Config_archive.CurrentAddrFile;
      uint32_t beg = Sns_Cfg_struct.Config_archive.BegginAddrFile;
      Sys_Cfg_Lock();     /* копирование структуры + биты State - атомарно
                             относительно других писателей конфига (п.65)  */
      Sns_Cfg_struct = Cfg_structdef_read;
      Sns_Cfg_struct.Working_data.working_hours     = wh;
      Sns_Cfg_struct.Config_archive.CurrentAddrFile = cur;
      Sns_Cfg_struct.Config_archive.BegginAddrFile  = beg;
      /* Как в Avis: закрепить сброс в рабочей области + режим обмена данными */
      SET_STATUS_COMMON_BIT(ST_COMMON_BIT_DATA_EXCHANGE);
      Sys_Cfg_Unlock();
      cmd_state.save_config = 1u;
      LOG_I(VLOG_M_SYS, "config: factory defaults restored (wh=%u s, log %u..%u kept)",
            wh, beg, cur);
    }
    else
    {
    	LOG_W(VLOG_M_SYS, "config: factory area empty/invalid - kept current");
    }
  }
#endif
}

/* ============================================================================
 *  МОНИТОР БАТАРЕИ (Measure Task, работает и при ВЫКЛЮЧЕННОМ приборе)
 *  Читает MAX17048 (I2C1 - владелец Measure Task) и ведёт биты низкого
 *  (BAT_LIM_1) и критического (BAT_LIM_2) заряда в Config_common.StateErr.
 *  Вызывается из Vector_Options_System() - ВНЕ гейта power, поэтому статус
 *  батареи актуален ВСЕГДА ("в прямом эфире"; ничего не сохраняем: после
 *  сброса StateErr в Menu_TurnOff биты восстановятся в пределах секунды).
 *  Гистерезис ALERT_BAT_HYST_MV - снятие выше порога на 50 мВ, иначе на
 *  границе статус дребезжал бы. Во время зарядки (ST_COMMON_BIT_BAT_CHARGE)
 *  биты не взводим: низкий заряд на зарядке - штатная ситуация.
 *  КОНТЕКСТ: поток Measure Task.                                            */
static uint8_t s_bat_low;
static uint8_t s_bat_crit;

void Battery_System(void)
{
#if CONFIG_MAX17048
  uint16_t mv;
  uint16_t lim1 = BAT_LIM_1;
  uint16_t lim2 = BAT_LIM_2;
  uint8_t  low;
  uint8_t  crit;
  uint8_t  charging = (uint8_t)((TEST_STATUS_COMMON_BIT(ST_COMMON_BIT_BAT_CHARGE) != 0u) ? 1u : 0u);

  /* Чтение топливного счётчика (I2C1). SENSORS_OK_MAX17048 ставит
     sensors_init() при старте (Vector_Run_Pre_Init) - монитор работает и в
     выключенном приборе.                                                   */
  if ((sensors_status.Sensors_ok & SENSORS_OK_MAX17048) != 0u)
  {
    sensors_status.battery_charge_percent = (uint16_t)max17048_cellPercent();
    sensors_status.battery_charge_volt    = (uint16_t)(max17048_cellVoltage());
    sensors_status.cnt_battery_reads++;
  }
  mv = sensors_status.battery_charge_volt;

  if ((mv == 0u) || (lim1 == 0u) || (lim2 == 0u) || (charging != 0u))
  {
    /* Нет данных (MAX17048 не ответил), нулевые пороги или идёт зарядка.    */
    low  = 0u;
    crit = 0u;
  }
  else
  {
    /* Сравнение в uint32_t: lim + гистерезис не переполняют uint16.        */
    crit = (s_bat_crit != 0u)
             ? (uint8_t)(((uint32_t)mv > ((uint32_t)lim2 + (uint32_t)ALERT_BAT_HYST_MV)) ? 0u : 1u)
             : (uint8_t)((mv <= lim2) ? 1u : 0u);
    low  = (s_bat_low != 0u)
             ? (uint8_t)(((uint32_t)mv > ((uint32_t)lim1 + (uint32_t)ALERT_BAT_HYST_MV)) ? 0u : 1u)
             : (uint8_t)((mv <= lim1) ? 1u : 0u);
  }

  if ((low != s_bat_low) || (crit != s_bat_crit))
  {
    LOG_W(VLOG_M_SYS, "battery: %u mV (lim1=%u lim2=%u) -> low=%u crit=%u",
          (uint32_t)mv, (uint32_t)lim1, (uint32_t)lim2,
          (uint32_t)low, (uint32_t)crit);
  }
  s_bat_low  = low;
  s_bat_crit = crit;

  /* Отражение в StateErr ИДЕМПОТЕНТНО (не только по переходу): Menu_TurnOff
     обнуляет StateErr, живой монитор восстановит бит в пределах секунды.
     RMW общего поля из нескольких потоков - под Sys_Cfg_Lock.
     CONFIG_BATTERY: ведение статусов критического/низкого заряда включается
     конфигурацией. При CONFIG_BATTERY == 0 выставление битов НЕ входит в
     сборку - вместо этого оба бита гасятся (монитор заряда их не ведёт).   */
#if CONFIG_BATTERY
  Sys_Cfg_Lock();
  if (crit != 0u) { SET_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_CRITICAL_BATTERY); }
  else            { CLEAR_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_CRITICAL_BATTERY); }
  if (low  != 0u) { SET_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_CRITICAL_LOW_BATTERY); }
  else            { CLEAR_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_CRITICAL_LOW_BATTERY); }
  Sys_Cfg_Unlock();
#else
  Sys_Cfg_Lock();
  CLEAR_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_CRITICAL_BATTERY);
  CLEAR_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_CRITICAL_LOW_BATTERY);
  Sys_Cfg_Unlock();
#endif
#endif
}

/* Сервисные действия: вызываются из потока измерений каждый проход (50 мс).
   Аналог Vector_Options_System(). КОНТЕКСТ: поток measure_task (перенесено из
   receiver_task решением автора).                                            */
void Vector_Options_System(void)
{
  Command_vector_ExecutePendingActions(); /* обработать командные регистры 0x0F00+ */
  fw_boot_complete();  /* Очистка флага APPLI после перезагрузки бутлоадера */

  /* Очищаем флаг обновления при старте приложения.
     Если флаг установлен - значит бутлоадер уже применил прошивку,
     и мы не должны снова уходить в бутлоадер. */
  if (fw_bkp_read() == BKP_FLAG_APPLY)
  {
    fw_bkp_clear();
  }

  /* Реализовано (автор): мягкая перезагрузка прошивки (sys_state.soft_reset
     + таймер TIMER_RTC_SOFT_RESET_PROGRAM -> событие TYPE_FW_UPDATE ->
     NVIC_SystemReset) и секундное обслуживание батареи (Battery_System,
     weak-заглушка) со сверкой часов с календарём RTC (RTC_ReadTime/WriteTime).
     - стирание внутренней flash по команде (FlashErase);
     - окончание режима обмена данными: очистить ST_COMMON_BIT_DATA_EXCHANGE
       и ST_COMMON_BIT_BLOCK_SOUND;
     save_event_type_2 ниже пишет во flash уже из потока Measure Task -
     правило «во flash пишет только Measure Task» соблюдается; «предсмертная»
     запись перед NVIC_SystemReset остаётся best-effort (EXT_BUSY -> короткий
     ретрай внутри).                                                          */
	if(sys_state.soft_reset){
		if(TEST_TIMER_RTC(TIMER_RTC_SOFT_RESET_PROGRAM)){
			RESET_TIMER_RTC(TIMER_RTC_SOFT_RESET_PROGRAM);
#if CONFIG_SAVE_PARAM_LOG
			save_event_type_2(&Sns_Cfg_struct, TYPE_FW_UPDATE);
#endif
//			Go_To_User_App();
			HAL_TIM_Base_Stop_IT(&htim3);
			fw_bkp_write(BKP_FLAG_APPLY);  /* Флаг для бутлоадера: применить прошивку */
			NVIC_SystemReset();
		}
	}
	//----------------------------------------------------------------------------
	/* Стирание бутлоадера выполняется ТОЛЬКО в Command_vector_ExecutePendingActions
	   (Measure Task) по флагу erase_req + target CV_TGT_BOOT: там есть проверка
	   boot_flash_allowed(), маппинг rc -> flash_status и единая точка входа.
	   Дубль здесь убран: он не проверял защиту области и молча глотал ошибку
	   через (void), а при слинковке с 0x08000000 пытался бы стирать сам себя. */
	if(timer.flag_start_work_bat_sys){
		timer.flag_start_work_bat_sys = 0;
		Battery_System();   /* монитор батареи: работает и при OFF (вне гейта power) */
		if(RTC_ReadTime() != Sns_Cfg_struct.Working_data.working_hours){
			RTC_WriteTime(Sns_Cfg_struct.Working_data.working_hours);
		}
	}
	//----------------------------------------------------------------------------

#if CONFIG_UART
	/* Окончание режима обмена по таймауту неактивности (30 сек).
	   Таймер перезапускается в USART3_IRQHandler при каждом принятом байте. */
	if(TEST_TIMER_RTC(TIMER_RTC_DATA_EXCHANGE_END)){
		RESET_TIMER_RTC(TIMER_RTC_DATA_EXCHANGE_END);
		CLEAR_STATUS_COMMON_BIT(ST_COMMON_BIT_DATA_EXCHANGE);
		/* Обмен закончился - снимаем блокировку звука целиком (ручную 0x0058
		   и кнопочную): автоматического источника больше нет, это страховка
		   от «залипшего» бита, если мастер не снял его сам. */
		audio_sound_block_reset();
		sys_state.process = SYS_PROC_IDLE;
	}

#endif
}

//==============================================================================
// Переход к bootloader программе
//void Go_To_User_App(void)
//{
//    uint32_t app_jump_address;
//#if CONFIG_SAVE_PARAM_LOG
//    ultra_deep_power_down_memory();                                             //вход в энергосберегающий режим микросхемы памяти
//#endif
//    __HAL_IRDA_DISABLE_IT(&USART_COM, IRDA_IT_RXNE);
//    __HAL_IRDA_DISABLE_IT(&USART_COM, IRDA_IT_ERR);
//    __HAL_RTC_WAKEUPTIMER_DISABLE(&hrtc);
//      HAL_ADC_Stop_DMA(&hadc1);
//    HAL_TIM_Base_Stop_IT(&htim1);
//    HAL_TIM_Base_Stop_IT(&htim2);
//
//    void(*GoToApp)(void);                                                       //объявляем пользовательский тип
//
//    __disable_irq();//запрещаем прерывания
//
//    app_jump_address = *( uint32_t*) (FLASH_ADDRESS_START_BOOTLOADER+4);                   // извлекаем адрес перехода из вектора Reset
//    GoToApp = (void (*)(void))app_jump_address;                                 // приводим его к пользовательскому типу
//    SCB->VTOR = FLASH_ADDRESS_START_BOOTLOADER;                                            // Изменяем адресс векторов прерывания
//    __set_CONTROL(0);
//      __set_MSP(*(__IO uint32_t*) FLASH_ADDRESS_START_BOOTLOADER);                         // устанавливаем SP приложения
//    GoToApp();		                                                            // запускаем приложение
//}

//===========================================================================================================================
// Функция инициализации батареи (вызывать при старте системы)
void Battery_Init(void)
{
#if (CONFIG_MAX17048)   /* было CONFIG_BME - опечатка: код внутри про MAX17048 */
    if (max17048_init()) {
        max17048_quickStart();

        // Конвертируем mV → V для MAX17048
        float minV = (float)BAT_MIN / 1000.0f;   // например, 3350 → 3.35
        float maxV = (float)BAT_MAX / 1000.0f;   // например, 4050 → 4.05

        // Ограничиваем диапазон до допустимого для чипа (2.5В – 5.0В)
        if (minV < 2.5f) minV = 2.5f;
        if (maxV > 5.0f) maxV = 5.0f;
        if (minV >= maxV) {
        	minV = 3.0f;
        	maxV = 4.2f;
        }

        max17048_setVoltageLimits(minV, maxV);
        // Ждём обновления данных после инициализации
//        DelayInt(200);
    }
#endif
}

/* ============================================================================
 *                          МОДУЛИ: ПРИЁМ (поток receiver_task)
 * Слабые (__attribute__((weak))) заглушки. Когда перенесёте реализацию в свой
 * файл модуля (Ble.c, Lte.c, Uart_Channel.c), сильное определение заменит
 * заглушку при линковке - править main_vector.c не придётся.
 * Внутри каждой заглулки тело закрыто #if CONFIG_* - стандартный паттерн_main.c:
 * модуль выключен конфигурацией, вызов остаётся, тело пустое.
 * ============================================================================ */

/* COM/терминал (UART4): разбор команд обмена данными. */
__attribute__((weak)) void command_message(void)
{
#if CONFIG_UART
  /* TODO: приём из InputBuffer[TYPE_USART] и разбор команд терминала.
     ВНИМАНИЕ: UART4 сейчас занят логом (VECTOR_LOG_UART 4), а эхо в
     UART4_IRQHandler пишет в TDR мимо vlog_bus_lock() - см. PLAN.md
     раздел 7, п.11. Либо перенесите лог на другой порт, либо разведите
     режимы (лог / обмен).                                                   */
#endif
}

/* BLE-модуль (USART3): weak-заглушка приёма. ВНИМАНИЕ: с подключённым
   Ble_vector.c (CONFIG_BLE=1) замещается ПУСТЫМ strong-символом - обмен с
   модулем синхронный внутри Ble_TransmitReceive (Measure Task), он и есть
   единственный читатель кольца TYPE_BLE (стандартный паттерн: Receiver Task BLE не
   обслуживает). Тело ниже - только на случай CONFIG_BLE=1 БЕЗ Ble_vector.c. */
__attribute__((weak)) void Ble_Receive(void)
{
#if CONFIG_BLE
  uint8_t b;

  /* TODO: if (TEST_STATUS_COMMON_BIT(ST_COMMON_BIT_TURN_ON_BLE)) { ... } */
  while (check_buffer(&InputBuffer[TYPE_BLE]) != 0u)
  {
    if (receive_buffer(&InputBuffer[TYPE_BLE], &b) == 0u)
    {
      break;                       /* кольцо опустело между проверкой и чтением */
    }
    tasks_status.mod[TASK_MOD_BLE].cnt_rx_bytes++;
    tasks_status.mod[TASK_MOD_BLE].last_receive_ms = VTICK_MS();

    /* TODO: парсинг - байт в машину состояний/кадр, затем статусы прибора и
       команды (Ble_Parsing). Конец кадра: IDLE-линия (UART_IT_IDLE) или пауза
       между байтами - PLAN.md раздел 5, этап 1.                             */
  }
#endif
}

/* LTE/GSM-модем: приём из кольца и парсинг AT-ответов. */
__attribute__((weak)) void Lte_Receive(void)
{
#if CONFIG_G4
  uint8_t b;

  /* TODO: if (TEST_STATUS_COMMON_BIT(ST_COMMON_BIT_TURN_ON_GSM)) { ... } */
  while (check_buffer(&InputBuffer[TYPE_LTE]) != 0u)
  {
    if (receive_buffer(&InputBuffer[TYPE_LTE], &b) == 0u)
    {
      break;
    }
    tasks_status.mod[TASK_MOD_LTE].cnt_rx_bytes++;
    tasks_status.mod[TASK_MOD_LTE].last_receive_ms = VTICK_MS();

    /* TODO: парсинг ответов модема (строки AT, URC) - своя машина состояний. */
  }
#endif
}

/* ============================================================================
 *                       МОДУЛИ: ОБМЕН (поток measure_task)
 * ============================================================================ */

/* BLE: инициализация, передача данных, сон. Аналог Ble_Run() в Avis_main.c. */
__attribute__((weak)) void Ble_Run(void)
{
#if CONFIG_BLE
  /* TODO: стандартная практика_main.c:
     if (TEST_STATUS_COMMON_BIT(ST_COMMON_BIT_TURN_ON_BLE)) {
       Ble_Init(serial) / Ble_MsdDataSet(&Sns_Cfg_struct) / Ble_MsdDataSleep()
       по таймерам TIMER_RTC_BLE_DATA_INIT / _SET / _SLEEP
     } else { Ble_DeInit(0); }
     ошибка модуля -> SET/CLEAR_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_ERR_BLE). */
#endif
}

/* LoRa S7678S: инициализация, периодическая передача, аварийный пакет, сон.
   Перенос Lora_Run() из Avis_main.c под драйвер этого проекта (Lora_S7678S.c:
   Lora_Init/Lora_DataSet/Lora_DeInit/Lora_IsTxBusy/get_state_*_lora).
   Ритм - секундные таймеры TIMER_RTC_LORA_DATA_*, период берётся из конфига
   (PeriodTimeLora: младший байт - обычный период, старший - аварийный, х10 с).
   Приём - Lora_Receive() в потоке receiver_task, НЕ здесь.
   КОНТЕКСТ: поток Measure Task.                                            */
__attribute__((weak)) void Lora_Run(void)
{
#if CONFIG_LORA
	if((sys_state.power != DEVICE_TURNED_OFF) || (Lora_system_msg_read() == 1))
	{
		/* ЕДИНСТВЕННЫЙ мост внешних данных в LoRa-модуль (решение автора,
		   PLAN п.63): раз в секунду обновить lora_in (время/батарея/периоды/
		   флаги/серийник/каналы AVIS) ПЕРЕД остальными вызовами модуля -
		   Init/DataSet/test_state_alarm читают только её.                   */
		Lora_UpdateInputData();

		/* В Avis здесь была проверка READ_PIN_OUT(WRLS_ON) - общего пина питания
		   радио на этой плате нет, поэтому её нет.                             */
		uint16_t time_data_set   = (uint16_t)((Sns_Cfg_struct.Config_lora.PeriodTimeLora & 0xFF) * 10);
		uint16_t time_data_set_a = (uint16_t)(((Sns_Cfg_struct.Config_lora.PeriodTimeLora >> 8) & 0xFF) * 10);

		if(TEST_STATUS_COMMON_BIT(ST_COMMON_BIT_TURN_ON_LORA)){
			if((get_state_init_flag_lora() == 0) && (!TEST_TIMER_RUN_RTC(TIMER_RTC_LORA_DATA_INIT)) && (!TEST_TIMER_RTC(TIMER_RTC_LORA_DATA_INIT))){
				START_TIMER_RTC(TIMER_RTC_LORA_DATA_INIT, TIME_RTC_LORA_DATA_INIT);
			}
			if(TEST_TIMER_RTC(TIMER_RTC_LORA_DATA_INIT)){
				RESET_TIMER_RTC(TIMER_RTC_LORA_DATA_INIT);
				Lora_Init(&Sns_Cfg_struct);
				START_TIMER_RTC(TIMER_RTC_LORA_DATA_SET, time_data_set);
			}
			/* аварийный статус - передать сразу, не дожидаясь периода */
			if(test_state_alarm_flag_lora(&Sns_Cfg_struct)){
				END_TIMER_RTC(TIMER_RTC_LORA_DATA_SET);
			}
			if(TEST_TIMER_RTC(TIMER_RTC_LORA_DATA_SET) && (!Lora_IsTxBusy())){
				RESET_TIMER_RTC(TIMER_RTC_LORA_DATA_SET);
				Lora_DataSet(&Sns_Cfg_struct);
				START_TIMER_RTC(TIMER_RTC_LORA_DATA_SLEEP, TIME_RTC_LORA_DATA_SLEEP);
				if(Lora_system_msg_read() == 1){
					START_TIMER_RTC(TIMER_RTC_LORA_DATA_SET, 10);   /* пакет выключения - быстрее */
				}
				else if(get_state_alarm_flag_lora() || get_state_repeat_flag_lora()){
					/* джиттер +-5 с, чтобы приборы в сети не сталкивались пакетами */
					int random = ((rand() % 10) - 5);
					START_TIMER_RTC(TIMER_RTC_LORA_DATA_SET, (uint16_t)(time_data_set_a + random));
				}
				else{
					START_TIMER_RTC(TIMER_RTC_LORA_DATA_SET, time_data_set);
				}
			}
			if(TEST_TIMER_RTC(TIMER_RTC_LORA_DATA_SLEEP)){
				RESET_TIMER_RTC(TIMER_RTC_LORA_DATA_SLEEP);
//				Lora_SystemSleep(time_data_set);   /* сон модуля между передачами - включить, когда понадобится */
			}
		}
		else{
			Lora_DeInit(0);
		}

		/* StateErr пишут несколько потоков (BLE/GPS/measure) - RMW под
		   блокировкой конфига (п.66); Sys_Cfg_Lock безопасна: до создания
		   мьютекса/до планировщика - no-op.                                */
		Sys_Cfg_Lock();
		if(get_state_err_lora()){
			SET_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_ERR_LORA);
		}
		else{
			CLEAR_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_ERR_LORA);
		}
		Sys_Cfg_Unlock();
	}
#endif
}

/* LTE/GSM-модем: регистрация в сети, передача данных. */
__attribute__((weak)) void Lte_Run(void)
{
#if CONFIG_G4
  /* TODO: AT-диалог модема (инициализация, регистрация, отправка), контроль
     пинов LTE_EN / LTE_RESET / LTE_STATUS / LTE_LED (main.h), статусы
     ST_COMMON_BIT_TURN_ON_GSM и ST_COMMON_BIT_ERR_GSM.                      */
#endif
}

/* GPS/GNSS: инициализация модуля, обновление навигационных систем, контроль
   ошибки приёма. Перенос Gps_Run() из Avis_main.c (секундные таймеры прибора).
   Приём NMEA - Gps_Receive() в потоке receiver_task, НЕ здесь.
   КОНТЕКСТ: поток Measure Task (внутри блокирующий обмен по UART).          */
__attribute__((weak)) void Gps_Run(void)
{
#if CONFIG_GPS
	// todo для теста SET_STATUS_COMMON_BIT(ST_COMMON_BIT_TURN_ON_GPS);
	SET_STATUS_COMMON_BIT(ST_COMMON_BIT_TURN_ON_GPS);
	if(VECTOR_DEVICE_IS_ON()){
		if(TEST_STATUS_COMMON_BIT(ST_COMMON_BIT_TURN_ON_GPS)){
			/* Питание/сброс GNSS: пины GNSS_MODE (PB4) и GNSS_RST (PB5) в кубе
			   есть, но полярность и длительность импульса по схеме не
			   подтверждены - пока не дёргаем. Как подтвердите, добавьте перед
			   Gps_Init(): SET_ON(GNSS_RST); DelayInt(10); SET_OFF(GNSS_RST);  */
			if((get_state_init_flag_gps() == 0) && (!TEST_TIMER_RUN_RTC(TIMER_RTC_GPS_DATA_INIT)) && (!TEST_TIMER_RTC(TIMER_RTC_GPS_DATA_INIT))){
				START_TIMER_RTC(TIMER_RTC_GPS_DATA_INIT, TIME_RTC_BLE_DATA_INIT);
			}
			if(TEST_TIMER_RTC(TIMER_RTC_GPS_DATA_INIT)){
				if(Gps_Init(&Sns_Cfg_struct) == 1){
					RESET_TIMER_RTC(TIMER_RTC_GPS_DATA_INIT);
				}
			}
			if(get_state_init_flag_gps() == 1){
				Gps_Init_Nav_Sys(&Sns_Cfg_struct);
			}
		}
		else{
			Gps_DeInit(0);
		}

		/* нет валидных кадров NMEA дольше 20 с - считает сам Gps.c;
		   StateErr RMW из потока receiver - под блокировкой (п.66)   */
		Sys_Cfg_Lock();
		if(get_state_err_gps()){
			SET_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_ERR_GPS);
		}
		else{
			CLEAR_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_ERR_GPS);
		}
		Sys_Cfg_Unlock();
	}
	else{
		Gps_DeInit(0);
	}
#endif
}

/* ============================================================================
 *                    ДАТЧИКИ I2C1: BME280 / LIS3DH / MAX17048
 * Логика поворота экрана: ACCEL_INT (PC11) -> lis3dh_irq_handler() ставит
 * только флаг -> sensors_read() в этом потоке читает INT1_SRC и определяет
 * ориентацию -> Vector_Run_Measure() зовёт TFT_Rotation(). I2C из ISR не
 * читается никогда.
 * ============================================================================ */

/* Поднять все включённые конфигурацией датчики. Результат - биты
   sensors_status.Sensors_ok, счётчик sensors_status.cnt_init_ok и лог.
   КОНТЕКСТ: поток Measure Task (из Vector_Run_Pre_Init).                     */
void sensors_init(void)
{
  sensors_status.Sensors_ok = 0u;
  sensors_status.cnt_init_ok = 0u;

#if CONFIG_BME
  /* BME280: адрес 0x76, normal mode, osr_t x8, фильтр 2 (bme280_init_com). */
  if (bme280_init_com() == 0)
  {
    sensors_status.Sensors_ok |= SENSORS_OK_BME;
    sensors_status.cnt_init_ok++;
    LOG_I(VLOG_M_SYS, "sensors: BME280 ok (I2C1 0x76)");
  }
  else
  {
    SET_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_ERR_STS4);
    LOG_E(VLOG_M_SYS, "sensors: BME280 FAIL (I2C1 0x76) - PB8/PB9, address");
  }
#endif

#if CONFIG_LIS3DH
  /* LIS3DH: WHO_AM_I, HR 12 бит, 100 Гц, +-4g, 6D-ориентация на INT1
     (lis3dh_init сам настраивает прерывание - LIS3DH_ENABLE_6D_INIT).        */
  if (lis3dh_init() == 0)
  {
    sensors_status.Sensors_ok |= SENSORS_OK_LIS3DH;
    sensors_status.cnt_init_ok++;
    LOG_I(VLOG_M_SYS, "sensors: LIS3DH ok (I2C1 0x19), 6D th=%u deg",
          (uint32_t)LIS3DH_6D_THRESHOLD_DEG);
  }
  else
  {
    LOG_E(VLOG_M_SYS, "sensors: LIS3DH FAIL (I2C1 0x19, WHO_AM_I != 0x33)");
  }
#endif

#if CONFIG_MAX17048
  if (max17048_init())
  {
    sensors_status.Sensors_ok |= SENSORS_OK_MAX17048;
    sensors_status.cnt_init_ok++;
    LOG_I(VLOG_M_SYS, "sensors: MAX17048 ok (I2C1 0x36)");
  }
  else
  {
    LOG_E(VLOG_M_SYS, "sensors: MAX17048 FAIL (I2C1 0x36)");
  }
#endif

  LOG_I(VLOG_M_SYS, "sensors: init done, alive mask=%u (%u of 3)",
        (uint32_t)sensors_status.Sensors_ok, sensors_status.cnt_init_ok);
}

/* Прочитать всё, что включено. ВСЕ измеренные данные (T/H/P, батарея, оси,
   ориентация/поворот, падение) -> sensors_status (решение автора:
   в SNS_CFG остаётся только то, что сохраняется в конфигурацию).
   КОНТЕКСТ: поток Measure Task (раз в секунду).                              */
void sensors_read(void)
{
  uint32_t t0 = VTICK_MS();

#if CONFIG_BME
  if ((sensors_status.Sensors_ok & SENSORS_OK_BME) != 0u)
  {
    /* 0 = данные обновлены (модуль сам пишет Temperature/Humidity/Pressure в
       sensors_status), 1 = измерение не готово, <0 = ошибка шины.       */
    if (bme280_measure() == 0)
    {
      sensors_status.cnt_bme_reads++;
      Sys_Cfg_Lock();   /* StateErr RMW из потока measure - под блокировкой (п.66) */
      CLEAR_STATUS_COMMON_ERR_BIT(ST_COMMON_BIT_ERR_STS4);
      Sys_Cfg_Unlock();
    }
  }
#endif

#if CONFIG_LIS3DH
  if ((sensors_status.Sensors_ok & SENSORS_OK_LIS3DH) != 0u)
  {
    float x = 0.0f, y = 0.0f, z = 0.0f;

    /* один вызов = чтение акселерометра (если готов) + разбор события 6D,
       пришедшего в ACCEL_INT (INT1_SRC читается только здесь)                */
    (void)lis3dh_update_all();

    if (lis3dh_get_cached_accel_g(&x, &y, &z))
    {
      /* Оси - runtime-данные: только в sensors_status (во flash не идут,
         в журнал попадают последним снимком через save_event).            */
      sensors_status.Accel_x = x;
      sensors_status.Accel_y = y;
      sensors_status.Accel_z = z;
      sensors_status.cnt_accel_reads++;
    }

    /* Падение (free-fall): событие копит драйвер (генератор INT2, латч),
       забираем раз в секунду здесь. fall_detected для потребителя снимает
       sensors_fall_event(); счётчик растёт с включения.                    */
    if (lis3dh_fall_event())
    {
      sensors_status.fall_detected = 1u;
      sensors_status.cnt_fall_events++;
      LOG_W(VLOG_M_SYS, "sensors: FALL detected (cnt=%u)",
            (uint32_t)sensors_status.cnt_fall_events);
    }

    sensors_status.Orientation = (uint8_t)lis3dh_get_orientation();  /* источник истины - sensors_status */

    /* Смена ориентации -> новый поворот экрана (0 или 2). Сам экран модуль не
       трогает: TFT_Rotation() зовёт Vector_Run_Measure().                    */
    if (lis3dh_orientation_changed())
    {
      uint8_t st = lis3dh_get_rotation_state();

      if (st != sensors_status.Screen_rotation)
      {
        sensors_status.Screen_rotation = st;   /* единственный владелец */
        sensors_status.cnt_rotation_events++;
        rotation_pending = 1u;
        LOG_I(VLOG_M_SYS, "sensors: orientation=%u -> rotation=%u",
              (uint32_t)sensors_status.Orientation, (uint32_t)st);
      }
    }
  }
#endif

  /* Батарея (MAX17048) читается в Battery_System() (Vector_Options_System):
     он работает и при выключенном приборе, поэтому вынесен из sensors_read. */

  sensors_status.last_read_ms = VTICK_MS();
  sensors_status.cnt_read_ms  = VTICK_ELAPSED_MS(t0);
}

/* Событие смены ориентации: 1 = надо применить новый поворот
   (sensors_status.Screen_rotation), флаг сбрасывается. КОНТЕКСТ: поток.      */
uint8_t sensors_rotation_changed(void)
{
  if (rotation_pending == 0u)
  {
    return 0u;
  }
  rotation_pending = 0u;
  return 1u;
}

/* Событие падения: 1 = с прошлой проверки было падение (sensors_status.
   fall_detected), флаг сбрасывается. КОНТЕКСТ: поток.                       */
uint8_t sensors_fall_event(void)
{
  if (sensors_status.fall_detected == 0u)
  {
    return 0u;
  }
  sensors_status.fall_detected = 0u;
  return 1u;
}

/* ============================================================================
 *                                  СЛУЖЕБНОЕ
 * ============================================================================ */

/* Реакция на серию ошибок BME280 (в Avis - Avis_Search_Temp_Start): зовётся из
   bme280_com.c, когда модуль не отвечает или 10 раз подряд не завершает
   измерение. Пока заглушка: фиксируем в логе и в счётчике; наполнение - когда
   появится процедура поиска/переинициализации температурного датчика.
   КОНТЕКСТ: поток Measure Task.                                            */
__attribute__((weak)) void Vector_Search_Temp_Start(uint16_t data)
{
  tasks_status.mod[TASK_MOD_SENSOR].cnt_errors++;
  LOG_W(VLOG_M_SYS, "bme280: error (%u) -> search temp (stub)", (uint32_t)data);
}

/* Короткое имя модуля для лога (только ASCII - требование vector_log.h).
   КОНТЕКСТ: любой. Возвращает статическую строку, не освобождать.            */
const char *task_module_name(task_module_t mod)
{
  switch (mod)
  {
    case TASK_MOD_COM:    return "com";
    case TASK_MOD_LORA:   return "lora";
    case TASK_MOD_BLE:    return "ble";
    case TASK_MOD_LTE:    return "lte";
    case TASK_MOD_GPS:    return "gps";
    case TASK_MOD_SENSOR: return "sensor";   /* BME/LIS3DH/MAX17048  */
    default:              return "?";
  }
}

/* Создать потоки прибора: receiver/measure/LVGL - ВСЕГДА; потоки модулей
   обмена - только при включённых CONFIG_* (решение автора: «в vector_tasks_init
   запускай потоки в зависимости от CONFIG_BLE / CONFIG_G4 / CONFIG_LORA»;
   NB-IoT добавится аналогично). Выключенный модуль не тратит RAM на стек
   и не создаёт поток. LVGL Task перенесён сюда из app_azure_rtos.c (вопрос
   автора п.1): tx_application_define теперь только зовёт инициализации
   модулей, все потоки создаются единообразно - в своих init-функциях
   (audio_init, vector_tasks_init).
   КОНТЕКСТ: tx_application_define() (стек MSP, планировщик ещё не запущен) -
   как audio_init(): TX_AUTO_START означает, что потоки реально побегут после
   tx_kernel_enter().                                                         */
void vector_tasks_init(void)
{
  /* Мьютекс конфигурации - ДО потоков (Sys_Cfg_Lock/Unlock, п.65). */
  if (tx_mutex_create(&cfg_mtx, "cfg", TX_NO_INHERIT) == TX_SUCCESS)
  {
    cfg_mtx_ok = 1u;
  }
  else
  {
    LOG_E(VLOG_M_TASKS, "cfg mutex create FAIL");
  }

#if CONFIG_BLE
  if (tx_thread_create(&ble_task_handler, "BLE Task", ble_task_function, 0,
                       ble_task_stack, (ULONG)VECTOR_TASKS_BLE_STACK,
                       (UINT)VECTOR_TASKS_BLE_PRIORITY,
                       (UINT)VECTOR_TASKS_BLE_PRIORITY,
                       TX_NO_TIME_SLICE, TX_AUTO_START) != TX_SUCCESS)
  {
    LOG_E(VLOG_M_TASKS, "ble task create FAIL (stack=%u prio=%u)",
          (uint32_t)VECTOR_TASKS_BLE_STACK, (uint32_t)VECTOR_TASKS_BLE_PRIORITY);
  }
#endif /* CONFIG_BLE */

#if CONFIG_LORA
  if (tx_thread_create(&lora_task_handler, "LoRa Task", lora_task_function, 0,
                       lora_task_stack, (ULONG)VECTOR_TASKS_LORA_STACK,
                       (UINT)VECTOR_TASKS_LORA_PRIORITY,
                       (UINT)VECTOR_TASKS_LORA_PRIORITY,
                       TX_NO_TIME_SLICE, TX_AUTO_START) != TX_SUCCESS)
  {
    LOG_E(VLOG_M_TASKS, "lora task create FAIL (stack=%u prio=%u)",
          (uint32_t)VECTOR_TASKS_LORA_STACK, (uint32_t)VECTOR_TASKS_LORA_PRIORITY);
  }
#endif /* CONFIG_LORA */

#if CONFIG_G4
  if (tx_thread_create(&lte_task_handler, "LTE Task", lte_task_function, 0,
                       lte_task_stack, (ULONG)VECTOR_TASKS_LTE_STACK,
                       (UINT)VECTOR_TASKS_LTE_PRIORITY,
                       (UINT)VECTOR_TASKS_LTE_PRIORITY,
                       TX_NO_TIME_SLICE, TX_AUTO_START) != TX_SUCCESS)
  {
    LOG_E(VLOG_M_TASKS, "lte task create FAIL (stack=%u prio=%u)",
          (uint32_t)VECTOR_TASKS_LTE_STACK, (uint32_t)VECTOR_TASKS_LTE_PRIORITY);
  }
#endif /* CONFIG_G4 */

  if (tx_thread_create(&receiver_task_handler, "Receiver Task", receiver_task_function, 0,
                       receiver_task_stack, (ULONG)VECTOR_TASKS_RECEIVER_STACK,
                       (UINT)VECTOR_TASKS_RECEIVER_PRIORITY,
                       (UINT)VECTOR_TASKS_RECEIVER_PRIORITY,
                       TX_NO_TIME_SLICE, TX_AUTO_START) != TX_SUCCESS)
  {
    LOG_E(VLOG_M_TASKS, "receiver task create FAIL (stack=%u prio=%u)",
          (uint32_t)VECTOR_TASKS_RECEIVER_STACK, (uint32_t)VECTOR_TASKS_RECEIVER_PRIORITY);
  }

  if (tx_thread_create(&measure_task_handler, "Measure Task", measure_task_function, 0,
                       measure_task_stack, (ULONG)VECTOR_TASKS_MEASURE_STACK,
                       (UINT)VECTOR_TASKS_MEASURE_PRIORITY,
                       (UINT)VECTOR_TASKS_MEASURE_PRIORITY,
                       TX_NO_TIME_SLICE, TX_AUTO_START) != TX_SUCCESS)
  {
    LOG_E(VLOG_M_TASKS, "measure task create FAIL (stack=%u prio=%u)",
          (uint32_t)VECTOR_TASKS_MEASURE_STACK, (uint32_t)VECTOR_TASKS_MEASURE_PRIORITY);
  }

  /* LVGL Task (дисплей/индикация): создан ЗДЕСЬ, а не в tx_application_define
     (вопрос автора п.1 - единообразно с остальными потоками прибора). */
  if (tx_thread_create(&lvgl_task_handler, "LVGL Task", lvgl_task_function, 0,
                       lvgl_task_stack, (ULONG)VECTOR_TASKS_LVGL_STACK,
                       (UINT)VECTOR_TASKS_LVGL_PRIORITY,
                       (UINT)VECTOR_TASKS_LVGL_PRIORITY,
                       TX_NO_TIME_SLICE, TX_AUTO_START) != TX_SUCCESS)
  {
    LOG_E(VLOG_M_TASKS, "lvgl task create FAIL (stack=%u prio=%u)",
          (uint32_t)VECTOR_TASKS_LVGL_STACK, (uint32_t)VECTOR_TASKS_LVGL_PRIORITY);
  }

  /* Приоритет/стек базовых потоков + какие модульные потоки включены. */
  LOG_I(VLOG_M_TASKS, "tasks init: rcv(%u/%u) meas(%u/%u) lvgl(%u/%u) ble=%u lora=%u lte=%u",
        (uint32_t)VECTOR_TASKS_RECEIVER_PRIORITY, (uint32_t)VECTOR_TASKS_RECEIVER_STACK,
        (uint32_t)VECTOR_TASKS_MEASURE_PRIORITY, (uint32_t)VECTOR_TASKS_MEASURE_STACK,
        (uint32_t)VECTOR_TASKS_LVGL_PRIORITY, (uint32_t)VECTOR_TASKS_LVGL_STACK,
        (uint32_t)CONFIG_BLE, (uint32_t)CONFIG_LORA, (uint32_t)CONFIG_G4);
}

#endif /* VECTOR_TASKS_ENABLE */
