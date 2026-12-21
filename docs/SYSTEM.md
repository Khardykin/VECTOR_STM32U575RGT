# Система: карта кода, контексты, время, CubeMX

Короткий ответ на вопрос «где что делается» и «что настраивается в CubeMX».
Про звук (управление, образ, сборка, диагностика) — `AUDIO.md`, про запись
всего программатором — `FLASHING.md`, история правок — `archive/`.

---

## 1. Два слоя кода

| Слой | Файлы | Кто правит |
|---|---|---|
| **CubeMX-генерация** | `Core/Src/{main,gpio,spi,sai,gpdma,usart,i2c,tim,stm32u5xx_it}.c`, `AZURE_RTOS/App/app_azure_rtos.c` | куб; руками — **только** внутри `/* USER CODE BEGIN … */`, иначе потеряется при перегенерации |
| **VectorLib (наш код)** | `Core/VectorLib/**` | мы, свободно |

Правило проекта: **всю конфигурацию периферии делает CubeMX** (пины,
тактирование, DMA, NVIC, режимы UART/SPI/SAI, таймеры). VectorLib не
конфигурирует периферию — только пользуется ей.

`Core/VectorLib`:

```
Inc/vector_config.h        ВСЕ переключатели проекта (тест/рабочее, DMA, подтяжка кнопок,
                           политика мьютекса flash VECTOR_EXT_LOCK_*)
Inc/config_device.h        сборочная конфигурация прибора: маски CONFIG_* (UART/LORA/BLE/
                           G4/G2/GPS/BME/LIS3DH/MAX17048/LCD/SAVE_PARAM_LOG), DEVICE_NUMBER,
                           FIRMWARE_VERSION, MIRAX_BACS_BUILD
Inc/shared_types.h         общие типы автора: ID таймеров TIMER_*/TIMER_RTC_* и длительности
                           TIME_RTC_*, DOWN_TIMER[_RTC] и volatile-экземпляры, SNS_CFG
                           (конфиг прибора, хранится во внешней flash), SNS_Dev_Type/
                           SNS_DevChan_Type (резерв под каналы измерения), DEVICE_TURNED,
                           COUNT_CHAN (10), пороги батареи/LED
Inc/shared_macros.h        агрегатор макросов для перенесённого кода (main.h + статусы + время):
                           маски ошибок, SET/TEST/RESET_STATUS_COMMON_BIT, таймеры START/TEST/
                           RESET/END_TIMER[_RTC]
Inc/main_vector.h          агрегатор приложения: CubeMX-периферия, config_device/vector_config,
                           модули, API датчиков (sensors_init/read, sensors_status), extern
                           экземпляров прибора (Sns_Cfg_struct и др.), карта внутренней flash
Audio/Inc, Audio/Src
  spiflash.[ch]            драйвер MX25R6435F: команды, чтение (опрос/DMA), запись, стирание
  sfmap.h                  КАРТА внешней flash: SOUNDS/CONFIG/CONFIG_DEFAULT/LOG/LOG_PTR
                           + compile-time assert границ
  extstore.[ch]            мьютекс шины (bounded-ожидание, TX_INHERIT) + конфиг (2 страницы:
                           рабочая 0x400000 / заводская 0x401000) + кольцевой журнал (0x402000, 2 МБ)
                           + страница-кольцо указателей архива LOG_PTR (0x602000)
                           + ретраи чтения
  audio_player.[ch]        ПЛЕЕР: поток, очередь команд, повтор звука, громкость, стриминг в SAI-DMA
  audio_image.h            формат образа sounds.bin: заголовок SNDI, таблица записей,
                           AUDIO_IMG_BASE_ADDR
  audio_ids.h              индексы звуков SND_* (генерирует tools/pack_sounds.py)
  audio_beep.[ch]          аварийный писк (const PCM 44.1 кГц во внутренней flash)
Src/main_vector.c          ПОТОКИ ПРИБОРА: receiver_task (приём/парсинг UART), measure_task
                           (+ Vector_Options_System), потоки модулей ble/lora/lte_task
                           (создаются только при CONFIG_BLE/CONFIG_LORA/CONFIG_G4),
                           Vector_Run_Measure/Pre_Init, датчики I2C1 (sensors_init/read), SNS_CFG
Src/Config_save_read.c     конфиг и КОЛЬЦЕВОЙ журнал: save_param/read_param
Inc/Config_save_read.h       с адресом области (sfmap.h), save_event (слот 64 Б + СОХРАНЕНИЕ
                           указателей архива отдельной страницей-кольцом SF_LOG_PTR, log_ptr_save/log_ptr_load, запись 16 Б {seq,cur,beg,crc16,pad}),
                           log_read(ptr), log_find_by_time(диапазон), DefaultConfig, флаги
                           SaveConfig/SaveConfigDefault/ReadConfigDefault/SaveEvent/TypeLogEvent,
                           Init_Build_Type/current_build_type (бренд)
Src/Gps.c                  GPS/GNSS: NMEA GGA/GSV по спеке - ОБЩЕЕ для чипов LOCOSYS
                           (1 Гц) и Allystar (период 10 с), GLL - резервный источник
                           (если в кадре нет GGA); фикс = качество GGA + спутники >= 4,
                           «нет координат» = ПУСТЫЕ поля, а не нули; все выходы - одна
                           структура gps_nav (Gps.h): данные в систему/LoRa раз в ~10 с
                           ЕДИНЫМ ритмом и с фиксом, и без (нули + navigation=0);
                           сигнал signal_db_hz - среднее 4 лучших C/No за кадр, 0 без
                           фикса; нет ВАЛИДНЫХ секунд (окно свежести: LOCOSYS 3.5 с,
                           Allystar 20 с) или модуль выключен - выходы строго ноль и
                           (0,0,0) в LoRa тем же ритмом; самолечение: 40 с без валидных
                           данных -> повторный детект+конфиг без перезагрузки MCU;
                           снимок кадра под TX_DISABLE; автоопределение чипа
                           (валидация заголовка $G/$LS, окно 11 с)
Src/Lora_S7678S.c          LoRa S7678S: AT-драйвер, машина состояний, payload uplink/downlink
Inc/Lora_S7678S.h            ПРОТОКОЛ v4 (docs/Mirax-Lora-protocol-v4.md): контейнерные
                           блоки трекера (Battery/GPS/Environment/Motion/PPE/BLEBeacons/
                           EventLog/GPSHistory/ControlLora16/ConfigAck/MsgAck) + секции
                           под-устройств (AVIS = SUB_TYPE_GAS из Connected_device/Ble_telemetry);
                           TYPE_STATIC v4 (Radio/СИЗ/sub_descr), downlink +Message (CP1251 ->
                           Lora_Message для дисплея)
                           (CONFIG_LORA = 0 - порт не подключён: PLAN.md п.25/27)
Src/buffer.c               кольца приёма InputBuffer[TYPE_*]: строгий SPSC (ISR пишет end,
Inc/buffer.h                 Receiver Task пишет begin), transmit_buffer по типу порта
Src/Ble_vector.c           BLE: мастерская сторона модуля MK01 (CONFIG_BLE) - протокол
Inc/Ble_vector.h             модуля 2.42-noname (docs/BLE_MODUL_UART_PROTOCOL.md,
                            docs/BLE_MODUL_PROTOCOL.md; логика библиотеки -
                            docs/BLE_MODULE_LOGIC.md): Ble_Init (WAKE->AT->списки
                            GASMAC/PULSEMAC/PPEMAC/NID CLEAR+ADD->условный опрос),
                            Ble_TransmitReceive (4 попытки, OK/ERROR, 3 серии ->
                            flag_err), Ble_MsdDataGet - условный опрос: SCAN?
                            (маяки+СИЗ, если введён NID или MAC СИЗ), PULSEDATA
                            (браслет), GASDATA (ГА) -> Connected_device +
                            Ble_telemetry (shared_types.h, вне CONFIG_* - читает
                            LoRa v4; TTL); статусы комплекта: expected_mask /
                            mac_missing / mac_not_cfg (Ble_GetMacNotCfgMask);
                            кольцо TYPE_BLE читает только Ble_TransmitReceive
                            (публичный Ble_Receive пустой); состояние - ble_status
Src/Menu_vector.c          ОСНОВА меню (CONFIG_DISPLAY): машина экранов screen_t +
Inc/Menu_vector.h            декодер жестов кнопок (SHORT/LONG/DOUBLE/SHORT_LONG/FAKE - логика
                           Menu_vector_2), ПОСТОЯННЫЙ приоритет B1>B2>B3, авто-возврат
                           TIMER_RTC_MAIN_RESET, dirty_data -> SaveConfig; отрисовка - weak
                           Menu_Draw() (подставит LVGL-порт; хука входа на экран нет - );
                           Vector_Run_Indication() - аналог Avis_Run_Indication (поток LVGL)
Src/lis3dh.c               акселерометр LIS3DH: 6D-ориентация, кэш ускорений, ACCEL_INT
Src/bme280_com.c           BME280: T/H/P (обёртка над Src/BME280/bme280.c от Bosch)
Src/MAX17048.c             топливный счётчик MAX17048 (I2C): SOC, VCELL, ALRT
Src/BME280/, Src/Lis3dh_reg/  вендорские драйверы (тела закрыты CONFIG_BME / CONFIG_LIS3DH)
Src/TFT/LCD_platform.[ch]  ДРАЙВЕР ПАНЕЛИ: SPI2 + GPDMA1 Ch8 (HAL), LCD_writeBulk/flush;
                           реально компилируется ранее (до того тело выпадало:
                           guard не видел CONFIG_TYPE_LCD_TFT без config_device.h)
Src/TFT/TFT.[ch]           инициализация ST7789P3 172x320, окно, поворот, TFT_FlushBuffer
Src/TFT/TFT_indicator.[ch] индикация прибора из Avis - ВЫКЛЮЧЕНА (CONFIG_TYPE_LCD_TFT == 2), ждёт переноса
Common/Src/vector_macros.c Delay/DelayInt/GetTick/Search_text + Uart_SetBaudrate
                           + общие hex-хелперы Vector_IsHexChar/Vector_HexToByte/
                           Vector_HexStringToBytes (разбор hex-ответов BLE и LoRa)
                           + платформенный слой SAI Sai_StartDMA/StopDMA/
                           GetClockFreq/GetErrorCode/GetMckdiv/DmaIsCircular и
                           колбэки HAL_SAI_Tx*/ErrorCallback -> хуки Audio_Out_On*
                           (audio_player HAL не зовёт - кроссплатформенность)
Inc/vector_macros.h        макросы и хелперы проекта: TIME_DEL_1, TIME_OUT_LORA,
                           VECTOR_DEVICE_IS_ON (статусы - в shared_macros.h)
Common/Src/vector_log.c    консольный лог: ITM/SWO и/или UART (выключается макросом)
Inc/vector_log.h           API лога: LOG_D/I/W/E, фильтры уровня/модулей (vector_config.h)
Inc/vector_tick.h          время ПОТОКОВ (сон, таймауты модулей) - тик ThreadX
Src/main_vector.c          ТАКТЫ ПРИБОРА: timer/countdown_time/countdown_time_rtc,
                           Timer_Tick_1ms() (TIM3) и Timer_Tick_1s() (RTC wakeup),
                           а также Vector_Run_Board_Init() (всё, что делается в
                           main() до RTOS: SRAM4, заморозка TIM6, усилитель,
                           проба flash, selftest) - бывшие vector_board.[ch]
Inc/vector_tasks.h         API потоков: vector_tasks_init, Vector_Run_*, структура tasks_status
Inc/Gps.h                  API GPS-модуля (включён: CONFIG_GPS 1, USART1)
Test/  audio_demo.[ch]     ТЕСТ: кнопки PB1/PB2/PB3 как пульт плеера
```

