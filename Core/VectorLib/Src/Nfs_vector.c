/**
  ******************************************************************************
  * @file    Nfs_vector.c
  * @author  VECTOR Project
  * @brief   Чтение MAC-адреса маячка MK01A_Beacon по NFC (CLRC66301, I2C)
  *
  *          Реализация NFS_PLAN.md (Src/MFRC630/) с ревизией от 28.12.2026:
  *            - UID 4 ИЛИ 7 байт: маяк эмулирует T2T на nrfx NFCT, у реального
  *              NTAG215 UID 7 байт и SAK 00h ("4 байта/SAK 08" из плана - это
  *              MIFARE Classic). Идентификация - по содержимому BCNB, не по SAK;
  *            - CRC16-CCITT-FALSE поверх 14+L байт (смещения 0..13+L);
  *            - чтение страниц динамическое по TLV-длине (лимит 224 Б);
  *            - между попытками RF-поле передёргивается: маяк по FIELD_LOST
  *              возвращает начальное под-состояние IDLE и снова отвечает WUPA;
  *            - HALT не отправляется (только чтение MAC; для записи конфига
  *              добавить HALT - быстрый конец сеанса по спеке BCNB v3).
  *
  *          Источники истины: docs/NFC_CONFIG_PROTOCOL.json/.md (BCNB v3),
  *          даташит CLRC663 DOC004304616.pdf (TxMode бит3=TxEn, Version 0x7F).
  *
  *          КОНТЕКСТ: поток меню. nfs_vector_read_mac() блокируется (сон RTOS,
  *          опрос IRQ), до планировщика и из ISR вызывать нельзя.
  *          nfs_vector_init() допустим и до планировщика (ожидание числом
  *          проходов цикла). Не реентерабельна: один вызывающий поток.
  *          Динамического выделения нет - всё статическое.
  ******************************************************************************
  */

#include "Nfs_vector.h"
#include "MFRC630/mfrc630.h"
#include "vector_config.h"
#include "vector_tick.h"
#include "vector_log.h"
#include <string.h>

/* ---------------------------------------------------------------------------
 * Константы протокола (не переключатели фич - живут в модуле)
 * ------------------------------------------------------------------------ */
#define NFS_T2T_CMD_READ     0x30u   /* Type 2 READ: [0x30, page] -> 16 байт   */
#define NFS_T2T_BLOCK        16u     /* READ отдаёт 4 страницы по 4 байта      */
#define NFS_NDEF_MAX         224u    /* NFC_TAG_MSG_MAX (NFC_CONFIG_PROTOCOL)  */
#define NFS_USER_BUF_SIZE    240u    /* >= 224 + TLV-заголовок, кратно 16      */
#define NFS_MIME             "application/vnd.moko.bcn"
#define NFS_MIME_LEN         24u
#define NFS_BCNB_MIN         16u     /* identity-блок + L=0 + CRC              */
#define NFS_BCNB_VERSION     0x03u
#define NFS_BCNB_DEV_BEACON  0x01u   /* device_type = MK01A_Beacon             */

/* TxMode (0x28): бит3 TxEn - вкл. оба TX-пина (даташит, табл. 130-131).
 * 0x8A/0x08 - значения AN1102 для ISO14443A 106 (MFRC630_RECOM_14443A_ID1_106). */
#define NFS_DRVMOD_106_ON    0x8Au
#define NFS_DRVMOD_106_OFF   0x82u   /* то же, TxEn=0                          */
#define NFS_TXAMP_106        0x08u
#define NFS_TXAMP_OFF        0x00u

#define NFS_RX_TMO_TICKS     2000u   /* T0 @211 кГц: ~10 мс на ответ тега      */
#define NFS_IRQ_GUARD        5000u   /* страховка опроса IRQ (чип умер по I2C) */

/* ---------------------------------------------------------------------------
 * Состояние (весь .bss модуля)
 * ------------------------------------------------------------------------ */

/*! Актуальный MAC (MSB first). Публичный по Nfs_vector.h; запись - только
 *  через nfs_vector_read_mac(). До первого успеха содержимое не определено. */
uint8_t nfs_vector_mac[6] = {0};

/*! Флаг: MAC успешно считан и валиден хотя бы один раз. */
static bool nfs_vector_mac_valid = false;

