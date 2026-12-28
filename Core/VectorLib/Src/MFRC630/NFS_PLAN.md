# NFS_PLAN — Чтение MAC-адреса маячка MK01A_Beacon через NFC (CLRC66301)

## Статус

✅ **Реализовано.** Файлы `Nfs_vector.h` и `Nfs_vector.c` готовы, сборка проходит.
Модуль не подключён к меню (вызов `nfs_vector_read_mac()` из меню — следующий шаг).

## Кратко о `Nfs_vector.c` (465 строк)

Модуль читает MAC-адрес BLE-маячка MK01A_Beacon через NFC-трансивер CLRC66301:
1. **Инициализация** — проверка чипа по регистру Version (0x7F), SoftReset, настройка ISO14443A 106 kbps.
2. **Обнаружение** — цикл WUPA 0x52 с передёргиванием RF-поля (маяк спит в System OFF, пробуждение 50–250 мс).
3. **Чтение Type 2** — READ 0x30 страниц тега NTAG215 без аутентификации, с повторами при ошибках I2C.
4. **Парсинг NDEF** — поиск TLV 0x03, MIME `application/vnd.moko.bcn`, валидация кадра BCNB v3.
5. **CRC16-CCITT-FALSE** — проверка контрольной суммы поверх payload.
6. **Сохранение MAC** — 6 байт из payload[6..11], старый MAC не затирается при ошибке.
7. **Диагностика** — `nfs_vector_dbg` (polls/atqa_ok/select_ok/read_fail/format_fail/crc_fail/mac_zero/ok) для отладчика.

## Источники истины

- `docs/NFC_CONFIG_PROTOCOL.json` — формат пакета маячка (payload_layout, crc, readback_rules);
- `docs/NFC_CONFIG_PROTOCOL.md` — текстовая спецификация протокола BCNB v3;
- `Core/VectorLib/Src/MFRC630/mfrc630.h`, `mfrc630_def.h`, `mfrc630.c` — драйвер NFC-трансивера CLRC66301 (I2C).

## Архитектура

### Шина связи

CLRC66301 подключён по I2C (адрес 0x50 при ADR0=0). Драйвер `mfrc630` **уже содержит**
I2C-обёртку:

| Функция драйвера | Назначение |
|---|---|
| `mfrc630_i2c_write_reg(reg, val)` | Запись одного регистра |
| `mfrc630_i2c_read_reg(reg, &val)` | Чтение одного регистра |
| `mfrc630_i2c_write_fifo(data, len)` | Запись данных в FIFO (0x05) |
| `mfrc630_i2c_read_fifo(rx, len)` | Чтение данных из FIFO |
| `mfrc630_read_reg(reg)` | Высокоуровневое чтение регистра |
| `mfrc630_write_reg(reg, val)` | Высокоуровневая запись регистра |
| `mfrc630_cmd_transceive(data, len)` | Передача + приём (TRANSCEIVE) |
| `mfrc630_iso14443a_WUPA()` | WUPA 0x52 → ATQA |
| `mfrc630_iso14443a_select(uid, sak)` | Антиколлизия + SELECT → UID, SAK |
| `mfrc630_flush_fifo()` | Очистка FIFO |
| `mfrc630_fifo_length()` | Длина данных в FIFO |
| `mfrc630_irq0()` / `mfrc630_irq1()` | Прочитать флаги IRQ |
| `mfrc630_clear_irq0()` / `mfrc630_clear_irq1()` | Очистить флаги IRQ |

`Nfs_vector` использует **только** эти функции. Не создаём новых обёрток поверх I2C.

### Контекст вызова

Библиотека вызывается из **потока меню** (не ISR, не до планирователя). Все функции
могут блокироваться (ожидание таймера, опрос IRQ). Динамического выделения нет —
всё через статические буферы.

## API (`Nfs_vector.h`)

```c
#ifndef NFS_VECTOR_H
#define NFS_VECTOR_H

#include <stdint.h>
#include <stdbool.h>

/* Статусы */
typedef enum {
    NFS_OK = 0,         /* Успешно: MAC считан и валиден */
    NFS_ERR_NO_TAG,     /* Тег не найден (таймаут / нет ответа на WUPA) */
    NFS_ERR_UID,        /* UID не 4 байта (не Type 2) */
    NFS_ERR_READ,       /* Ошибка чтения страниц */
    NFS_ERR_FORMAT,     /* Неверный формат кадра (magic/version/device_type) */
    NFS_ERR_CRC,        /* CRC16 не совпадает */
    NFS_ERR_MAC_ZERO,   /* MAC состоит из одних нулей */
    NFS_ERR_TIMEOUT     /* Превышен таймаут опроса */
} nfs_vector_status_t;

const char *nfs_vector_status_str(nfs_vector_status_t status);

/* Инициализация */
nfs_vector_status_t nfs_vector_init(void);

/* Чтение MAC по запросу */
nfs_vector_status_t nfs_vector_read_mac(uint32_t timeout_ms);

/* Доступ к считанному MAC */
extern uint8_t nfs_vector_mac[6];       /* Актуальный MAC (MSB first) */
bool nfs_vector_has_valid_mac(void);     /* true если MAC успешно считан */
bool nfs_vector_get_mac(uint8_t out_mac[6]); /* Копирует MAC, возвращает true если валиден */
void nfs_vector_mac_to_str(const uint8_t mac[6], char out[13]); /* "C123456789AB" */

#endif /* NFS_VECTOR_H */
```

