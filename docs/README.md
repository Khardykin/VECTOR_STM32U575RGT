# Документация

Основные документы и спецификации протоколов — в таблице. Всё остальное — в `archive/` (история, можно не читать);
в git папки `docs/archive/` нет — две строки ниже описывают файлы, которых в
репозитории нет (см. PLAN.md п.42).

| Файл | Читать, когда нужно |
|---|---|
| **[PLAN.md](PLAN.md)** | **что за прибор и что дальше**: назначение, состав модулей, транспорт BLE↔LoRa, план по этапам, принятые решения (частоты, API плеера, лог), список известных дефектов |
| **[FLASHING.md](FLASHING.md)** | **прошить всё программатором**: прошивка MCU через CubeProgrammer/ST-LINK, external loader для внешней flash, запись `sounds.bin`, CubeMX-чек-лист, диагностика записи |
| **[AUDIO.md](AUDIO.md)** | **запустить звук**: качество 44.1 кГц/16 бит, стриминг через circular DMA, индексы/очередь/повтор, API, набор звуков, пересборка образа, диагностика «звука нет» |
| **[LVGL.md](LVGL.md)** | **включить графику**: LVGL 9.2 + SquareLine Studio, где что лежит, `lv_conf.h`, порт дисплея и поток LVGL, порядок байт RGB565, переводы `lv_i18n`, чек-лист |
| **[SYSTEM.md](SYSTEM.md)** | понять устройство проекта: слои кода, контексты (init/поток/ISR), цепочки вызовов, IRQ, время (только тик ThreadX), лог, **что настраивать в CubeMX** (раздел 9) |
| **[Mirax-Lora-protocol-v4.md](Mirax-Lora-protocol-v4.md)** | **протокол LoRaWAN MIRAX v4** (спецификация автора): трекер агрегирует комплект — контейнерные блоки (среда/движение/СИЗ/BLE-маяки/журнал) + секции под-устройств (AVIS, пульсометр), ControlLora16/EVACUATION, TYPE_STATIC v4, downlink с текстовым Message |
| **[Mirax-Ble-protocol-v1.md](Mirax-Ble-protocol-v1.md)** | **протокол обмена BLE v1**: комплект (маяки/СИЗ/браслет/AVIS) вещает рекламу без MAC и Header в payload; модуль MK01 фильтрует эфир по спискам MAC (`GASMAC`/`PULSEMAC`/`PPEMAC`/`NID`) и хранит буферы/хранилища (чтение-со-стиранием); AT-команды MCU↔модуль (`SCAN?`, `PULSEDATA`/`GASDATA`, мост конфигуратора `+MBUS:`/`MBUSRSP` под Modbus RTU); маппинг данных в блоки LoRa v4 и правило «несвежие данные в пакет не входят» |
| **[BLE_MODUL_UART_PROTOCOL.md](BLE_MODUL_UART_PROTOCOL.md)** | **справка по AT-протоколу модуля MK01** (2.42-noname): команды, ответы, коды ошибок, состояния SLEEP/DFU |
| **[BLE_MODUL_PROTOCOL.md](BLE_MODUL_PROTOCOL.md)** | **эфирные форматы устройств комплекта** (2.42-noname): кадры маяков/СИЗ/браслета/AVIS |
| **[BLE_MODULE_LOGIC.md](BLE_MODULE_LOGIC.md)** | **логика работы библиотеки BLE** (`Ble_vector.c/h`): инициализация, условный опрос, разбор ответов, статусы комплекта (`expected_mask`/`mac_missing`/`mac_not_cfg`), чек-лист правки модуля |
| **[ARCHITECTURE.md](ARCHITECTURE.md)** + `architecture.svg` | **блок-схема кода картинкой и таблицами**: потоки и чем они управляют, IRQ, периферия, карта памяти, сквозные цепочки и **список блоков, которых ещё нет** |
| `archive/FIX_REPORT.md` | история правок: разбор «зависания» в `tx_semaphore_get`, SPI-DMA, что проверено и причиной НЕ является. **Файла нет в репозитории** |
| `archive/AUDIO_MAP.md` | исторический справочник по фазам разработки. **Файла нет в репозитории** |