/*! Диагностика для Expressions (стиль audio_status/sf_dbg_*): одна строка
 *  nfs_vector_dbg в отладчике. Обновляется только из потока меню. */
volatile struct {
    uint32_t polls;        /* отправлено WUPA                                  */
    uint32_t atqa_ok;      /* получен ATQA                                     */
    uint32_t select_ok;    /* успешная антиколлизия + SELECT                   */
    uint32_t read_fail;    /* ошибок чтения страниц (после повторов)           */
    uint32_t format_fail;  /* отбраковка по формату TLV/NDEF/BCNB              */
    uint32_t crc_fail;     /* несовпадение CRC16                               */
    uint32_t mac_zero;     /* MAC-плейсхолдер из нулей (readback не обновлён)  */
    uint32_t ok;           /* успешных чтений                                  */
    uint16_t last_atqa;
    uint8_t  last_uid_len;
    uint8_t  last_sak;
    uint8_t  last_status;  /* nfs_vector_status_t последней операции           */
} nfs_vector_dbg;

/* ---------------------------------------------------------------------------
 * Вспомогательные (чистые функции, без железа)
 * ------------------------------------------------------------------------ */

/*! CRC16-CCITT-FALSE: poly 0x1021, init 0xFFFF, без reflect, xorout 0.
 *  Контекст: любой. Возврат: CRC по len байтам data. Эталон из NFS_PLAN.md. */
