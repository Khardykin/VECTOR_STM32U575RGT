/**
  ******************************************************************************
  * @file    mfrc630.h
  * @author  VECTOR Project
  * @brief   Заголовочный файл драйвера NFC-трансивера NXP CLRC66301 (I2C)
  *
  *          Трансивер CLRC66301 подключён по I2C (адрес 0x28 / 0x50 8-бит).
  *          I2C-протокол:
  *            - Запись регистра: START → addr+W → reg → data... → STOP
  *            - Чтение регистра: START → addr+W → reg → START → addr+R → data... → STOP
  *            - Запись в FIFO:  START → addr+W → 0x05 → data... → STOP
  *            - Чтение из FIFO: START → addr+W → 0x05 → START → addr+R → data... → STOP
  *
  *          Все функции взаимодействия с чипом реализованы в mfrc630.c.
  *          Для переопределения I2C-хендла и адреса используйте макросы:
  *            #define MFRC630_I2C_HANDLE   (&hi2c1)
  *            #define MFRC630_I2C_ADDR     0x50
  ******************************************************************************
  */

#ifndef MFRC630_H_
#define MFRC630_H_

#include <stdint.h>
#include "mfrc630_def.h"

/* Печать драйвера по умолчанию молчит (vlog не поддерживает %hhX/%02X). */
#ifndef MFRC630_PRINTF
#define MFRC630_PRINTF(...)  ((void)0)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------------------
 * Конфигурация I2C (переопределите при необходимости)
 * ------------------------------------------------------------------------ */
#ifndef MFRC630_I2C_ADDR
#define MFRC630_I2C_ADDR   0x50    /* 8-бит: 0x28<<1, ADR0=0; 0x52 при ADR0=1 */
#endif
#ifndef MFRC630_I2C_TIMEOUT_MS
#define MFRC630_I2C_TIMEOUT_MS  50
#endif

/* ---------------------------------------------------------------------------
 * Вспомогательные I2C-функции (реализация в mfrc630.c)
 * ------------------------------------------------------------------------ */

/*!
  @brief Запись одного регистра (I2C).
  @param reg  Адрес регистра (0x00..0x7F).
  @param val  Записываемое значение.
  @return 0 — успех, -1 — ошибка I2C.
 */
int mfrc630_i2c_write_reg(uint8_t reg, uint8_t val);

/*!
  @brief Чтение одного регистра (I2C).
  @param reg  Адрес регистра.
  @param val  Указатель на буфер для чтения.
  @return 0 — успех, -1 — ошибка I2C.
 */
int mfrc630_i2c_read_reg(uint8_t reg, uint8_t* val);

/*!
  @brief Запись данных в FIFO (I2C).
  @param data  Указатель на данные.
  @param len   Количество байт.
  @return 0 — успех, -1 — ошибка I2C.
 */
int mfrc630_i2c_write_fifo(const uint8_t* data, uint16_t len);

/*!
  @brief Чтение данных из FIFO (I2C).
  @param rx    Буфер для чтения.
  @param len   Количество байт.
  @return 0 — успех, -1 — ошибка I2C.
 */
int mfrc630_i2c_read_fifo(uint8_t* rx, uint16_t len);

/* ---------------------------------------------------------------------------
 * Основные функции взаимодействия с чипом
 * ------------------------------------------------------------------------ */

/*!
  @brief Чтение регистра чипа.
  @param reg  Адрес регистра.
  @return Значение регистра.
 */
uint8_t mfrc630_read_reg(uint8_t reg);

/*!
  @brief Запись в регистр чипа.
  @param reg  Адрес регистра.
  @param val  Записываемое значение.
 */
void mfrc630_write_reg(uint8_t reg, uint8_t value);

/*!
  @brief Запись нескольких регистров подряд.
  @param reg    Стартовый адрес регистра.
  @param values Массив значений.
  @param len    Количество регистров.
 */
void mfrc630_write_regs(uint8_t reg, const uint8_t* values, uint8_t len);

/*!
  @brief Запись данных в FIFO (регистр 0x05).
  @param data Указатель на данные.
  @param len  Количество байт.
 */
void mfrc630_write_fifo(const uint8_t* data, uint16_t len);

/*!
  @brief Чтение данных из FIFO (регистр 0x05).
  @param rx   Буфер для чтения.
  @param len  Количество байт.
 */
void mfrc630_read_fifo(uint8_t* rx, uint16_t len);

/* ---------------------------------------------------------------------------
 * Команды чипа
 * ------------------------------------------------------------------------ */

/*!
  @brief Сброс FIFO.
 */
void mfrc630_flush_fifo();

/*!
  @brief Получить длину данных в FIFO.
  @return Количество байт в FIFO.
 */
uint16_t mfrc630_fifo_length();

/*!
  @brief Очистить флаги прерывания IRQ0.
 */