---

## Быстрый старт

1. **Настроить куб один раз** (чек-лист: `FLASHING.md` и `SYSTEM.md` раздел 9):
   SAI1 → Audio Frequency **44.1 kHz**, PC9 (SD_MODE) → output level **High**,
   SAI1_A DMA → Mode = **Circular** (уже в `.ioc`). Сгенерировать код.
2. **Собрать**: STM32CubeIDE, проект `VECTOR_STM32U575RGT`, конфигурация Debug.
   HAL, CMSIS и Middlewares (ThreadX) подтягиваются из репозитория CubeMX — в
   git их нет (`.gitignore`).
3. **Собрать образ звуков** (44.1 кГц):
   `python tools/pack_sounds.py tools/*.wav --out tools/sounds.bin`
   (подробно — `AUDIO.md` разделы 4 и 6).
4. **Прошить программатором** (`FLASHING.md`):
   * `sounds.bin` → внешняя flash MX25R6435F, адрес `0x00000000`
     (CubeProgrammer + external loader из `Tools/ExtLoader_MX25R64`);
   * прошивка MCU → внутренняя flash (CubeProgrammer или Run в IDE — сессию
     отладки потом закрыть).
5. **Терминал**: UART4 (PC10), 115200 8N1 — туда идёт лог (`VECTOR_LOG_UART 4`).
   При старте должны появиться строки `probe rc=0 jedec=c2 28 17` и
   `image ok=1 sounds=5`. Текст сообщений — латиница (терминал в CP1251
   показывает кириллицу кракозябрами).
6. **Управлять** из кода: `audio_play(SND_*)` (в очередь), `audio_play_now(SND_*)`
   (прервать текущий и сразу играть), `audio_stop()`, `audio_set_loop(1)`
   (повтор последнего звука). В тестовом режиме (`VECTOR_AUDIO_DEMO_KEYS 1`)
   PB1 листает все звуки образа, PB2 — стоп, PB3 — громкость.
7. **Диагностика**: структуры `audio_status` (всё состояние плеера),
   `demo_status` (кнопки), `tasks_status` (потоки прибора) и счётчики `sf_dbg_*`
   в Expressions; расшифровка — `AUDIO.md` раздел 7 и `SYSTEM.md` раздел 5. Модули BLE/LoRa/LTE/GPS
   лежат в `Core/VectorLib/Src/` и закрыты своими `CONFIG_*` в `config_device.h`
   (GPS включён — `CONFIG_GPS 1`; BLE/LoRa/LTE пока выключены).

Прошивка **не записывает** внешнюю flash никогда: ни при старте, ни по команде.
Образ звуков во внутренней flash MCU больше не линкуется (модуль
`audio_factory` удалён, экономия ~350 КБ flash и 115 КБ RAM).

---

## Все переключатели (`Core/VectorLib/Inc/vector_config.h`)

### Звук