`Tools/ExtLoader_MX25R64/` — отдельный мини-проект: external loader для
STM32CubeProgrammer (запись `sounds.bin` во внешнюю flash через ST-LINK,
см. `FLASHING.md`). В прошивку MCU он не линкуется.

`Drivers/ui_Vector/` (в git ранее, `.gitignore`: `/Drivers/*` + `!/Drivers/ui_Vector/`) —
экспорт SquareLine Studio 1.6.0 под LVGL 9.2.2: `ui.[ch]` (ui_init, экраны
Start/HeadMain), `ui_events.h`, `ui_helpers.*`, темы (`ui_themes.*`,
`ui_theme_manager.*`), `screens/`, `fonts/` (number11/16/18/36), `images/`,
`components/`; компилируется как обычные исходники (source path `Drivers`,
исключения только для lvgl/tests|examples|demos), include path
`../Drivers/ui_Vector` в `.cproject`. Сам LVGL (`Drivers/lvgl`) и `lv_conf.h` —
из пака CubeMX, в git их нет (PLAN.md п.30). Переводы — `Core/ui/lv_i18n`
(генерация `Core/update_lang.bat` из `Core/translations/*.yml`).

Удалено и больше не существует: `vector_sys.[ch]` (приборы времени),
`audio_factory.[ch]` + `audio_factory_image.c` (образ в прошивке и заводская
запись при старте). Внешнюю flash прошивка **не программирует никогда**.

---

## 2. Контексты: инициализация / поток / прерывание

Это главное, что нужно держать в голове. Одно и то же имя функции может означать
разные правила (что можно вызывать, можно ли блокироваться).

### 2.1 До планировщика (стек MSP, RTOS ещё не запущен)

```
main()
 ├─ MX_GPIO_Init()          пины + NVIC EXTI1..3
 ├─ MX_GPDMA1_Init()        такт GPDMA1 + NVIC каналов 9/10/11
 ├─ MX_SAI1_Init()          SAI1_Block_A: I2S, 44.1 кГц, моно, 16 бит, master TX
 ├─ MX_SPI1_Init()          SPI1 master 20 МГц + привязка GPDMA ch9/ch10 (USER CODE: 8 бит, /8)
 ├─ MX_ICACHE_Init()        ICache (DCache на U5 нет — когерентность DMA не нужна)
 ├─ Vector_Run_Board_Init():
 │    ├─ DBG_TIM6_STOP      (VECTOR_DBG_FREEZE_TICK) тайм-база HAL стоит под halt'ом отладчика
 │    ├─ SD_MODE = 1, 5 мс включить оконечный усилитель (страховка до настройки в кубе)
 │    ├─ sf_probe()         JEDEC ID + статус внешней flash -> sf_jedec / sf_probe_rc
 │    └─ audio_selftest() x VECTOR_AUDIO_SELFTEST (по умолчанию 0)
 └─ MX_ThreadX_Init() -> tx_kernel_enter() -> tx_application_define()
      ├─ vlog_init()        консольный лог
      ├─ ext_init()         мьютекс шины, sf_dma_init(), сканирование журнала
      ├─ audio_init()       семафор ap_wake, очередь ap_queue, поток "Audio Player",
      │                     load_image()  <-- чтение таблицы образа из внешней flash
      └─ vector_tasks_init() потоки "Receiver Task" (приём/парсинг UART),
                            "Measure Task" (периодика прибора) и "LVGL Task"
                            (дисплей/индикация; перенесён сюда из
                            tx_application_define - создание потоков
                            единообразно, main_vector.c); потоки модулей
                            "BLE Task"/"LoRa Task"/"LTE Task" - только при
                            CONFIG_BLE/CONFIG_LORA/CONFIG_G4
```

Здесь **нельзя** блокироваться на RTOS-объектах и нельзя спать: `sf_read()` сам
определяет, что планировщик не запущен (`tx_thread_identify() == NULL`), и идёт
опросом, а не DMA. Времени до планировщика тоже нет (тик RTOS ещё не идёт) —
ожидания ограничены числом проходов цикла (`wait_busy()`, guard в selftest).

### 2.2 Потоки

