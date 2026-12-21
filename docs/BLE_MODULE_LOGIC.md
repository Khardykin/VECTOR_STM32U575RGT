# Логика работы библиотеки BLE с модулем MK01 (VECTOR)

> Описание логики работы модуля `Core/VectorLib/Src/Ble_vector.c` /
> `Core/VectorLib/Inc/Ble_vector.h` — как прибор (хост) управляет BLE-модулем
> и опрашивает устройства комплекта. Актуальная редакция протокола модуля —
> **2.42-noname** (`docs/BLE_MODUL_UART_PROTOCOL.md`, `docs/BLE_MODUL_PROTOCOL.md`).

---

## Роль

Прибор VECTOR (STM32U575RGT, ThreadX) — **хост (мастер)** по UART 115200 8N1;
BLE-модуль MK01 (Connector) — **исполнитель**: он сканирует эфир, ведёт списки
устройств и хранилища, отвечая на AT-команды. Сам прибор в эфир не вещает
(payload-реклама не используется), connectable-реклама/DFU — только по явным
командам.

## Источники истины

- `docs/BLE_MODUL_UART_PROTOCOL.md` — AT-протокол: команды, ответы, коды
  ошибок (`ERROR,2` нечего читать, `ERROR,12` список полон, `ERROR,16` занято,
  `ERROR,22` не число/диапазон, `ERROR,134` команды больше нет).
- `docs/BLE_MODUL_PROTOCOL.md` — эфирные форматы устройств комплекта.
- `docs/MODEM_SPEC.md` — состояния модуля (CONFIG/SLEEP/DFU).

## Состав комплекта (что прибор опрашивает)

| Устройство | Где MAC | Сколько | Как читается данные |
|---|---|---|---|
| Маяки (Eddystone-UID) | `Config_ble.beacon[0..1]` (namespace 10 Б, `AT+NID`) | до 2 namespace | `AT+SCAN?` → строки `+BEACON` |
| Метка СИЗ | `Config_ble.slot[2..9]` (`AT+PPEMAC`) | **строго 8** | `AT+SCAN?` → строки `+PPE` |
| Браслет-пульсометр | `Config_ble.slot[1]` (`AT+PULSEMAC`) | 1 | `AT+PULSEDATA=0` (чтение-со-стиранием) |
| Газоанализатор AVIS | `Config_ble.slot[0]` (`AT+GASMAC`) | 1 | `AT+GASDATA=0` (чтение-со-стиранием) |

Позиционная таблица модуля `ble_mac_table[SNS_BLE_COUNT=10]`:
slot0 = ГА, slot1 = браслет, slot2..9 = СИЗ. Пустой слот = MAC из нулей.
Маяки в MAC-таблицу НЕ входят (только namespace через `AT+NID`).

## Инициализация (`Ble_Init`)

1. WAKE: 1 байт по UART → пауза 50 мс (модуль из SLEEP просыпается любым
   байтом, байт отбрасывается).
2. `AT` → `OK` (нет ответа — инициализация не завершена, повтор по таймеру).
3. Загрузка таблиц из конфига (`Ble_Table_LoadFromConfig` / тестовые MAC при
   `BLE_TEST_STATIC_MACS=1`).
4. Синхронизация списков модуля (CLEAR + ADD):
   - `AT+GASMAC=CLEAR` → `AT+GASMAC=ADD:<mac>` (если MAC ГА введён);
   - `AT+PULSEMAC=CLEAR` → `ADD:` (если MAC браслета введён);
   - `AT+PPEMAC=CLEAR` → `ADD:` × N (все введённые MAC СИЗ);
   - `AT+NID=CLEAR` → `AT+NID=ADD:<nid>` × N (все валидные namespace).
5. Условный опрос данных (`Ble_MsdDataGet`).

Слотовый канал `AT+MACSET`/`AT+MSDGETALL` **не использовать** — снят из
прошивки модуля в 2.41-nomsdchannel (ответ `ERROR,134`).

## Условный опрос (`Ble_MsdDataGet`, период `Config_ble.poll_period_s`)

Опрашиваем ТОЛЬКО то, что введено в конфиге:

- `AT+SCAN?` — если введён **хотя бы один** namespace маяков (`AT+NID`)
  **ИЛИ** хотя бы один MAC СИЗ. SCAN объединяет маяки и СИЗ в одном ответе —
  условие общее (ИЛИ), раздельных команд нет.
- `AT+PULSEDATA=0` — если введён MAC браслета (slot1).
- `AT+GASDATA=0` — если введён MAC ГА (slot0).