| Макрос | По умолчанию | Смысл |
|---|---|---|
| `VECTOR_AUDIO_SELFTEST` | `0` | число писков при старте из внутренней flash, без RTOS (`0` = не проверять) |
| `VECTOR_AUDIO_BOOT_PLAY` | `0` | что сделать при старте: `0` ничего, `1` звук #0 **по кругу**, `2` звук #0 один раз, `3` только писк |
| `VECTOR_AUDIO_STREAM` | `1` | стриминг звука кусками через circular DMA: длина не ограничена, RAM 16 КБ. **Нужен Mode = Circular у GPDMA1 Channel11 в CubeMX** |
| `VECTOR_AUDIO_STREAM_CHUNK` | `4096` | сэмплов в половине буфера (93 мс при 44.1 кГц = запас на дозагрузку) |
| `VECTOR_AUDIO_STREAM_SMALLBUF` | `1` | буфер плеера = 2 куска (16 КБ); `0` — полный 131 КБ (нужен только без Circular в DMA) |
| `VECTOR_SF_READ_RETRY` | `3` | повторы сбойного чтения внешней flash (транзиенты под отладчиком), 1..16 |
| `VECTOR_SPI_LOG_READS` | `0` | `1` = печатать каждое большое чтение flash (`read 8192 b @… ok, 0 ms`) в INFO; при `0` та же строка уходит в DEBUG и терминал не забивает |
| `VECTOR_AUDIO_LOOP_PAUSE_MS` | `500` | пауза между повторами |
| `VECTOR_AUDIO_DEMO_KEYS` | `1` | `0` = кнопки отдаются рабочему коду, демо-модуль исчезает |
| `VECTOR_KEY_PRESSED_LEVEL` | `0` | активный уровень кнопки (при `GPIO_PULLUP` в кубе — 0) |
| `VECTOR_KEY_DEBOUNCE_MS` | `50` | антидребезг, свой отсчёт на каждую кнопку |
| `VECTOR_AUDIO_WAKE_TIMEOUT_MS` | `1000` | heartbeat потока плеера (`0` = ждать вечно) |

Частота дискретизации — `AUDIO_SAMPLE_RATE` в `audio_player.h` (**44100**),
должна совпадать с SAI1 в CubeMX и с `--rate` сборки образа.

Factory-переключателей (`VECTOR_AUDIO_FACTORY_*`) больше нет: образ звуков
пишет только программатор (`FLASHING.md`).

### Лог

| Макрос | По умолчанию | Смысл |
|---|---|---|
| `VECTOR_LOG_ENABLE` | `1` | `0` = лог вырезается из прошивки целиком (ни кода, ни строк) |
| `VECTOR_LOG_ITM` | `1` | вывод в ITM/SWO → консоль CubeIDE (нужен свободный PB3) |
| `VECTOR_LOG_UART` | `4` | вывод в UART: `0` выкл, `1/2/3/4` = USART1/2/3/UART4 |
| `VECTOR_LOG_LEVEL` | `2` | порог: 1 DEBUG, 2 INFO, 3 WARN, 4 ERROR (рантайм: `vlog_set_level`) |
| `VECTOR_LOG_MASK` | `0xFFFFFFFF` | какие модули печатать: SYS/FLASH/AUDIO/TASKS (рантайм: `vlog_set_mask`) |

### Прочее

| Макрос | По умолчанию | Смысл |
|---|---|---|
| `VECTOR_SPI_DMA` | `1` | большие чтения внешней flash по DMA (с автооткатом на опрос) |
| `VECTOR_SPI_DMA_MIN_LEN` / `_CHUNK` / `_TMO_MS` | `1024` / `32768` / `250` | порог, размер куска, таймаут куска |
| `VECTOR_EXT_LOCK_READ_MS` / `_WRITE_MS` | `250` / `0` | ожидание мьютекса внешней flash: чтения (ограниченно) / записи (0 = try-lock, занято → `EXT_BUSY`, повтор позже). Стирания под звук откладываются — «окно тишины» |
| `VECTOR_DBG_FREEZE_TICK` | `1` | замораживать тайм-базу HAL (TIM6), пока ядро стоит под отладчиком |

### Потоки прибора (`Core/VectorLib/Src/main_vector.c`)