| Поток | Приоритет | Стек | Что делает |
|---|---|---|---|
| `Audio Player` (`ap_thread_entry`) | 10 | 4096 | **единственный владелец** SAI/DMA и `ap_buf[]`: ждёт `ap_wake` (heartbeat или будильник паузы повтора), разбирает команды, дозагружает половины стрим-буфера, запускает DMA, повторяет последний звук по кругу |
| `Receiver Task` (`receiver_task_function`) | 12 | 2048 | приём/парсинг колец `InputBuffer[TYPE_USART/TYPE_LORA/TYPE_LTE/TYPE_SENSOR]` (GPS — исключение: байты из ISR идут прямо в `Gps_Data_Verification()`, а `Gps_Receive()` разбирает внутренний буфер `Gps.c`): `command_message()`, `Lora_Receive()` (CONFIG_LORA; AT-обмену `Lora_TransmitReceive` не мешает — до инициализации модуля гейт `get_state_init_flag_lora()`, в работе — `TimeFlagRX` 50 мс тишины), `Lte_Receive()` (CONFIG_G4), `Gps_Receive()`, `Uart_Channel_Receive()`; кольцо `TYPE_BLE` читает только `Ble_TransmitReceive` (BLE Task); пауза `VECTOR_TASKS_RECEIVER_DELAY_MS` |
| `BLE Task` (`ble_task_function`, только CONFIG_BLE) | 11 | 2048 | цикл AT «запрос-ответ» с модулем MK01: `Ble_Run()` (ритм 5 мс: INIT-таймер, условный опрос `SCAN?`/`PULSEDATA`/`GASDATA` по периоду `Config_ble.poll_period_s`, мосты входа/выхода) + `Ble_Receive()` (заглушка — кольцо `TYPE_BLE` читает `Ble_TransmitReceive`); пауза `VECTOR_TASKS_BLE_DELAY_MS` |
| `LoRa Task` (`lora_task_function`, только CONFIG_LORA) | 12 | 2048 | `Lora_Run()`: мост `Lora_UpdateInputData()`, ритм `TIMER_RTC_LORA_DATA_*`, сборка/передача пакетов; приём `Lora_Receive()` — в Receiver Task; пауза `VECTOR_TASKS_LORA_DELAY_MS` |
| `LTE Task` (`lte_task_function`, только CONFIG_G4) | 12 | 2048 | `Lte_Run()`: AT-диалог модема (регистрация, передача; пока weak-заглушка TODO); приём `Lte_Receive()` — в Receiver Task; NB-IoT получит такой же слот; пауза `VECTOR_TASKS_LTE_DELAY_MS` |
| `Measure Task` (`measure_task_function`) | 13 | 4096 | `Vector_Run_Pre_Init()` один раз (`sensors_init()`, биты включения модулей), затем по флагу `timer.flag_1s` (такт 1 с от TIM3): `Vector_Run_Measure()` → `sensors_read()` (BME280/LIS3DH/MAX17048), поворот экрана по 6D-ориентации, `Gps_Run()` (BLE/LoRa/LTE Run — в своих потоках); `Vector_RunFlashMemory()` каждый проход — журнал/конфиг во внешнюю flash только в «окно тишины» (пока звучит звук, флаги живут до следующего прохода); `Vector_Options_System()` каждый проход — сервис (soft reset, батарея/сверка часов раз в секунду; перенесено из Receiver Task); меню здесь БОЛЬШЕ НЕ живёт (переехало в LVGL Task) |
| `LVGL Task` | 15 | 4096 | ПОТОК ИНДИКАЦИИ (аналог `indication_task_function` Avis): ждёт `cnt_pre_init`, затем по `timer.flag_100ms` (100 мс) — `Vector_Run_Indication()` (switch `sys_state.power` → `Menu_Run()`: жесты кнопок, навигация, авто-возврат, отрисовка), при `TFT_Initialized==1` — `lv_timer_handler()`; цикл 10 мс. Стек поднять до 8–16 КБ при подключении LVGL (PLAN п.48е) |

Мёртвый поток `Audio Task` и семафор `audio_done_sem` удалены: звуком владеет
только `Audio Player`. Потоки прибора создаёт `vector_tasks_init()` (файл
`Core/VectorLib/Src/main_vector.c`, выключатель `VECTOR_TASKS_ENABLE`) — структура
повторяет `Avis_main.c` с другого прибора: приём и парсинг в одном потоке,
периодика и обмен модулей в другом. Заглушки модулей объявлены `weak`,
поэтому ваша реализация в файле модуля заменит их без правки `main_vector.c`.

### 2.3 Прерывания

| IRQ | Что в нём | Можно ли звать ThreadX |
|---|---|---|
| `EXTI1/2/3` | `audio_demo_key_handler` → `audio_play_now/stop/set_volume` → очередь + `tx_semaphore_put(ap_wake)` | да |
| `GPDMA1_Channel11` | DMA звука SAI1_A → `HAL_SAI_TxHalfCplt/TxCpltCallback` (vector_macros.c) → хуки `Audio_Out_OnHalfBlock/OnBlockDone` (audio_player.c) → счётчик выданных сэмплов, флаг «половина освободилась», `tx_semaphore_put(ap_wake)` | да |
| `GPDMA1_Channel10` + `SPI1` | DMA приёма SPI1 → ЕOT → `HAL_SPI_RxCpltCallback` → `tx_semaphore_put(sf_dma_sem)` | да |
| `UART4` / `USART2` / `USART3` | 1 байт → кольцо (`add_to_buffer`) или эхо в TDR | да |
| `USART1` (GPS, PB6/PB7) | 1 байт → `Gps_Data_Verification()` (кадр NMEA и таймаут ведёт `Gps.c`) | да, но из ISR только накопление байта |
| `EXTI11` (`ACCEL_INT`, PC11) | `lis3dh_irq_handler()` — только флаг; фронт переключается `LL_EXTI_*Trig_0_31` | да |
| `SPI2` + `GPDMA1_Channel8` | выдача кадра на экран → `HAL_SPI_TxCpltCallback` → `LCD_transferCpltCallback()` → `lv_display_flush_ready(disp)` | да |
| `TIM3_UP` (1 кГц) | `Timer_Tick_1ms()` (`main_vector.c`): `countdown_time[]`, флаги `timer.flag_1ms/10ms/100ms/1s`, счётчики кнопок, таймауты кадров COM/GPS/LoRa | только счёт и флаги |
| `RTC WakeUp` (1 Гц) | `Timer_Tick_1s()` (`main_vector.c`): `countdown_time_rtc[]`, часы `Working_data.working_hours` (+ зеркало в RTC BKP0 каждую секунду, ; `working_hours_offset` — смещение, его ISR не трогает), `flag_start_work`, `timer_end_data_exchange` | только счёт и флаги |
| `TIM6_UP` | только `HAL_IncTick()` — внутренняя тайм-база HAL (тик ThreadX — SysTick от порта, 100 Гц) | — |

> Порт ThreadX для Cortex-M33 маскирует критические секции через **PRIMASK**
> (`TX_PORT_USE_BASEPRI` не определён), поэтому вызовы `tx_*` разрешены из ISR с
> любым приоритетом, включая кубовский 0. Но приоритет 0 у EXTI означает, что
> кнопка может отложить DMA-звук — при желании поднимите EXTI до 5..8 в кубе.

---

## 3. Три цепочки, которые надо знать наизусть

**Старт**
```
ext_init -> audio_init -> load_image -> ap_img_ok=1 (или 0 -> только аварийный писк)
                                      -> поток: вечный цикл команд
```

**Кнопка → звук**
```
EXTI -> audio_demo_key_handler -> audio_play_now(idx)
     -> tx_queue_send(ap_queue, CMD_PLAY_NOW) + tx_semaphore_put(ap_wake)
     -> ap_thread: CMD_PLAY_NOW -> stop_now -> queue_clear -> start_now(idx)
          idx -> ap_tab[idx] (таблица образа в RAM, загружена в load_image)
               -> адрес во внешней flash = AUDIO_IMG_BASE_ADDR + offset
        -> stream_start_src: ext_read кусками в 2 половины + громкость
        -> HAL_SAI_Transmit_DMA (circular) -> звук
```

**Половина отыграла → дозагрузка**
```
GPDMA1_Channel11 -> HAL_SAI_TxHalfCplt/TxCpltCallback (vector_macros.c)
     -> Audio_Out_OnHalfBlock/OnBlockDone (audio_player.c) -> played += CHUNK,
     req0/req1 = 1, put(ap_wake)
     -> ap_thread: stream_service -> stream_fill(половина)
          ext_read(смещение += CHUNK; ретраи VECTOR_SF_READ_RETRY) -> тишина в хвосте
     -> played >= total -> звук закончен:Abort, ap_playing_idx = -1
          приоритет "что дальше": 1) ap_pending_idx (одноразовый play)
                                  2) ap_loop_idx (пауза ap_loop_pause, затем повтор)
                                  3) тишина
```

Повтор снимается `audio_stop()` (CMD_STOP гасит и `ap_loop_idx`) или
`audio_set_loop(0)`. Включается `audio_set_loop(1)` и взводится для последнего
успешно запущенного звука (`ap_last_idx` в `start_now()`). Подробно — `AUDIO.md`.

---

## 4. Ресурсы и кто за ними следит

| Ресурс | Владелец | Защита |
|---|---|---|
| SPI1 + внешняя flash | `extstore` | `ext_mtx` (TX_INHERIT, на всю операцию включая стирание), ожидание ограниченное: чтения — до `VECTOR_EXT_LOCK_READ_MS` (250 мс), записи — try-lock (`VECTOR_EXT_LOCK_WRITE_MS` = 0), занято → `EXT_BUSY (-2)`, вызывающий повторяет. Стирания не стартуют, пока звучит звук (`audio_is_busy()`), — откладываются в «окно тишины» (пауза повтора 500 мс / конец звука); `Vector_RunFlashMemory()` заходит во flash тоже только в тишину |
| SAI1_A + GPDMA ch11 + `ap_buf[]` (2 × 4096 сэмплов = 16 КБ) | поток `Audio Player` | один владелец: ISR ставит только флаги «половина освободилась» и счётчик, дозагружает всегда поток |
| USART1/UART4 (лог) | `vector_log.c` (`VECTOR_LOG_ENABLE`) | только инициализация/поток, из ISR вызов отбрасывается; UART4 занят только логом |
| Кольца приёма `InputBuffer[TYPE_*]` | поток `Receiver Task` (исключение — `TYPE_BLE`) | SPSC: производитель — ISR UART (`add_to_buffer`), потребитель — `receiver_task_function()` (напрямую или через `Lora_Receive()`/`Lte_Receive()`); кольцо `TYPE_BLE` читает только `Ble_TransmitReceive` в `BLE Task`; во время AT-обмена LoRa кольцо `TYPE_LORA` читает `Lora_TransmitReceive` (`LoRa Task`) — `Lora_Receive()` в это время не пускают гейты `get_state_init_flag_lora()`/`TimeFlagRX` |
| Состояние плеера `audio_status` | `audio_player.c` | volatile-структура целиком; пишут поток и ISR SAI-DMA, порядок записи `sound_index`→`output` фиксирован |
| I2C1 (PB8/PB9): BME280 0x76, LIS3DH 0x19, MAX17048 0x36 | поток `Measure Task` (`main_vector.c`) | один владелец: чтение только из `sensors_read()`, блокирующий обмен через макросы `I2C_Master_Transmit/Receive` (main.h) |
| `LCD_platform.c` | ошибки SPI2/DMA экрана, принудительное освобождение порта, предупреждения о конфигурации куба |
| Экран как ресурс LVGL | `LVGL Task` (порт дисплея) и `Measure Task` (поворот) | поворот безопасен благодаря флагу порта; приоритеты 15 и 13 |