void mfrc630_clear_irq0();

/*!
  @brief Очистить флаги прерывания IRQ1.
 */
void mfrc630_clear_irq1();

/*!
  @brief Прочитать регистр IRQ0.
  @return Значение регистра MFRC630_REG_IRQ0.
 */
uint8_t mfrc630_irq0();

/*!
  @brief Прочитать регистр IRQ1.
  @return Значение регистра MFRC630_REG_IRQ1.
 */
uint8_t mfrc630_irq1();

/*!
  @brief Перейти в idle-режим.
 */
void mfrc630_cmd_idle();

/*!
  @brief Выполнить команду TRANSCEIVE (передача + приём).
  @param data Данные для передачи.
  @param len  Количество байт.
 */
void mfrc630_cmd_transceive(const uint8_t* data, uint16_t len);

/*!
  @brief Загрузить протокол из EEPROM.
  @param rx Протокол для приёма.
  @param tx Протокол для передачи.
 */
void mfrc630_cmd_load_protocol(uint8_t rx, uint8_t tx);

/* ---------------------------------------------------------------------------
 * ISO/IEC 14443-3A
 * ------------------------------------------------------------------------ */

/*!
  @brief Отправить REQA (0x26) — запрос карт в режиме IDLE.
  @return ATQA (2 байта) или 0 при ошибке.
 */
uint16_t mfrc630_iso14443a_REQA();

/*!
  @brief Отправить WUPA (0x52) — пробуждение карт в режиме IDLE/HALT.
  @return ATQA (2 байта) или 0 при ошибке.
 */
uint16_t mfrc630_iso14443a_WUPA();

/*!
  @brief Выполнить процедуру SELECT (антиколлизия) для ISO14443A.
  @param uid  Массив UID (до 10 байт).
  @param sak  Указатель на SAK-байт.
  @return Длина UID в байтах (4, 7, 10) или 0 при ошибке.
 */
uint8_t mfrc630_iso14443a_select(uint8_t* uid, uint8_t* sak);

/* ---------------------------------------------------------------------------
 * Утилиты
 * ------------------------------------------------------------------------ */

/*!
  @brief Вывод массива в HEX-формате через MFRC630_PRINTF.
  @param data Указатель на данные.
  @param len  Количество байт.
 */
void mfrc630_print_block(const uint8_t* data, uint16_t len);

/*!
  @brief Управление таймером чипа.
  @param timer  Номер таймера (0..3).
  @param active 1 — включить, 0 — выключить.
 */
void mfrc630_activate_timer(uint8_t timer, uint8_t active);

/*!
  @brief Установить регистр управления таймера.
  @param timer Номер таймера (0..3).
  @param value Значение регистра управления.
 */
void mfrc630_timer_set_control(uint8_t timer, uint8_t value);

/*!
  @brief Установить reload-значение таймера.
  @param timer Номер таймера.
  @param value Reload-значение.
 */
void mfrc630_timer_set_reload(uint8_t timer, uint16_t value);

/*!
  @brief Установить текущее значение счётчика таймера.
  @param timer Номер таймера.
  @param value Текущее значение.
 */
void mfrc630_timer_set_value(uint8_t timer, uint16_t value);

/*!
  @brief Прочитать текущее значение счётчика таймера.
  @param timer Номер таймера.
  @return Текущее значение.
 */
uint16_t mfrc630_timer_get_value(uint8_t timer);

uint16_t mfrc630_iso14443a_WUPA_REQA(uint8_t instruction);
void mfrc630_AN1102_recommended_registers(uint8_t protocol);
void mfrc630_AN1102_recommended_registers_skip(uint8_t protocol, uint8_t skip);
void mfrc630_AN1102_recommended_registers_no_transmitter(uint8_t protocol);
void mfrc630_AN11145_start_IQ_measurement(void);
void mfrc630_AN11145_stop_IQ_measurement(void);
void mfrc630_cmd_read_E2(uint16_t address, uint16_t length);
void mfrc630_cmd_load_reg(uint16_t address, uint8_t regaddr, uint16_t length);
void mfrc630_cmd_load_key_E2(uint8_t key_nr);
void mfrc630_cmd_load_key(const uint8_t* key);
void mfrc630_cmd_auth(uint8_t key_type, uint8_t block_address, const uint8_t* card_uid);
uint8_t mfrc630_transfer_E2_page(uint8_t* dest, uint8_t page);
uint8_t mfrc630_MF_auth(const uint8_t* uid, uint8_t key_type, uint8_t block);
uint8_t mfrc630_MF_read_block(uint8_t block_address, uint8_t* dest);
uint8_t mfrc630_MF_write_block(uint8_t block_address, const uint8_t* source);
void mfrc630_MF_deauth(void);
void mfrc630_MF_example_dump(void);

#ifdef __cplusplus
}
#endif

#endif  /* MFRC630_H_ */