## Алгоритм `nfs_vector_read_mac()`

### Шаг 1: Активация RF

1. `mfrc630_cmd_idle()` — переход в idle.
2. Настроить протокол ISO14443A 106 kbps:
   - `mfrc630_AN1102_recommended_registers(MFRC630_PROTO_ISO14443A_106_MILLER_MANCHESTER)`
3. Включить RF-поле (настройка `DRVMOD`, `TXAMP` — регистры 0x28, 0x29).

### Шаг 2: Обнаружение тега (WUPA + антиколлизия)

Цикл с интервалом ~40–50 мс в пределах `timeout_ms`:

1. `mfrc630_iso14443a_WUPA()` → ожидаем ATQA = `0x04 0x00` (Type 2 / NTAG215).
2. Если ATQA получен: `mfrc630_iso14443a_select(uid, &sak)` → ожидаем `uid_len == 4`
   (Type 2 = 4 байта UID, один каскад), `sak == 0x08` (NTAG21x).
3. Если UID = 4 — тег активирован, переходим к чтению.
4. Если нет — ждать ~40–50 мс, повторить.

> **Важно:** маячок MK01A_Beacon может спать в System OFF и просыпаться по NFC-полю.
> Время пробуждения — 50–250 мс. Поэтому цикл WUPA должен быть достаточно длинным
> (timeout_ms ≥ 300 мс).

### Шаг 3: Чтение user-памяти (без аутентификации)

Type 2 (NTAG215) **не требует аутентификации**. Читаем напрямую:

1. Страница 0–3: CC (Capability Container) — `E1 10 7B 00`. Проверяем, что тег — Type 2.
2. Страница 4+: читаем блоками по 4 страницы (команда READ 0x30) от страницы 4 до страницы 31.
   - Минимум: страницы 4–31 (~105 байт payload), чтобы собрать полный NDEF-кадр.
   - Команда READ: `mfrc630_cmd_transceive([0x30, page_addr], 2)`, затем
     `mfrc630_fifo_length()` + `mfrc630_read_fifo(rx, len)`.

### Шаг 4: Парсинг NDEF TLV и валидация кадра BCNB

Собираем payload из прочитанных страниц. NDEF-кадр на странице 4+:

```
[стр 4+] TLV-тип 0x03 (END или TLV) → длина → NDEF-запись:
  D2 (SR+TNF=2) TYPE_LEN=0x18 PAYLOAD_LEN=(16+L)
  "application/vnd.moko.bcn" (24 байта)
  BCNB-payload (16+L байт)
```

Валидация BCNB-payload (по `NFC_CONFIG_PROTOCOL.json` payload_layout):

1. `len >= 16`
2. `payload[0..3] == "BCNB"` (`42 43 4E 42`)
3. `payload[4] == 0x03` (версия 3)
4. `payload[5] == 0x01` (device_type = MK01A_Beacon)
5. `payload[6..11]` — MAC (6 байт, MSB first), не все нули
6. `L = (payload[13] << 8) | payload[12]` (uint16_le, tlv_length)
7. `len == 16 + L` (payload_len == 16 + tlv_length)
8. CRC16-CCITT-FALSE поверх `payload[0 .. 14+L]`:
   - poly `0x1021`, init `0xFFFF`, refin=false, refout=false, xorout=0
   - `crc = le16(payload[14+L .. 15+L])`
   - Проверить: `crc16_ccitt(payload[0..13+L]) == crc`

### Шаг 5: Сохранение MAC

При успехе:
- Копируем `payload[6..11]` в `nfs_vector_mac`
- Ставим флаг валидности

При ошибке или таймауте: **старый валидный MAC не затирается**.

### Шаг 6: Закрытие сеанса

**НЕ отправляем HALT** — Type 2 (NTAG215) не поддерживает команду HALT (0x50 0x00).
Вместо этого:

1. `mfrc630_cmd_idle()` — переходим в idle.
2. Выключить RF-поле (сбросить биты `DRVMOD` / `TXAMP`).

Маячок возвращается в сон, батарея не сажается.

## CRC16-CCITT-FALSE (эталон)

```c
static uint16_t crc16_ccitt(const uint8_t *data, uint16_t len) {
    uint16_t crc = 0xFFFF;
    for (uint16_t i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (uint8_t j = 0; j < 8; j++) {
            crc = (crc & 0x8000) ? (crc << 1) ^ 0x1021 : (crc << 1);
        }
    }
    return crc;
}
```

## Структуры данных

```c
/* Nfs_vector.c */
static uint8_t nfs_vector_mac[6];           /* Актуальный MAC */
static bool nfs_vector_mac_valid = false;   /* Флаг валидности */
```

## Требования к коду

- C99, без `malloc`/`free`
- Без небезопасного приведения `uint8_t*` к `uint16_t*` (собирать LE16 побайтово)
- Комментарии на русском: назначение, контекст (init/поток), возвращаемое значение
- `#include "Nfs_vector.h"` — точный регистр имени файла