Внешняя flash поделена без пересечений (`sfmap.h`): `SOUNDS 0..4 МБ` (пишет
программатор), `CONFIG 0x400000 (4 КБ)` — РАБОЧАЯ конфигурация `SNS_CFG`
(`cfg_save/cfg_load` с явным `addr`), `CONFIG_DEFAULT 0x401000 (4 КБ)` —
ЗАВОДСКАЯ конфигурация (флаг `SaveConfigDefault` пишет туда текущий конфиг,
`ReadConfigDefault` — сброс к заводским: читает её через буфер
`Cfg_structdef_read` и при валидном CRC копирует в рабочий `Sns_Cfg_struct`,
СОХРАНЯЯ часы `Working_data.working_hours` и указатели кольца журнала
`Config_archive.CurrentAddrFile/BegginAddrFile` (журнал история, а не
настройка); пустая/битая область → конфиг не тронут; сброс СРАЗУ
закрепляется в рабочей области (`SaveConfig = 1`) и включается
`ST_COMMON_BIT_DATA_EXCHANGE` — один в один `Avis_RunFlashMemory`),
`LOG 0x402000, 2 МБ` — КОЛЬЦЕВОЙ журнал событий (схема автора): слоты
фиксированной длины 64 байта (= `sizeof(EVENT_LOG)`, без per-record заголовка),
кольцо 0x8000 (32768) слотов, позиция в памяти = указатель & 0x7FFF;
переполнение — стирание сектора, начало сдвигается на 64 записи (чётное,
сектор делится нацело); API — `save_event()` / `log_read(ptr)` /
`log_find_by_time(t_from,t_to)` (бинпоиск по времени записи), всё в
`Config_save_read.c`; `extstore` даёт журналу только сырые
`ext_read/ext_write/ext_erase_sector`.
`LOG_PTR 0x602000 (4 КБ)` — СТРАНИЦА-КОЛЬЦО указателей архива (замечание
автора п.4): указатели `CurrentAddrFile/BegginAddrFile` (RAM-копия живёт в
`SNS_CFG.Config_archive`) сохраняются после КАЖДОЙ записи журнала ОТДЕЛЬНО от
конфига — запись 16 байт `{seq u32, cur u32, beg u32, crc16, pad}` append-ом
без стирания (256 записей на цикл), свежая = максимальный `seq` с валидным CRC
(та же схема, что в конфиг-страницах); стирание заполненной страницы — только
в «окно тишины» (`EXT_BUSY` → указатели ждут в RAM, повторятся со следующей
записью; счётчики `log_ptr_dbg_saves/defers`). При старте `log_ptr_load()`
сканирует страницу ВСЕГДА (позиция следующей записи), а в конфиг cur/beg
переносятся только после успешного `read_param` — аналог
`ReadCurrentAddrFile()` в `Vector_Run_Pre_Init`. Хвост чипа `0x603000..8 МБ` —
резерв. Владелец конфигов — `Config_save_read.c`, запись
только из потока `Measure Task` (`Vector_Run_Pre_Init` / `Vector_RunFlashMemory` /
`Vector_Options_System` — «предсмертная» запись перед soft reset)
и только в «окно тишины» — пока звучит звук, `Vector_RunFlashMemory()` не пишет,
а стирания откладываются и внутри `extstore` (`compare_param()` событие не
пишет сам, а взводит `SaveEvent`/`TypeLogEvent`). Журнал единый для обоих видов
записей: единичные события (`SaveEvent`/`TypeLogEvent`: включение/
выключение/обновление параметров) и периодический архив (`TYPE_READINGS` по
`TIMER_RTC_LOG` при `ArchiveRecording == 1`).
Внутренняя flash: последняя страница `0x080FE000` — заводские данные
(калибровка температуры `0x080FF800`, бренд `0x080FF808`, LoRa AppKey
`0x080FF820`), код ограничен `FLASH LENGTH = 1016K` в `.ld` (правка слетает
при регенерации куба — PLAN.md п.37).

---

## 5. Что смотреть в отладчике (Expressions)

| Переменная | О чём говорит |
|---|---|
| `sf_jedec[3]`, `sf_probe_rc` | жива ли внешняя flash (`C2 28 17`, `rc == 0`) |
| `audio_status.boot_stage` | этап плеера: `AUDIO_BOOT_INIT` / `_IMAGE_OK` / `_IMAGE_BAD` / `_RUNNING` |
| `demo_status.cnt_edges` / `cnt_pressed` | доходят ли кнопки: 0 / 0 — EXTI молчит, >0 / 0 — не та полярность или подтяжка |
| `audio_status.output` | что звучит: `AUDIO_OUT_SILENT` / `_SOUND` / `_ALARM_BEEP` |
| `audio_status.cnt_commands` / `last_command` | доходят ли команды до плеера (`AUDIO_CMD_PLAY`, `_STOP`, `_BEEP`, `_LOOP`, `_PLAY_NOW`) |
| `audio_status.cnt_started` / `cnt_played` | стартовала ли DMA / доиграла ли |
| `audio_status.cnt_underruns` | заикания стрима (поток не успел дозагрузить половину за 93 мс) |
| `audio_status.cnt_watchdog` | звук добит watchdog'ом: колбэк завершения DMA не пришёл |
| `audio_status.cnt_wakes` / `cnt_wake_timeouts` | поток жив: `cnt_wake_timeouts` растёт = heartbeat, событий просто нет |
| `audio_status.cnt_loops` | сколько повторов цикла сыграно |
| `audio_status.last_error` / `sai_error_code` | код `audio_err_t` и сырой `SAI.ErrorCode` (больше не смешаны в одном числе) |
| `audio_status.loop_enabled` / `loop_index` / `loop_next_at_ms` | повтор: включён ли, какой звук, когда следующий |
| `tasks_status` | потоки прибора: `receiver_running` / `measure_running`, `cnt_receiver_passes`, `cnt_measure_runs`, `cnt_flash_runs` / `cnt_flash_defers` / `cnt_flash_errors` (записи во flash / отложено до окна тишины или `EXT_BUSY` / жёсткие ошибки), по модулям `mod[0..5]` (com/lora/ble/lte/gps/sensor) — `cnt_receive_calls`, `cnt_run_calls`, `cnt_rx_bytes`, `cnt_rx_frames`, `cnt_tx_frames`, `cnt_errors`, `last_*_ms` |
| `sensors_status` | ВСЕ ИЗМЕРЕННЫЕ ДАННЫЕ (решение автора — в `SNS_CFG` остаётся только сохраняемое в конфиг): `Temperature/Humidity/Pressure` (BME280, с поправками `Sns_Cfg_struct.Config_tempcal`), `battery_charge_percent/volt` (MAX17048), `Orientation/Screen_rotation` (LIS3DH 6D), оси `Accel_x/y/z` (g), падение `fall_detected`/`cnt_fall_events`, живость чипов — маска `Sensors_ok` (`SENSORS_OK_BME/_LIS3DH/_MAX17048`), диагностика I2C1: `cnt_init_ok`, `cnt_bme_reads`, `cnt_accel_reads`, `cnt_battery_reads`, `cnt_rotation_events`, `cnt_read_ms`, `last_read_ms` |
| `current_build_type`, `SaveConfig`, `SaveConfigDefault`, `ReadConfigDefault`, `SaveEvent`, `Sns_Cfg_struct.Config_common.working_hours[_offset]` | бренд (MIRAX/BACS из внутренней flash), флаги отложенных операций с внешней flash (снимает `Vector_RunFlashMemory` в окно тишины): `SaveConfig` — рабочий конфиг в 0x400000, `SaveConfigDefault` — текущий конфиг в заводскую область 0x401000, `ReadConfigDefault` — сброс к заводским (0x401000 → рабочий), `SaveEvent` — событие журнала; часы: `working_hours` — время в секундах (+1/с от RTC), `working_hours_offset` — смещение (не часы); сброс к заводским часы сохраняет |
| `lcd_status` | экран: `busy`, `dma_active`, `cnt_cmd/data8/data16/bulk`, `cnt_flush_ready` (0 при растущем `cnt_bulk` = нет прерывания DMA), `cnt_dma_fail`, `cnt_wait_timeout`, `last_hal_error` |
| `sf_dbg_dma_chunks` / `_fallback` / `_tmo` | работает ли SPI-DMA и сколько раз откатились на опрос |
| `ext_dbg_busy` / `ext_dbg_erase_defer` | шина была занята при попытке взять `ext_mtx` (try-lock/bounded) / стираний отложено, потому что звучал звук |
| `Sns_Cfg_struct.Config_archive.CurrentAddrFile` / `BegginAddrFile` | указатели кольца журнала: следующая запись / самая старая доступная; разница = число записей (ёмкость 32704). Во flash хранятся ОТДЕЛЬНО в странице-кольце `SF_LOG_PTR 0x602000` (сохранение после каждой записи журнала, `log_ptr_save/load`) |
| `Sns_Cfg_struct.Working_data.working_hours` и RTC `BKP0` | часы (с): тикают от RTC wakeup, каждую секунду дублируются в резервный регистр BKP0, при старте читаются ОТТУДА |
| `vlog_dbg_lines` | сколько строк ушло в лог |