| Макрос | По умолчанию | Смысл |
|---|---|---|
| `VECTOR_TASKS_ENABLE` | `1` | `0` = потоки прибора не создаются, вызовы вырождаются в макросы |
| `VECTOR_TASKS_RECEIVER_PRIORITY` / `_STACK` | `12` / `2048` | поток приёма/парсинга UART (Audio = 10, LVGL = 15) |
| `VECTOR_TASKS_RECEIVER_DELAY_MS` | `10` | пауза между проходами потока приёма (тик RTOS = 10 мс) |
| `VECTOR_TASKS_MEASURE_PRIORITY` / `_STACK` | `13` / `4096` | поток периодики прибора (+ `Vector_Options_System()` каждый проход) |
| `VECTOR_TASKS_MEASURE_DELAY_MS` | `50` | пауза между проходами потока измерений |
| `VECTOR_TASKS_BLE_PRIORITY` / `_STACK` / `_DELAY_MS` | `11` / `2048` / `5` | поток «BLE Task» — создаётся только при `CONFIG_BLE`: `Ble_Run()` + `Ble_Receive()` (заглушка) |
| `VECTOR_TASKS_LORA_PRIORITY` / `_STACK` / `_DELAY_MS` | `12` / `2048` / `10` | поток «LoRa Task» — только при `CONFIG_LORA`: `Lora_Run()` (приём `Lora_Receive()` — в receiver) |
| `VECTOR_TASKS_LTE_PRIORITY` / `_STACK` / `_DELAY_MS` | `12` / `2048` / `50` | поток «LTE Task» — только при `CONFIG_G4`: `Lte_Run()` (приём `Lte_Receive()` — в receiver); NB-IoT добавится аналогично |

### Экран TFT (ST7789P3 172×320, SPI2 + DMA) и датчики

| Макрос | По умолчанию | Смысл |
|---|---|---|
| `VECTOR_LCD_USE_LVGL` | `1` | `0` = экран без LVGL (`TFT_Init`/`TFT_Fill`/`TFT_Test` работают сами) |
| `VECTOR_LCD_SWAP_RGB565` | `1` | менять байты пикселя перед выдачей (LVGL little-endian → ST7789 big-endian) |
| `VECTOR_LCD_SPI_TIMEOUT_MS` | `200` | таймаут передачи и ожидания свободного порта экрана |
| `VECTOR_SCREEN_ROTATION` | `1` | крутить экран по 6D-ориентации LIS3DH (`ACCEL_INT`, PC11) |
| `VECTOR_BME_CALIBRATION` | `0` | калибровка температуры BME280 с записью во flash (пока выключена) |
| `CONFIG_TYPE_LCD_TFT` / `CONFIG_MODEL_LCD` | `1` / `0` | в `config_device.h`: 0 = экран выкл, 1 = драйвер панели TFT, 2 = слой индикации Avis; 0 = ST7789P3 172×320 |
| `CONFIG_BME` / `CONFIG_LIS3DH` / `CONFIG_MAX17048` / `CONFIG_GPS` | `1` | в `config_device.h`: микросхема компилируется и опрашивается |

Модули внутри потока закрыты своими `CONFIG_*` из `config_device.h`: `CONFIG_UART` (COM),
`CONFIG_LORA`, `CONFIG_BLE`, `CONFIG_G4`/`CONFIG_G2` (LTE), `CONFIG_GPS` — как в `Avis_main.c`.

---

## Время и таймеры

Три источника времени, каждый для своего (подробно — `SYSTEM.md`, раздел 7):