Ничего не введено → ни одной команды (модуль не дёргаем).

## Разбор ответов

- `AT+SCAN?`: строки `+BEACON,addr=..,rssi=..,age=..,uid=..,payload=-`
  (маяки: ShortID из `shortid=0x..`) и `+PPE,addr=..,rssi=..,uid=..,payload=<hex>`
  (СИЗ: сверка MAC с таблицей slot2..9, manufacturer data 3 Б без Company ID:
  тип/серийник LE/заряд). Поля `name=` БОЛЬШЕ НЕТ (2.42-noname). После ответа
  модуль СТИРАЕТ буфер маяков и таблицу СИЗ — накопление начинается заново.
- `AT+PULSEDATA=0` / `AT+GASDATA=0`: метаданные слота + строки `data=<hex>`
  (по 64 байта); из hex выделяется AD-структура 0xFF (manufacturer data без
  Company ID): браслет — 5 Б (sid LE, charge, pulse, spo2/flags),
  AVIS — `str_ble_data_set_t` ver 3 (шапка + 6 Б на канал). Чтение СТИРАЕТ слот.
- Финал ответа: `OK` или `ERROR,<errno>`; `ERROR,2` (нечего читать) — не ошибка
  обмена, просто данных нет.

## Статусы комплекта (три разные маски)

- `expected_mask` (`Ble_ExpectedDevices`) — устройства, чьи MAC **введены**
  (состав «что должны видеть»). Alert объединяет с `Devices_Expected`.
- `mac_missing` (`Ble_GetMacMissingMask`) — из **введённых** MAC кого
  **не обнаружено** (данные не свежи, TTL `BLE_TELEMETRY_TTL_MS` = 120 с) →
  биты `ST_COMMON_BIT_NO_GAS/NO_PPE/NO_BRACELET` (тревоги Alert).
  Бит выставляется только если MAC устройства введён.
- `mac_not_cfg` (`Ble_GetMacNotCfgMask`) — статус **«MAC не введён»** (НЕ
  ошибка, тревогу не поднимает; задел под будущие алгоритмы):
  - ГА — slot0 пуст;
  - браслет — slot1 пуст;
  - СИЗ — введено **не все 8** MAC (комплект строго из 8 меток; неполный
    ввод — штатная ситуация).
  В LoRa-кадре `ppe_presence` (BIT 7) побитово показывает присутствующие
  СИЗ: нулевой бит = либо MAC не введён, либо нет ответа.

## Контексты и ограничения (правила проекта)

- Всё в потоке **BLE Task** (`Ble_Run`, ритм 5 мс); AT-цикл блокирующий
  (ожидание ответа до 300 мс на команду) — не выносить в ISR/другие потоки.
- Транспорт: ring `InputBuffer[TYPE_BLE]` (пишет ISR USART3); читает ТОЛЬКО
  `Ble_TransmitReceive`; публичный `Ble_Receive()` — пустой.
- Мосты (п.66): вход `Ble_UpdateInputData()` / выход
  `Ble_Control_States_Update()` — единственные точки чтения/записи внешних
  структур; публикация `ble_state.stg` → `Ble_telemetry` под `TX_DISABLE`
  целым снимком; `StateErr` — RMW под `Sys_Cfg_Lock`.
- Динамической памяти нет; буферы статические (`ble_state.string[520]`,
  `buffer_uart.receive[4096]`); размеры массивов контролировать строго.
- Ошибка обмена: 3 серии подряд без ответа → `flag_err` →
  `ST_COMMON_BIT_ERR_BLE`; инициализация повторяется по INIT-таймеру.
- Сон/DFU модуля: `AT+SLEEP` (выход — любой байт), `AT+DFU` (UART мёртв,
  все настройки стираются). Штатный `Ble_DeInit` — `AT+SLEEP` + переинит UART.

## Чек-лист правки модуля

1. Новая команда — добавить в `BLE_CMD_t` И `str_BLE_CMD[]` синхронно
   (индекс = позиция в массиве).
2. Устройства/периоды — только через `Config_ble` (конфигуратор пишет окно
   COM 0x0100..), не хардкодить.
3. После изменения списка MAC/namespace — синхронизация CLEAR+ADD в модуль
   (`ble_sync_*`), флаг dirty сбрасывать.
4. Статусы «нет X» поднимает только `mac_missing` (введён, но не видно);
   `mac_not_cfg` — отдельный инфо-статус, в тревоги не включать.