---

## 6. Консольный лог (`vector_log.c`)

Куда выводится — два **независимых** переключателя в `vector_config.h`, можно
оба сразу:

| Куда | Макрос | Где видно |
|---|---|---|
| ITM/SWO | `VECTOR_LOG_ITM 1` | **консоль внутри CubeIDE** (вкладка SWV). Нужен подключённый ST-LINK и **свободный PB3**: PB3 = JTDO/TRACESWO, а сейчас там BUTTON3, поэтому SWO-вывода физически нет, пока кнопка на PB3 |
| UART | `VECTOR_LOG_UART 4` | ваш терминал на UART4 (PC10). `0` = не печатать, `1/2/3` = USART1/2/3 |

Три выключателя:

| Выключатель | Где | Что делает |
|---|---|---|
| `VECTOR_LOG_ENABLE 0` | `vector_config.h`, компиляция | все `LOG_*()` → `((void)0)`, `vector_log.c` пустой |
| `VECTOR_LOG_ITM` / `VECTOR_LOG_UART` | `vector_config.h`, компиляция | выбор канала вывода |
| `vlog_set_level()` / `vlog_set_mask()` | рантайм | порог важности и набор модулей без пересборки |

Уровни: `VLOG_DEBUG`(1) → `VLOG_INFO`(2, по умолчанию) → `VLOG_WARN`(3) →
`VLOG_ERROR`(4). Маски модулей: `VLOG_M_SYS` (S), `VLOG_M_FLASH` (F),
`VLOG_M_AUDIO` (A), `VLOG_M_TASKS` (T — потоки прибора). Модуль BRIDGE удалён: мост не
логирует ничего.

Метка времени `[сек.мс]` — **тик ThreadX** (разрешение 10 мс). До планировщика
тик не идёт, поэтому стартовые строки печатаются с `[0.000]` — это нормально.

Пример вывода старта (прошивка прошита программатором, образ записан):

```
[0.000] 2/S: probe rc=0 jedec=c2 28 17
[0.000] 2/S: --- vector log on (115200 8N1 UART4) ---
[0.000] 2/S: level=2 mask=ffffffff
[0.010] 2/A: audio init
[0.060] 2/A: image ok=1 sounds=5
[0.065] 2/T: tasks init: receiver(prio 12 stack 2048) measure(prio 13 stack 4096)
[0.070] 2/T: receiver task: com=1 lora=0 ble=0 lte=0 gps=0 (delay 10 ms)
[12.340] 2/A: play #2 'd_myvoice' stream 358306 samples @44100 Hz (chunk 4096)
```

Что где печатается:

| Модуль | События |
|---|---|
| `main_vector.c` (`Vector_Run_Board_Init`) | результат `sf_probe()` (JEDEC ID) — ещё до RTOS |
| `spiflash.c` | чтение ≥ 1 КБ (адрес, объём, миллисекунды) — только при `VECTOR_SPI_LOG_READS 1`, иначе уровень DEBUG; каждая запись и стирание сектора, откат с DMA на опрос |
| `extstore.c` | ретраи чтения (`ext_read: recovered after N retry`), конфиг/журнал (DEBUG) |
| `audio_player.c` | старт, состояние образа, команды, запуск и ошибки звука, «звук доигран», watchdog |
| `main_vector.c` | старт потоков прибора (`tasks init`, `receiver task`, `measure task`, `pre init`) |
| `main_vector.c` (датчики) | инициализация I2C1-модулей (кто ответил), смена ориентации/поворота экрана |
| `LCD_platform.c` | ошибки SPI2/DMA экрана, принудительное освобождение порта, предупреждения о конфигурации куба |

Правила модуля (важно при доработке):

* **текст сообщений — только ASCII (латиница).** Исходники в UTF-8, а
  терминалы под Windows по умолчанию в CP1251/CP866: кириллица приходит
  кракозябрами. Держите строки латиницей;
* из **ISR лог не печатается** — вызов отбрасывается и плюсит
  `vlog_dbg_isr_skipped`. События из ISR показываются из потока: например,
  «звук доигран» поток печатает, заметив изменение `audio_status.cnt_played`;
* строка собирается в один статический буфер 160 Б под мьютексом, поэтому
  два потока не перемешают вывод;
* формат только `%s %d %u %x %X %c %%`, числа 32-битные: своя печать, чтобы не
  тянуть в прошивку `vsnprintf`.

---

## 7. Время: три источника — и кто за что отвечает

| Источник | Частота | Кто настроил | Для чего |
|---|---|---|---|
| **SysTick** (приоритет 4) | **100 Гц = 10 мс** | `Core/Src/tx_initialize_low_level.S` (порт ThreadX, `SYSTEM_CLOCK = 160000000`) | **всё время приложения**: тик ядра ThreadX, `VTICK_*`, метки лога |
| **TIM6** (`TIM6_IRQn`, приоритет 10) | 1 кГц | куб (`NVIC.TimeBase = TIM6_IRQn`, `TICK_INT_PRIORITY`), `stm32u5xx_hal_timebase_tim.c` | **только внутренняя тайм-база HAL**: `HAL_GetTick()` для таймаутов внутри драйверов HAL (`HAL_SPI_Transmit(..., 250)` и т.п.) |
| **TIM3** (`TIM3_IRQn`, приоритет 2) | **1 кГц = 1 мс** | куб (`tim.c`) | **таймеры прибора**: `countdown_time[]` (мс), флаги `timer.flag_1ms/10ms/100ms/1s`, счётчики кнопок, таймауты кадров COM/GPS/LoRa. Обслуживает `Timer_Tick_1ms()` в `main_vector.c` |
| **RTC WakeUp** (`RTC_IRQn`, приоритет 0) | **1 Гц = 1 с** | куб (`.ioc`: `RTC → Wakeup Interrupt` + NVIC `RTC global interrupt`); сгенерированный `rtc.c` | **секундные таймеры прибора**: `countdown_time_rtc[]`, часы `working_hours` (время, единица = 1 с), `timer.flag_start_work`. Обслуживает `Timer_Tick_1s()` в `main_vector.c` |

### 7.1 Таймеры прибора (стандартный паттерн)

```c
/* секундный таймер: запуск, опрос, сброс - макросы из shared_macros.h */
START_TIMER_RTC(TIMER_RTC_LORA_DATA_SET, time_data_set);  /* запустить    */
if (TEST_TIMER_RTC(TIMER_RTC_LORA_DATA_SET)) {            /* время вышло? */
  RESET_TIMER_RTC(TIMER_RTC_LORA_DATA_SET);               /* снять флаг   */
}
if (!TEST_TIMER_RUN_RTC(TIMER_RTC_X)) { ... }             /* ещё идёт?    */
START_TIMER(TIMER_SHUTDOWN, TIME_DEL_10);                 /* то же в мс   */

/* такты: поток читает флаг и сам его сбрасывает */
if (timer.flag_1s) { timer.flag_1s = 0; Vector_Run_Measure(); }
```

ID таймеров — `enum` в `shared_types.h` (`TIMER_*` для мс, `TIMER_RTC_*` для
секунд), длительности — `TIME_RTC_*` там же. Экземпляры `timer`,
`countdown_time`, `countdown_time_rtc` объявлены `volatile` (пишет
прерывание, читают потоки) и живут в `main_vector.c`.

