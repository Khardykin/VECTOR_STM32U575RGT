#!/usr/bin/env python3
"""
apply_p2.py — Патч для исправления ошибок компиляции в модуле BLE (Ble_vector.h / Ble_vector.c)
Исправляет:
1. Отсутствие констант CMD_BLEADDR и CMD_ADVBLENAMESET в enum.
2. Отсутствие строк в str_BLE_CMD[].
3. Ошибки 'implicit declaration' и 'static declaration follows non-static' (добавлены прототипы).
4. Ошибки с отбрасыванием 'const' и 'unused variable' warnings.
"""

import os
import sys

def patch_file(path, replacements):
    if not os.path.exists(path):
        print(f"[ERROR] Файл не найден: {path}")
        sys.exit(1)

    with open(path, "r", encoding="utf-8") as f:
        content = f.read()

    original = content
    for old, new in replacements:
        if old not in content:
            print(f"[WARN] Паттерн не найден в {os.path.basename(path)}, пропускаем (возможно уже применено):")
            print(f"  '{old[:60]}...'")
            continue
        content = content.replace(old, new)
        print(f"[OK] Применен патч в {os.path.basename(path)}: '{old[:60]}...'")

    if content == original:
        print(f"[SKIP] Файл {os.path.basename(path)} не изменился.")
    else:
        with open(path, "w", encoding="utf-8") as f:
            f.write(content)
        print(f"[SAVED] {path}")

if __name__ == "__main__":
    # --- Патч Ble_vector.h ---
    h_path = "Core/VectorLib/Inc/Ble_vector.h"
    h_replacements = [
        (
            "	CMD_DFU,\n	CMD_COUNT,",
            "	CMD_DFU,\n	CMD_BLEADDR,\n	CMD_ADVBLENAMESET,\n	CMD_COUNT,"
        )
    ]
    patch_file(h_path, h_replacements)

    # --- Патч Ble_vector.c ---
    c_path = "Core/VectorLib/Src/Ble_vector.c"
    
    # 1. Добавление строк в str_BLE_CMD
    str_cmd_old = """		"AT+DFU",				// Режим прошивки модуля
};"""
    str_cmd_new = """		"AT+DFU",				// Режим прошивки модуля
		"AT+BLEADDR?",			// Запрос MAC-адреса
		"AT+ADVBLENAMESET=",	// Задать имя сети
};"""

    # 2. Добавление прототипов (forward declarations)
    # Ищем место сразу после объявления буфера
    fwd_old = """static buffer_uart_ble_t buffer_uart_ble = {{0}, 0, 0};"""
    fwd_new = """static buffer_uart_ble_t buffer_uart_ble = {{0}, 0, 0};

static void ble_parse_msd_slot_tlv(const uint8_t *raw, uint16_t raw_len);
static void ble_parse_beacon_line(const char *line);
static void Ble_ParsePacket(const uint8_t *raw, uint16_t len);
"""

    # 3. Исправление const и неиспользуемых переменных
    const_replacements = [
        ("		uint8_t *rec = &raw[pos + 2u];", "		const uint8_t *rec = &raw[pos + 2u];"),
        ("			uint8_t *payload = (len > 4u) ? &rec[4] : NULL;", "			const uint8_t *payload = (len > 4u) ? &rec[4] : NULL;"),
        ("		uint8_t slot = raw[pos];", "		uint8_t slot = raw[pos]; (void)slot;"),
        ("			uint8_t status  = rec[0];", "			uint8_t status  = rec[0]; (void)status;"),
        ("			int8_t  rssi    = (int8_t)rec[1];", "			int8_t  rssi    = (int8_t)rec[1]; (void)rssi;"),
        ("			uint16_t age_sec = (uint16_t)(rec[2] | ((uint16_t)rec[3] << 8));", "			uint16_t age_sec = (uint16_t)(rec[2] | ((uint16_t)rec[3] << 8)); (void)age_sec;"),
        ("static uint16_t ble_rx_raw_len = 0;", "// static uint16_t ble_rx_raw_len = 0;")
    ]

    c_replacements = [(str_cmd_old, str_cmd_new), (fwd_old, fwd_new)] + const_replacements
    patch_file(c_path, c_replacements)

    print("\nГотово! Теперь попробуйте собрать проект (Build).")