static uint16_t nfs_crc16_ccitt(const uint8_t *data, uint16_t len)
{
    uint16_t crc = 0xFFFFu;
    for (uint16_t i = 0; i < len; i++) {
        crc ^= (uint16_t)((uint16_t)data[i] << 8);
        for (uint8_t j = 0; j < 8; j++) {
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u)
                                  : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

/*! Сборка uint16 little-endian побайтово (без небезопасных приведений указателей).
 *  Контекст: любой. Возврат: p[0] | p[1]<<8. */
static uint16_t nfs_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

/* ---------------------------------------------------------------------------
 * RF-поле и низкоуровневое чтение Type 2
 * ------------------------------------------------------------------------ */

/*! Включить/выключить RF-поле CLRC663. Пишем полные значения AN1102-106,
 *  без read-modify-write (не зависим от сбойного чтения регистра).
 *  Контекст: поток/init. Возврата нет. */
static void nfs_rf_field(bool on)
{
    mfrc630_write_reg(MFRC630_REG_TXAMP,  on ? NFS_TXAMP_106     : NFS_TXAMP_OFF);
    mfrc630_write_reg(MFRC630_REG_DRVMOD, on ? NFS_DRVMOD_106_ON : NFS_DRVMOD_106_OFF);
}

/*! Одна команда Type 2 READ (0x30): 4 страницы = 16 байт, CRC_A включён.
 *  Контекст: поток меню (опрос IRQ с guard-счётчиком, без сна).
 *  Возврат: true - 16 байт прочитаны в out; false - таймаут/ошибка/не 16 байт. */
static bool nfs_t2t_read4(uint8_t page, uint8_t out[NFS_T2T_BLOCK])
{
    /* Полный байтовый кадр, CRC_A туда и обратно, выравнивание Rx сброшено
     * (после антиколлизии в регистрах могли остаться битовые настройки). */
    mfrc630_write_reg(MFRC630_REG_TXCRCPRESET, MFRC630_RECOM_14443A_CRC | MFRC630_CRC_ON);
    mfrc630_write_reg(MFRC630_REG_RXCRCCON,   MFRC630_RECOM_14443A_CRC | MFRC630_CRC_ON);
    mfrc630_write_reg(MFRC630_REG_TXDATANUM,  MFRC630_TXDATANUM_DATAEN);
    mfrc630_write_reg(MFRC630_REG_RXBITCTRL,  0);

    mfrc630_clear_irq0();
    mfrc630_clear_irq1();
    mfrc630_write_reg(MFRC630_REG_IRQ0EN, MFRC630_IRQ0EN_RX_IRQEN | MFRC630_IRQ0EN_ERR_IRQEN);
    mfrc630_write_reg(MFRC630_REG_IRQ1EN, MFRC630_IRQ1EN_TIMER0_IRQEN);

    /* T0: старт по концу Tx, ~10 мс на ответ (FWT тега заведомо меньше). */
    mfrc630_timer_set_control(0, MFRC630_TCONTROL_CLK_211KHZ | MFRC630_TCONTROL_START_TX_END);
    mfrc630_timer_set_reload(0, NFS_RX_TMO_TICKS);
    mfrc630_timer_set_value(0, NFS_RX_TMO_TICKS);

    const uint8_t req[2] = { NFS_T2T_CMD_READ, page };
    mfrc630_cmd_transceive(req, 2);

    uint8_t irq1 = 0;
    uint32_t guard = 0;
    while (!(irq1 & (MFRC630_IRQ1_TIMER0_IRQ | MFRC630_IRQ1_GLOBAL_IRQ))) {
        irq1 = mfrc630_irq1();
        if (++guard > NFS_IRQ_GUARD) {
            break;   /* чип не отвечает по I2C - выходим, не вешаем поток */
        }
    }
    mfrc630_cmd_idle();

    const uint8_t irq0 = mfrc630_irq0();
    if (!(irq0 & MFRC630_IRQ0_RX_IRQ) || (irq0 & MFRC630_IRQ0_ERR_IRQ)) {
        return false;
    }
    if (mfrc630_fifo_length() != NFS_T2T_BLOCK) {
        return false;   /* NAK (4 бита) или обрыв кадра */
    }
    mfrc630_read_fifo(out, NFS_T2T_BLOCK);
    return true;
}

/*! READ с повторами (транзиенты RF и HAL_BUSY на общей I2C1 с Measure Task).
 *  Контекст: поток меню. Возврат: true - блок прочитан. */
static bool nfs_t2t_read4_retry(uint8_t page, uint8_t out[NFS_T2T_BLOCK])
{
    for (uint8_t attempt = 0; attempt < VECTOR_NFS_READ_RETRY; attempt++) {
        if (nfs_t2t_read4(page, out)) {
            return true;
        }
        VTICK_SLEEP_MS(5);
    }
    nfs_vector_dbg.read_fail++;
    return false;
}

/* ---------------------------------------------------------------------------
 * Валидация BCNB и разбор NDEF (шаги 3-5 плана)
 * ------------------------------------------------------------------------ */

/*! Валидация BCNB-payload v3 и извлечение MAC (чистая функция, без железа -
 *  удобно покрыть хост-тестом по векторам из NFC_CONFIG_PROTOCOL.json).
 *  Контекст: любой. Возврат: NFS_OK (out_mac заполнен), FORMAT/CRC/MAC_ZERO. */
static nfs_vector_status_t nfs_bcnb_mac(const uint8_t *p, uint16_t plen,
                                        uint8_t out_mac[6])
{
    if (plen < NFS_BCNB_MIN)                          return NFS_ERR_FORMAT;
    if (memcmp(p, "BCNB", 4) != 0)                    return NFS_ERR_FORMAT;
    if (p[4] != NFS_BCNB_VERSION)                     return NFS_ERR_FORMAT;
    if (p[5] != NFS_BCNB_DEV_BEACON)                  return NFS_ERR_FORMAT;

    const uint16_t L = nfs_le16(p + 12);              /* tlv_length, LE16 */
    if (plen != (uint16_t)(NFS_BCNB_MIN + L))         return NFS_ERR_FORMAT;

    /* CRC16 поверх 14+L байт (всё до поля CRC), само поле - LE16 на 14+L. */
    const uint16_t crc_calc = nfs_crc16_ccitt(p, (uint16_t)(14u + L));
    const uint16_t crc_recv = nfs_le16(p + 14u + L);
    if (crc_calc != crc_recv)                         return NFS_ERR_CRC;

    uint8_t acc = 0;                                  /* MAC из одних нулей - */
    for (uint8_t i = 0; i < 6; i++) acc |= p[6 + i];  /* плейсхолдер до readback */
    if (acc == 0)                                     return NFS_ERR_MAC_ZERO;

    memcpy(out_mac, p + 6, 6);                        /* MSB first, как в кадре */
    return NFS_OK;
}

/*! Чтение CC + user-памяти, разбор TLV/NDEF, валидация BCNB.
 *  Контекст: поток меню. Возврат: статус; при NFS_OK mac[6] заполнен.
 *  Старый валидный MAC здесь не трогается - копирует вызывающий. */
static nfs_vector_status_t nfs_read_payload(uint32_t t0, uint32_t timeout_ms,
                                            uint8_t mac[6])
{
    static uint8_t buf[NFS_USER_BUF_SIZE];   /* TLV-область, статика */
    uint8_t cc[NFS_T2T_BLOCK];

    /* Страницы 0..3: UID/BCC/internal/lock + CC. CC[0] = 0xE1 (NDEF magic).
     * Байт размера CC не проверяем: спека маяка даёт E1 10 7B 00, реальный
     * NTAG215 - E1 10 3E 00; эмулированный тег должен проходить. */
    if (!nfs_t2t_read4_retry(0, cc))                  return NFS_ERR_READ;
    if (cc[12] != 0xE1u)                              return NFS_ERR_FORMAT;

    /* Первый блок user-памяти: страницы 4..7. */
    if (!nfs_t2t_read4_retry(4, buf))                 return NFS_ERR_READ;

    /* Поиск NDEF TLV (0x03): пропускаем NULL (0x00) и Lock/Memory Control
     * (0x01/0x02, T+L+3 байта). У маяка 0x03 стоит прямо на стр. 4. */
    uint16_t pos = 0, hdr = 0, len = 0;
    for (;;) {
        if (pos >= NFS_T2T_BLOCK)                     return NFS_ERR_FORMAT;
        const uint8_t t = buf[pos];
        if (t == 0x00u) { pos++; continue; }
        if (t == 0x01u || t == 0x02u) { pos = (uint16_t)(pos + 5u); continue; }
        if (t != 0x03u)                               return NFS_ERR_FORMAT; /* в т.ч. 0xFE */
        if ((uint16_t)(pos + 2u) > NFS_T2T_BLOCK)     return NFS_ERR_FORMAT;
        if (buf[pos + 1] != 0xFFu) {
            len = buf[pos + 1];
            hdr = 2;
        } else {                                      /* длинная форма: FF + BE16 */
            if ((uint16_t)(pos + 4u) > NFS_T2T_BLOCK) return NFS_ERR_FORMAT;
            len = (uint16_t)(((uint16_t)buf[pos + 2] << 8) | buf[pos + 3]);
            hdr = 4;
        }
        break;
    }
    if (len == 0 || len > NFS_NDEF_MAX)               return NFS_ERR_FORMAT;

    const uint32_t need32 = (uint32_t)pos + hdr + len;
    if (need32 > NFS_USER_BUF_SIZE)                   return NFS_ERR_FORMAT;
    const uint16_t need = (uint16_t)need32;

    /* Дочитываем ровно столько страниц, сколько нужно под TLV (шаг 4 стр.). */
    uint16_t have = NFS_T2T_BLOCK;
    uint8_t page = 8;
    while (have < need) {
        if (VTICK_ELAPSED_MS(t0) >= timeout_ms)       return NFS_ERR_TIMEOUT;
        if (!nfs_t2t_read4_retry(page, buf + have))   return NFS_ERR_READ;
        have = (uint16_t)(have + NFS_T2T_BLOCK);
        page = (uint8_t)(page + 4u);
    }

    /* NDEF-запись: D2 (MB|ME|SR|TNF=2), TYPE_LEN=24, PAYLOAD_LEN=16+L,
     * MIME "application/vnd.moko.bcn", далее BCNB-payload. */
    const uint8_t *rec = buf + pos + hdr;
    if (rec[0] != 0xD2u)                              return NFS_ERR_FORMAT;
    if (rec[1] != NFS_MIME_LEN)                       return NFS_ERR_FORMAT;
    const uint16_t plen = rec[2];                     /* SR: длина 1 байт */
    if ((uint16_t)(plen + 3u + NFS_MIME_LEN) != len)  return NFS_ERR_FORMAT;
    if (memcmp(rec + 3, NFS_MIME, NFS_MIME_LEN) != 0) return NFS_ERR_FORMAT;

    return nfs_bcnb_mac(rec + 3 + NFS_MIME_LEN, plen, mac);
}

/* ---------------------------------------------------------------------------
 * Публичный API
 * ------------------------------------------------------------------------ */

/*! Строковое имя статуса (ASCII, для лога/меню). Контекст: любой.
 *  Возврат: указатель на статическую строку. */
const char *nfs_vector_status_str(nfs_vector_status_t status)
{
    switch (status) {
        case NFS_OK:           return "OK";
        case NFS_ERR_NO_TAG:   return "NO_TAG";
        case NFS_ERR_UID:      return "UID";
        case NFS_ERR_READ:     return "READ";
        case NFS_ERR_FORMAT:   return "FORMAT";
        case NFS_ERR_CRC:      return "CRC";
        case NFS_ERR_MAC_ZERO: return "MAC_ZERO";
        case NFS_ERR_TIMEOUT:  return "TIMEOUT";
        default:               return "UNKNOWN";
    }
}

/*! Инициализация CLRC66301: проверка Version (0x7F: 0x18/0x1A - семейство
 *  CLRC663), SoftReset, ожидание загрузки EEPROM->регистры, idle, регистры
 *  AN1102 под ISO14443A 106, RF-поле ВЫКЛ.
 *  Контекст: поток меню или init до планировщика (ожидание числом проходов).
 *  Возврат: NFS_OK; NFS_ERR_READ - чип не отвечает/не тот. */
nfs_vector_status_t nfs_vector_init(void)
{
    uint8_t ver = mfrc630_read_reg(MFRC630_REG_VERSION);
    if ((ver & 0xF0u) != 0x10u) {
        LOG_W(VLOG_M_COM, "nfs: no chip, ver=%X", (unsigned)ver);
        return NFS_ERR_READ;
    }

    mfrc630_write_reg(MFRC630_REG_COMMAND, MFRC630_CMD_SOFTRESET);
    if (VTICK_IN_THREAD()) {
        VTICK_SLEEP_MS(50);
    } else {
        /* До планировщика тика нет: ждём числом проходов (правило vector_tick.h).
         * Каждый обмен по I2C ~0.1-0.3 мс -> 300 проходов >= 30 мс. */
        for (uint16_t i = 0; i < 300u; i++) {
            (void)mfrc630_read_reg(MFRC630_REG_VERSION);
        }
    }
    mfrc630_cmd_idle();   /* сброс Standby/ModemOff после SoftReset */

    ver = mfrc630_read_reg(MFRC630_REG_VERSION);
    if ((ver & 0xF0u) != 0x10u) {
        return NFS_ERR_READ;
    }

    mfrc630_AN1102_recommended_registers(MFRC630_PROTO_ISO14443A_106_MILLER_MANCHESTER);
    nfs_rf_field(false);   /* в таблице AN1102 TxEn=1 - гасим до запроса */

    LOG_I(VLOG_M_COM, "nfs: init ok, ver=%X", (unsigned)ver);
    return NFS_OK;
}

/*! Считать MAC маячка по NFC (шаги 1-6 плана).
 *  Контекст: ТОЛЬКО поток меню (сон RTOS + опрос IRQ). Не реентерабельна.
 *  timeout_ms: общее время на попытки, минимум VECTOR_NFS_MIN_TIMEOUT_MS
 *  (пробуждение маяка из System OFF по полю - 50..250 мс).
 *  Возврат: NFS_OK - nfs_vector_mac обновлён; иначе код ошибки, старый
 *  валидный MAC НЕ затирается. Сеанс всегда закрывается: idle + поле выкл. */
nfs_vector_status_t nfs_vector_read_mac(uint32_t timeout_ms)
{
    if (!VTICK_IN_THREAD()) {
        return NFS_ERR_READ;   /* до планировщика/из ISR вызывать нельзя */
    }
    if (timeout_ms < VECTOR_NFS_MIN_TIMEOUT_MS) {
        timeout_ms = VECTOR_NFS_MIN_TIMEOUT_MS;
    }

    /* Быстрая проверка живости чипа: не молотим WUPA 3 секунды в пустоту. */
    if ((mfrc630_read_reg(MFRC630_REG_VERSION) & 0xF0u) != 0x10u) {
        return NFS_ERR_READ;
    }

    const uint32_t t0 = VTICK_MS();
    nfs_vector_status_t last = NFS_ERR_NO_TAG;
    uint8_t mac[6] = {0};
    memset(nfs_vector_mac, 0, 6);
    nfs_vector_mac_valid = false;

    /* Шаг 1: idle + протокол 106 + поле вкл. */
    mfrc630_cmd_idle();
    mfrc630_AN1102_recommended_registers(MFRC630_PROTO_ISO14443A_106_MILLER_MANCHESTER);
    nfs_rf_field(true);
    VTICK_SLEEP_MS(10);   /* установление поля */

    while (VTICK_ELAPSED_MS(t0) < timeout_ms) {
        /* Шаг 2: WUPA + антиколлизия. Цикл длинный - маяк просыпается по полю. */
        nfs_vector_dbg.polls++;
        const uint16_t atqa = mfrc630_iso14443a_WUPA();
        if (atqa == 0) {
            VTICK_SLEEP_MS(VECTOR_NFS_POLL_MS);
            continue;
        }
        nfs_vector_dbg.atqa_ok++;
        nfs_vector_dbg.last_atqa = atqa;

        uint8_t uid[10] = {0};
        uint8_t sak = 0;
        const uint8_t uid_len = mfrc630_iso14443a_select(uid, &sak);
        nfs_vector_dbg.last_uid_len = uid_len;
        nfs_vector_dbg.last_sak = sak;

        /* Толерантно: Type 2 бывает с UID 4 или 7 байт; SAK проверяем только
         * на "UID complete" (бит 0x04). Тип тега подтвердят CC+BCNB ниже. */
        if ((uid_len != 4 && uid_len != 7) || (sak & 0x04u)) {
            last = NFS_ERR_UID;
            VTICK_SLEEP_MS(VECTOR_NFS_POLL_MS);
            continue;
        }
        nfs_vector_dbg.select_ok++;

        /* Шаги 3-5: чтение, TLV/NDEF, BCNB, CRC, MAC. */
        last = nfs_read_payload(t0, timeout_ms, mac);
        if (last == NFS_OK) {
            memcpy(nfs_vector_mac, mac, 6);
            nfs_vector_mac_valid = true;
            break;
        }
        if (VTICK_ELAPSED_MS(t0) >= timeout_ms) {
            break;
        }

        /* Передёрнуть поле: маяк по FIELD_LOST возвращает начальное
         * под-состояние IDLE и снова отвечает на WUPA (без HALT в ACTIVE
         * может молчать). */
        nfs_rf_field(false);
        VTICK_SLEEP_MS(50);
        nfs_rf_field(true);
        VTICK_SLEEP_MS(10);
    }

    /* Шаг 6: закрытие сеанса. HALT не шлём (чтение MAC): idle + поле выкл,
     * маяк уходит в сон по уходу поля, батарея не сажается. */
    mfrc630_cmd_idle();
    nfs_rf_field(false);

    nfs_vector_dbg.last_status = (uint8_t)last;
    if (last == NFS_OK) {
        nfs_vector_dbg.ok++;
        char s[13];
        nfs_vector_mac_to_str(nfs_vector_mac, s);
        LOG_I(VLOG_M_COM, "nfs: mac %s", s);
    } else {
        if (last == NFS_ERR_FORMAT)   nfs_vector_dbg.format_fail++;
        if (last == NFS_ERR_CRC)      nfs_vector_dbg.crc_fail++;
        if (last == NFS_ERR_MAC_ZERO) nfs_vector_dbg.mac_zero++;
        LOG_W(VLOG_M_COM, "nfs: fail %s, polls=%u",
              nfs_vector_status_str(last), (unsigned)nfs_vector_dbg.polls);
    }
    return last;
}

/*! Есть ли валидный MAC. Контекст: любой. Возврат: true после первого успеха. */
bool nfs_vector_has_valid_mac(void)
{
    return nfs_vector_mac_valid;
}

/*! Копировать MAC в буфер вызывающего. Контекст: любой.
 *  Возврат: true - скопировано; false - ещё не считан (буфер не тронут). */
bool nfs_vector_get_mac(uint8_t out_mac[6])
{
    if (!nfs_vector_mac_valid || out_mac == (uint8_t *)0) {
        return false;
    }
    memcpy(out_mac, nfs_vector_mac, 6);
    return true;
}

/*! MAC -> строка "C123456789AB" (12 hex, MSB first, без разделителей -
 *  адресная нотация протоколов с 22.12.2026). Контекст: любой. Возврата нет. */
void nfs_vector_mac_to_str(const uint8_t mac[6], char out[13])
{
    static const char hex[] = "0123456789ABCDEF";
    for (uint8_t i = 0; i < 6; i++) {
        out[2u * i]      = hex[(mac[i] >> 4) & 0x0Fu];
        out[2u * i + 1u] = hex[mac[i] & 0x0Fu];
    }
    out[12] = '\0';
}