Что где использовать: **сон потока и таймауты модулей** — `VTICK_*` (тик
ThreadX); **логика прибора** — `timer.flag_*` и `START_TIMER*`; **то, что
должно идти и во сне** (период передачи LoRa/BLE, мото-часы) — `*_RTC`.

> ⚠ `START_TIMER*` — это запись счётчика и `CLRBIT` в общем слове `TimerIsEnd`,
> а прерывание в это же время декрементирует счётчик и ставит биты. Окно
> гонки мало (один проход ISR), но оно есть. Если когда-нибудь таймер «потеряет»
> запуск, оберните макро-операцию в `NVIC_DisableIRQ(TIM3_IRQn)` /
> `NVIC_EnableIRQ(TIM3_IRQn)` (для секундных — `RTC_IRQn`). На других приборах
> схема работает без этого.

Приложение `HAL_GetTick()`/`HAL_Delay()` **не использует вообще** — ни в
VectorLib, ни в логе. Раньше здесь жил модуль `vector_sys` с приборами,
которые сравнивали TIM6, SysTick и RTC; диагностика показала, что тайм-база
HAL под отладчиком теряет прерывания (TIM6 считает, а IRQ с приоритетом 15 не
обслуживается), поэтому всё приложение переведено на тик ThreadX, а приборы
удалены за ненадобностью.

```c
uint32_t t0 = VTICK_MS();            /* текущее время, мс (тик RTOS, 10 мс)   */
if (VTICK_ELAPSED_MS(t0) > 250u) ... /* переполнение учтено                   */
VTICK_SLEEP_MS(100);                 /* сон потока, CPU свободен              */
ULONG t = VTICK_MS2TICKS(500);       /* мс -> тики для tx_semaphore_get       */
if (VTICK_IN_THREAD()) { ... }       /* можно ли спать/брать мьютекс          */
```

Разрешение 10 мс хватает для всего приложения: антидребезг 50 мс, пауза цикла
500 мс, таймауты SPI 250–500 мс, watchdog стрима. **Звук от тика не зависит
вообще**: темп выдачи сэмплов держат SAI+DMA аппаратно, поток только
дозагружает буфер с запасом 93 мс.

**До планировщика тика нет** (`tx_time_get()` всегда 0, `tx_thread_sleep()`
нельзя), поэтому код в `main()`/`tx_application_define()` время не
использует — ожидания ограничены числом проходов:

| Место | Как ограничено |
|---|---|
| `wait_busy()` в `spiflash.c` | 20000 опросов RDSR (~1 с); в потоке дополнительно спит по 2 мс и ограничен 1000 мс по тику RTOS |
| `audio_selftest()` | 40 000 000 проходов ожидания флага DMA (~1 с) |
| задержка на пробуждение усилителя | цикл ~5 мс в `Vector_Run_Board_Init()` (исчезнет, когда PC9 = High сделает куб — раздел 9) |

### Отладчик и время

Остановка ядра (Live Watch / Expressions / SFR) замораживает SysTick — тик
ThreadX отстаёт от настенных часов, метки лога «сжимаются». Это не баг
прошивки: ядро действительно не работало. Два следствия, которые закрыты:

* `VECTOR_DBG_FREEZE_TICK 1` (по умолчанию): `DBGMCU->APB1FZR1 |=
  DBG_TIM6_STOP` в `Vector_Run_Board_Init()` — тайм-база HAL тоже стоит под
  halt'ом, внутренние таймауты HAL не «сгорают» за одну остановку;
* `VECTOR_SF_READ_RETRY 3`: одиночный SPI-обмен, попавший на halt,
  возвращается по таймауту HAL — чтения повторяются, звук не рвётся
  (в логе видно `ext_read: recovered after N retry`).

Если тайминги важны — прошивайте через CubeProgrammer и смотрите лог в
терминале без подключённого отладчика (`FLASHING.md`, раздел 2).

Очереди ThreadX (`tx_queue_send/receive`) тик не подменяют: блокирующий
`tx_queue_receive(..., 100)` ждёт 100 тиков ThreadX = 1 с (SysTick), а
`TX_NO_WAIT` не блокируется вовсе.

---

## 8. Документы

| Файл | О чём |
|---|---|
| `README.md` | индекс, быстрый старт, все переключатели одним списком |
| `PLAN.md` | описание программы и план: модули, транспорт BLE↔LoRa, этапы работ, принятые решения, известные дефекты |
| `FLASHING.md` | **запись программатором**: прошивка MCU, external loader для внешней flash, запись sounds.bin, CubeMX-настройки |
| `AUDIO.md` | как запустить/остановить звук, 44.1 кГц, качество, набор звуков, сборка образа, диагностика |
| `SYSTEM.md` | этот: слои кода, контексты, цепочки, IRQ, время, лог, что настраивать в CubeMX |
| `archive/FIX_REPORT.md` | история: разбор «зависания» в `tx_semaphore_get`, SPI-DMA |
| `archive/AUDIO_MAP.md` | исторический справочник по фазам разработки |

---

## 9. Что настроить в CubeMX (чек-лист)

Правило проекта: конфигурацию периферии делает куб; после перегенерации наши
вызовы остаются в `USER CODE`-секциях.

### 9.0. ОБЯЗАТЕЛЬНО: SAI1 → Audio Frequency = 44.1 kHz **и PLL3 под неё**

Multimedia → SAI1 → SAI_A_Master → **Audio Frequency = 44.1 KHz**. Остальное не
менять: Master, I2S standard, 16 bit, 2 слота, Mono, MCK off.

**Этого недостаточно.** Частота кадров `FS = SAI_CK / (256 × MCKDIV)`, а `MCKDIV`
— целое (его HAL считает сам), поэтому ядро SAI1 обязано быть кратно
`256 × 44100 = 11.2896 МГц`. Куб на «Audio Frequency = 44.1 kHz» сам предлагает
PLL3P = 44.1 МГц — число красивое, но это 1000 × 44100, а не 256 × целое: HAL
берёт `MCKDIV = 4` и реальная частота получается **43 066 Гц (−2.34 %)** — звук
ниже на 41 цент и длиннее на 2.4 %. Куб показывает это сам: `SAI1.RealAudioFreq`
и `SAI1.ErrorAudioFreq` (в `.ioc` так и лежало `43.066 KHz` / `-2.34 %`).

Поэтому в Clock Configuration → PLL3 ставим руками (источник — HSE 16 МГц):

| Параметр | Значение |
|---|---|
| `PLL3M` | 1 (PFD3 = 16 МГц, VCO input range не трогаем) |
| `PLL3N` | **12** |
| `PLL3 FRACN` | **5741** |
| `PLL3P` | **9** |
| VCO3 | 203.212891 МГц (допустимо 96…344 МГц) |
| `SAI1Freq` (= PLL3P) | **22.579210 МГц** = 512 × 44100 |
| SAI1: RealAudioFreq / ErrorAudioFreq | 44.1 KHz / **0.0 %** |

SAI1 → Clock Mux = **PLL3P**. После Generate Code в `sai.c` (`HAL_SAI_MspInit`)
должны стоять `PLL3N = 12`, `PLL3FRACN = 5741.0`, `PLL3P = 9` — проверьте, что
регенерация их не сбила. Почему ровно 44 100.000 Гц из 16 МГц не выходит в
принципе и какие есть запасные делители — AUDIO.md, раздел 2,
«Тактирование SAI1: как получить ровно 44100 Гц».

Проверка на железе: в логе старта строка
`sai ck=22579210 Hz mckdiv=2 fs=44100019 mHz (need 44100000 mHz)`
(печатает `audio_init()`), либо осциллографом: PA9 (FS) = 44 100.0 Гц,
PA8 (SCK) = 1 411 200 Гц.

### 9.1. ОБЯЗАТЕЛЬНО для стриминга: SAI1_A DMA → Mode = Circular

Multimedia → SAI1 → SAI_A_Master → (вкладка DMA Settings) → GPDMA1 Channel11 →
**Mode = Circular** (уже стоит в `.ioc`: `GPDMA1.CIRCULARMODE_GPDMACH11=ENABLE`).
На U5 circular для GPDMA — связный список; только в режиме
`DMA_LINKEDLIST_CIRCULAR` HAL не гасит SAI по завершении блока, поэтому стыки
кусков без щелей. Без Circular плеер откатится на одну транзакцию (предел
1.49 с при 44.1 кГц) и напечатает подсказку в лог.

### 9.2. PC9 (SD_MODE) = High при старте

System Core → GPIO → PC9 → GPIO_Output → **GPIO output level = High**,
Maximum output speed = Low. Усилитель сидит в shutdown, пока SD_MODE низкий:
без этого звука не будет вообще. До настройки в кубе код поднимает пин сам
(`Vector_Run_Board_Init()`, шаг можно будет удалить).

### 9.3. SPI1: 8 бит, 20 МГц, быстрые пины (`spi.c`, `USER CODE SPI1_Init 2`)