| Чем | Разрешение | Когда |
|---|---|---|
| `VTICK_MS()` / `VTICK_ELAPSED_MS()` | 10 мс | **единственный** способ читать время в приложении (тик ThreadX = SysTick, 100 Гц) |
| `VTICK_SLEEP_MS()` | 10 мс | сон потока (`tx_thread_sleep`, CPU не грузит) |
| `VTICK_MS2TICKS()` | — | мс → тики для `tx_semaphore_get` |
| число проходов цикла | — | ограничение времени **до планировщика**, где тика RTOS нет (`wait_busy`, `audio_selftest`) |
| `HAL_GetTick()` | 1 мс | **в нашем коде не используется вовсе**; остался только внутри HAL-драйверов (тайм-база TIM6) |
| `timer.flag_1ms/10ms/100ms/1s` | 1 мс / 1 с | **такты прибора**: поток читает флаг и сам его сбрасывает — `if (timer.flag_1s) { timer.flag_1s = 0; ... }` (ставит `Timer_Tick_1ms()`, TIM3 1 кГц) |
| `START_TIMER` / `TEST_TIMER` / `RESET_TIMER` | 1 мс | миллисекундные таймеры прибора (`countdown_time[]`, ID — `TIMER_*` в `shared_types.h`) |
| `START_TIMER_RTC` / `TEST_TIMER_RTC` / `RESET_TIMER_RTC` | 1 с | то, что должно идти и во сне: период передачи LoRa/BLE, мото-часы (`countdown_time_rtc[]`, ID — `TIMER_RTC_*`, длительности — `TIME_RTC_*`) |
| `RTC wakeup` | 1 с | источник секундного такта: `HAL_RTCEx_WakeUpTimerEventCallback` → `Timer_Tick_1s()` |

Обслуживание таймеров целиком в `main_vector.c`: `Timer_Tick_1ms()` зовётся из
`main.c` (`HAL_TIM_PeriodElapsedCallback`, ветка TIM3), `Timer_Tick_1s()` — из
`stm32u5xx_it.c` (колбэк RTC); в CubeMX-файлах по одной строке. Экземпляры
`timer`, `countdown_time`, `countdown_time_rtc` — `volatile`, объявления в
`shared_types.h`.

Подробно — `SYSTEM.md`, раздел 7.

---

## Правила правки кода

* Файлы `Core/Src/*.c` и `AZURE_RTOS/App/*` генерирует CubeMX — правки только
  внутри `/* USER CODE BEGIN ... */`, иначе потеряются при перегенерации.
  Конфигурация периферии — **только в CubeMX** (список: `SYSTEM.md` раздел 9).
* Весь наш код — в `Core/VectorLib/**`. Переключатели — только в
  `vector_config.h`, не размазывать по модулям.
* Из ISR допустимы только неблокирующие вызовы: `tx_queue_send(TX_NO_WAIT)`,
  `tx_semaphore_put`, флаги и счётчики. Лог из ISR отбрасывается.
* Время — только через `vector_tick.h` (`VTICK_*`), `HAL_GetTick`/`HAL_Delay` в
  модули не тащить.
* У каждой функции — комментарий: что делает, в каком контексте
  (init / поток / ISR), что возвращает.
* Строки лога — только ASCII (латиница), иначе в терминале CP1251 кракозябры.
* Внешнюю flash из прошивки — только через `extstore` (`ext_read/ext_write/
  ext_erase_sector`); образ SOUNDS целиком принадлежит программатору.
* Конфигурация прибора и журнал событий — `Config_save_read.c`:
  `SNS_CFG` → `cfg_save/cfg_load` (страница с несколькими копиями записей,
  CRC; явный `addr` области: рабочий конфиг 0x400000, заводской
  0x401000), журнал → кольцо LOG 0x402000, 2 МБ (слоты 64 Б,
  `log_read`/`log_find_by_time`), указатели архива
  `Config_archive.CurrentAddrFile/BegginAddrFile` → отдельная страница-кольцо
  LOG_PTR 0x602000 (сохранение после каждой записи журнала —
  `log_ptr_save/load`); заводские данные
  (калибровка/бренд/AppKey) — внутренняя flash, страница 0x080FE000
  (`.ld`: FLASH 1016K).
  Писать во flash можно только из потока `Measure Task`
  (`Vector_Run_Pre_Init` / `Vector_RunFlashMemory`) и только в «окно тишины»:
  пока звучит звук, запись откладывается (флаги живут), стирания не стартуют
  (`EXT_BUSY` → повтор на следующем проходе).