Сейчас куб генерирует SPI1 с 4-битными фреймами и делителем /2 (80 МГц) —
внешняя flash так не разговаривает, поэтому блок переинициализирует SPI1
руками. Чтобы удалить блок, в кубе (Connectivity → SPI1 → Full-Duplex Master):

| Параметр | Значение |
|---|---|
| Frame Format | Motorola |
| Data Size | **8 Bits** |
| First Bit | MSB First |
| CPOL / CPHA | Low / 1 Edge |
| NSS Signal | Software Management |
| Baud Rate Prescaler | **8** → 160 МГц / 8 = **20 МГц** |
| Master SS/Inter-Data Idleness | 00 cycle |

Пины PA5/PA6/PA7: Alternate Function Push Pull, No pull-up/down,
**Maximum output speed = High** (сейчас Low — на 20 МГц фронты пологие).
CS (PA4): GPIO_Output, **GPIO output level = High**, метка `CS_FLASH`.

### 9.4. Приоритет тайм-базы TIM6 (сейчас 10)

TIM6 = 10 (`TICK_INT_PRIORITY` в `stm32u5xx_hal_conf.h` и NVIC в `.ioc`).
Приложение HAL-тик не использует, но внутренние таймауты HAL-драйверов
(SPI-обмены) считаются по нему: пока TIM6 ниже периферийных IRQ (0–2),
таймауты под нагрузкой растягиваются — не смертельно. Остановки ядра закрыты
`VECTOR_DBG_FREEZE_TICK`. Если нужна точность — снизить до 5 (для ThreadX
безопасно: порт маскирует критические секции через PRIMASK).

### 9.x. Экран, GPS, акселерометр

* **SPI2**: Simplex Bidirectional Master, 8 бит, MSB, PB13 SCK / PB15 MOSI;
  **Baud Rate Prescaler — поставить /4 или /8** (сейчас /2 = 80 МГц, что выше
  допустимого для ST7789P3);
* **GPDMA1 Channel8** = SPI2_TX, Memory→Periph, BYTE/BYTE, Normal mode;
  NVIC: `GPDMA1_Channel8_IRQn` и `SPI2_IRQn` включены;
* **USART1** (PB6/PB7) = GPS: `USART1_IRQn` включён, в `USART1_IRQHandler`
  байт уходит в `Gps_Data_Verification()`;
* **PC11 = ACCEL_INT**: `GPIO_MODE_IT_RISING_FALLING` + `GPIO_PULLDOWN`,
  `EXTI11_IRQn` (в `main.h` есть `ACCEL_INT_EXINT_LINE LL_EXTI_LINE_11`);
* **TIM3**: 1 кГц (Prescaler 159, Period 1000), `TIM3_IRQn` — такт таймеров
  прибора `Timer_Tick_1ms()` (включая таймауты кадров COM/GPS/LoRa);
* **TIM8** (автор настроил в кубе): CH1 PWM, Prescaler 159 / Period 39 →
  25 кГц — подсветка экрана; NVIC не нужен;
* пины экрана: PB14 `LCD_CS`, PB10 `LCD_DC`, PB12 `LCD_RST`, PC6 `LCD_LED` =
  **TIM8_CH1 (AF3)** — ШИМ подсветки, `backlight_set(%)` в `LCD_platform.c`
  (duty считается от фактического ARR).

### 9.5. UART4: однопроводный полудуплекс → обычный асинхронный

Сейчас `PC10.Mode = Half_duplex(single_wire_mode)`: приёмник слышит собственную
передачу (эхо), линия открытый сток. В кубе: Connectivity → UART4 → Mode:
**Asynchronous**, пины PC10 = TX, **PA1 = RX** (PC11 брать нельзя — он занят
`ACCEL_INT`/EXTI11; PA0/PA1 свободны); для обоих AF Push Pull, speed
Low, No pull (или Pull-up на длинной линии). Код моста подстроится сам
(`ub_transmit()` проверяет бит `HDSEL` в рантайме).

### 9.6. PB3: BUTTON3 или SWO-консоль — что-то одно

PB3 = JTDO/TRACESWO. Хотите лог в консоли CubeIDE без проводов — уберите
BUTTON3 с PB3, оставьте `SYS_JTDO-SWV` и включите SWV в Run Configurations
(Core Clock = 160 MHz). Хотите кнопку — используйте `VECTOR_LOG_UART 4`.

### 9.7. EXTI8 (CHARGE_STATE, PC8) настроен, но прерывание не включено

В NVIC → `EXTI line[8] interrupt` → Enabled, приоритет 5–8; заодно решите
подтяжку (`NOPULL` на неподключённом входе даёт ложные срабатывания).

### 9.8. RTC WakeUp: счётчик в секундах

`RTC_WAKEUPCLOCK_CK_SPRE_17BITS`: CK_SPRE = 1 Гц, период = (WUT + 1) секунд.
Нужен мелкий шаг — `RTC_WAKEUPCLOCK_RTCCLK_DIV16` (≈ 2 кГц).

**Настроен в кубе** (автор): `RTC → Wakeup Interrupt` + `NVIC → RTC global
interrupt` (приоритет 0) — `HAL_RTCEx_SetWakeUpTimer_IT` и NVIC генерирует
куб, в `USER CODE` у `rtc.c` ничего не нужно. Период не менять: 1 с — такт
`Timer_Tick_1s()`, секундных таймеров прибора и часов `working_hours` (время в с).

### Что должно остаться в `USER CODE` (это не конфигурация периферии)

`main.c`, `USER CODE BEGIN 2`:

```c
  Vector_Run_Board_Init();   /* freeze TIM6 под отладчиком, SD_MODE, sf_probe, selftest */
```

`main.c`, `USER CODE BEGIN Callback 1` — ветка TIM3 с вызовом
`Timer_Tick_1ms()` (TIM6 обслуживает только `HAL_IncTick()` выше, в
сгенерированной части).

`stm32u5xx_it.c` — колбэк `HAL_RTCEx_WakeUpTimerEventCallback` →
`Timer_Tick_1s()` и приём байт в `USART*_IRQHandler` (кольца/
`Gps_Data_Verification()`). `rtc.c` — пусто (всё настроено в кубе).

`AZURE_RTOS/App/app_azure_rtos.c`, `tx_application_define`:

```c
  vlog_init();  ext_init();  audio_init();  vector_tasks_init();
  /* + создание потока LVGL-заглушки */
```

Всё остальное (пины, тактирование, DMA, NVIC, режимы UART/SPI/SAI) — из куба.

---

## 10. Оповещения: `Notify_vector` (фазы свет/звук/вибро)

**Файлы:** `Core/VectorLib/Inc/Notify_vector.h`, `Core/VectorLib/Src/Notify_vector.c`.

**Зачем.** В Avis включение прибора мигало вибро/светом/звуком через
блокирующие `Delay()` — в RTOS так нельзя (поток встанет). `Notify_vector` —
неблокирующий секвенсор: сценарий оповещения описывается **константной
таблицей фаз** (const, во flash), а движок по дедлайнам `VTICK` сам
включает/выключает каналы. Порядок фаз в таблице = порядок оповещения
(«свет → звук → вибро» или любой другой).

**Модель.**

```
notify_seq_t = { таблица фаз, число фаз, prio, loop }
notify_phase_t = { канал, t_on_ms, t_off_ms, repeats, sound_idx }
```

* Каналы: `NOTIFY_CH_LED1/LED2` (ALARM_LED_1/2, PA11/PA12),
  `NOTIFY_CH_VIBRO` (хуки `Vibro_On/Off` в `vector_macros` — weak-заглушки,
  пока мотор не разведён; фазы вибро молча пропускаются),
  `NOTIFY_CH_BEEP` (`audio_beep()` — писк 240 мс из конст-массива во
  **внутренней** flash, не зависит от внешней SPI-flash),
  `NOTIFY_CH_SOUND` (`audio_play_now(SND_*)` — клип образа внешней flash;
  им же играются голосовые сообщения — «без фаз» = таблица из одной фазы).
* `t_on_ms = NOTIFY_WAIT_END (0xFFFF)` для BEEP/SOUND — «ждать конец
  воспроизведения» (`audio_is_busy()`), с защитной выдержкой 80 мс на старт
  очереди плеера; `t_off_ms` — пауза; `repeats` — повторы фазы; `loop` —
  повторять весь сценарий (тревога до подтверждения).
* Приоритеты: `PRIO_SERVICE < PRIO_UI < PRIO_ALARM`. Старт сценария с prio ≥
  текущего вытесняет его (активный канал гасится — светодиод не залипнет),
  с меньшим prio — отклоняется (запись в лог, маска `VLOG_M_SYS`).

**Потоки.** `Notify_Start()/Notify_Stop()` — **из любого потока**: пишут
только volatile-запрос, движок разбирает его в ближайший тик (точность
~10 мс). `Notify_Tick()` — **только поток LVGL Task**: вызывается из цикла
`lvgl_thread_entry` (app_azure_rtos.c) каждые ~10 мс, вне гейта `flag_100ms`
и вне `CONFIG_DISPLAY` — работает и при выключенном приборе (сценарий
включения стартует именно в OFF). `Notify_Init()` — `Menu_Init()` (Measure
Task, до первого тика).

**Готовые сценарии.** `NotifySeq_PowerOn` — включение прибора
(`Button_Run_Start` в `Menu_vector.c`): 3 писка `audio_beep()` (клип 240 мс,
пауза 300 мс, ритм ~540 мс). Пример будущей тревоги «свет → звук → вибро» —
в комментариях `Notify_vector.c` (таблица из 3 фаз, `PRIO_ALARM`, `loop=1`).

**Память:** статика ~40 байт; таблицы сценариев — const во flash.

## 11. Инклуды в одном месте и экранный цикл (v13)

**Агрегатор инклудов (решение автора).** Все заголовки проекта собраны В ОДНОМ
МЕСТЕ — `Core/VectorLib/Inc/main_vector.h` (блоки 1..9: CubeMX/HAL +
`stm32u5xx_it.h` → конфигурация → стандарт (включая `<time.h>` — без него
`time_t tmp_current` в `Menu_vector.h` не объявлялся) → ядро
(`shared_*`/`vector_*`/`tx_api.h`) → модули под `CONFIG_*` → память/журнал →
звук → потоки → экран (`TFT.h`/`LCD_platform.h`/`TFT_indicator.h` при
`CONFIG_TYPE_LCD_TFT != 0`)). Любой `.c` проекта включает ТОЛЬКО
`main_vector.h` (+ vendor-заголовок драйвера, если он нужен одному модулю:
`BME280/bme280.h`). Новый заголовок добавлять в агрегатор, не в `.c`. Плата за
удобство: `TFT.h` при `VECTOR_LCD_USE_LVGL=1` тянет `lvgl.h`/`ui.h` в каждый
`.c` — время сборки растёт; если станет критично, блок 9 можно вынести в
отдельный «экранный» агрегатор (например, включать его только из
`Menu_vector.c`, `TFT*.c`, `main_vector.c`, `app_azure_rtos.c`).

**Экранный цикл (аналог Avis `DisplayIndication`).** `Menu_Draw()`
(`Menu_vector.c`, НЕ weak) вызывается из потока LVGL Task: каждые 100 мс из
`Menu_Run()` и сразу при переходе из `Menu_GoTo()`. Шаги: `tmp_current`
(часы = `working_hours + offset`) → `LCD_Fill_Template()` (поворот по
LIS3DH, язык `lv_i18n`, смена экрана по таблице `scr_map`) → фаза мигания
`state_flashing_system` (инверсия раз в 1 с по `TIMER_RTC_DISP_FLASHING_CHARGE`)
→ `LCD_Battery(sensors_status.battery_charge_percent, фаза)` → покранный
switch (`SCREEN_MENU` → `LCD_Menu(state_menu)`, `SCREEN_INFO_DEVICE` →
`LCD_SubMenuInfo(&Sns_Cfg_struct, state_submenu)`, `SCREEN_SETTING` →
`LCD_SubMenuSetting`) → `ui_apply_visibility()`. Все вызовы LVGL — из одного
потока (LVGL Task), `lv_timer_handler()` крутится там же.

**`state_screen`** (экземпляр в `main_vector.c`, extern в `shared_types.h`,
макросы `IS_STATE_SCREEN()`/`TO_GO_STATE_SCREEN()` в `shared_macros.h`) —
зеркало `menu_status.screen` для слоя индикации: пишет `Menu_Init`/`Menu_GoTo`,
читает `LCD_Fill_Template` (выбор экрана) и `Menu_Draw` (switch отрисовки).

**Инициализация UI.** `Button_Run_Start()` (долгое нажатие Button1 в
состоянии OFF, поток LVGL Task): при `LCD_Get_flag_init() == 0` — `LCD_Init()`
(панель) и `ui_lv_init()` (lv_init + дисплей + `ui_init()` +
`ui_ScreenHeadMain_screen_init()`, панели `PanelHead`/`PanelHeadEnter` и
`ImageMirax` переносятся в `lv_layer_top()` — «шапка» с батареей/иконками
видна на любом экране). Повторно `ui_lv_init()` не вызывается (флаг
`TFT_Initialized`); поток LVGL Task до этого гоняет только `Notify_Tick()`.

**`LCD_Battery`** (`TFT_indicator.c`): % → `ui_BarBattery`, текст →
`ui_LabelPercent`. Зарядка = `ST_COMMON_BIT_BAT_CHARGE` (ставит машина батареи
`Battery_System`, пока weak-пустая): сегментная анимация +10 % на каждую
инверсию фазы; после выдергивания провода анимация держится ещё
`LCD_BATTERY_CHARGE_HOLD_MS` = 2500 мс (время — тик RTOS `VTICK_MS()`,
FreeRTOS-`xTaskGetTickCount` из Avis-порта заменён). Не заряжается и
`% <= BAT_LIM_PERCENT(BAT_LIM_1)` (≈22 % при 3300..4200 мВ, лимите 3500) —
бар пустой.

**`LCD_SubMenuInfo`**: строки Дата/Время (из `tmp_current`), Зав. номер
(`SN_Label_Prefix` + `SerialHi:SerialLo`), Версия HW, Имя FW (`Device_Label`),
Версия FW (`FIRMWARE_VERSION`), системные ошибки (`StateErr & ERROR_MASK_ST_2`
списком F-битов) и T/P/H из `sensors_status` с переводом единиц: T = °C×100 →
°C, H = %×1024 → %, P = гПа×10 → мм рт. ст. (×0.0750062). Страницы по
`LINES_PER_PAGE` = 5, число страниц — `info_total_pages` (его же читает меню:
листание `state_submenu` в `SCREEN_INFO_DEVICE`). Видимость/геометрия: в
дизайне SquareLine панели и правые лейблы созданы скрытыми — код показывает
`Panel0` (заголовок, `LCD_SubMenu_Single`) и `Panel1`, гасит `Panel2/3`,
высота `Panel1` = строк × `INFO_LINE_HEIGHT` (25 px), `LabelLeft1` —
TOP_LEFT, `LabelRight1` — TOP_RIGHT (две колонки; в TODO автора «align left
top» — если нужно именно оба влево, поменять один вызов).

**Навигация меню (дополнение v13).** `SCREEN_MENU`: Button1 SHORT — вход в
пункт (0 «Информация» → `SCREEN_INFO_DEVICE`, 1 «Настройки» →
`SCREEN_SETTING`, 2 «Контроль оборудования» → `SCREEN_CONNECT_DEVICE`,
3 «Журнал событий» — экран не создан, остаёмся в меню); Button2/3 SHORT —
скролл 4 пунктов (`VECTOR_MENU_ITEMS`); Button2 LONG — назад на
`SCREEN_MEASURE` (паттерн автора). `SCREEN_INFO_DEVICE`/`SCREEN_SETTING`:
Button2/3 SHORT — страницы/строки, Button2 LONG — назад в меню. В
`LCD_Menu`/`LCD_SubMenuSetting` панели строк показываются (дизайн создаёт их
скрытыми), правые лейблы-плейсхолдеры гасятся.

## Проверено и трогать не нужно

* GPDMA1: ch9 = SPI1_TX, ch10 = SPI1_RX, ch11 = SAI1_A (circular), все три
  IRQ включены;
* SPI1_IRQn включён — он **обязателен** для DMA-чтения: HAL вызывает
  `HAL_SPI_RxCpltCallback` из прерывания EOT самого SPI, а не из DMA;
* тайм-база HAL = TIM6, `NVIC.TimeBase = TIM6_IRQn`;
* тик ThreadX = SysTick 100 Гц, константы в `tx_initialize_low_level.S`
  (`SYSTEM_CLOCK = 160000000`) — **если поменяете частоту ядра, правьте эту
  константу**, иначе `tx_thread_sleep()` поедет. Файл генерируется кубом:
  после перегенерации проверьте, что `SYSTEM_CLOCK` совпадает с SYSCLK;
* SAI1: делитель MCLK (`MCKDIV`) `HAL_SAI_Init` считает сам из
  `Init.AudioFrequency` и фактической частоты ядра SAI1 — руками в `sai.c` его
  не править. Но само ядро обязано быть кратно 11.2896 МГц (= 256 × 44100),
  иначе `MCKDIV` округлится и частота уедет на проценты (раздел 9.0 и AUDIO.md,
  «Тактирование SAI1»). Контроль — строка `sai ck=... mckdiv=... fs=... mHz`
  в логе старта; при расхождении больше 0.1 % там же печатается `SAI fs off`.
