# -*- coding: utf-8 -*-
# apply_nfs_drv.py — правки драйвера/конфига под Nfs_vector. Запуск: py apply_nfs_drv.py
import os, re, shutil, sys
R = os.path.dirname(os.path.abspath(__file__))
def P(r): return os.path.join(R, r)
def rd(r): return open(P(r), encoding='utf-8').read()
def wr(r, s): open(P(r), 'w', encoding='utf-8', newline='\n').write(s)
def bk(r):
    s, b = P(r), P(r) + '.bak_nfs'
    if os.path.isfile(s) and not os.path.isfile(b): shutil.copy2(s, b)
ok = True
def fail(m):
    global ok; ok = False; print("  [ОШИБКА] " + m)

# --- mfrc630.h: PRINTF + прототипы ---
r = 'Core/VectorLib/Src/MFRC630/mfrc630.h'; h = rd(r); ch = False
if '#define MFRC630_PRINTF' not in h:
    a = '#include <stdint.h>\n#include "mfrc630_def.h"\n'
    if a in h:
        h = h.replace(a, a + '\n/* Печать драйвера по умолчанию молчит (vlog не поддерживает %hhX/%02X). */\n#ifndef MFRC630_PRINTF\n#define MFRC630_PRINTF(...)  ((void)0)\n#endif\n', 1); ch = True
    else: fail('mfrc630.h: якорь include')
if 'mfrc630_AN1102_recommended_registers(uint8_t protocol);' not in h:
    t = '#ifdef __cplusplus\n}\n#endif\n\n#endif  /* MFRC630_H_ */'
    proto = ('uint16_t mfrc630_iso14443a_WUPA_REQA(uint8_t instruction);\n'
             'void mfrc630_AN1102_recommended_registers(uint8_t protocol);\n'
             'void mfrc630_AN1102_recommended_registers_skip(uint8_t protocol, uint8_t skip);\n'
             'void mfrc630_AN1102_recommended_registers_no_transmitter(uint8_t protocol);\n'
             'void mfrc630_AN11145_start_IQ_measurement(void);\n'
             'void mfrc630_AN11145_stop_IQ_measurement(void);\n'
             'void mfrc630_cmd_read_E2(uint16_t address, uint16_t length);\n'
             'void mfrc630_cmd_load_reg(uint16_t address, uint8_t regaddr, uint16_t length);\n'
             'void mfrc630_cmd_load_key_E2(uint8_t key_nr);\n'
             'void mfrc630_cmd_load_key(const uint8_t* key);\n'
             'void mfrc630_cmd_auth(uint8_t key_type, uint8_t block_address, const uint8_t* card_uid);\n'
             'uint8_t mfrc630_transfer_E2_page(uint8_t* dest, uint8_t page);\n'
             'uint8_t mfrc630_MF_auth(const uint8_t* uid, uint8_t key_type, uint8_t block);\n'
             'uint8_t mfrc630_MF_read_block(uint8_t block_address, uint8_t* dest);\n'
             'uint8_t mfrc630_MF_write_block(uint8_t block_address, const uint8_t* source);\n'
             'void mfrc630_MF_deauth(void);\n'
             'void mfrc630_MF_example_dump(void);\n\n')
    if t in h: h = h.replace(t, proto + t, 1); ch = True
    else: fail('mfrc630.h: хвост')
if ch: bk(r); wr(r, h); print('[1] mfrc630.h дополнен')
else: print('[1] mfrc630.h уже ok')

# --- mfrc630.c: read_reg=0, guard IRQ, (void)data ---
r = 'Core/VectorLib/Src/MFRC630/mfrc630.c'; c = rd(r); ch = False
if 'uint8_t val = 0;' not in c:
    a = 'uint8_t mfrc630_read_reg(uint8_t reg) {\n  uint8_t val;\n'
    if a in c:
        c = c.replace(a, 'uint8_t mfrc630_read_reg(uint8_t reg) {\n  uint8_t val = 0;   /* 0 при ошибке I2C */\n', 1); ch = True
    else: fail('mfrc630.c: read_reg')
if 'irq_guard' not in c:
    pat = re.compile(r'( *)while \(!\(irq1_value & \(1 << timer_for_timeout\)\)\) \{\n( *)irq1_value = mfrc630_irq1\(\);\n')
    cnt = [0]
    def repl(m):
        cnt[0] += 1; i, i2 = m.group(1), m.group(2)
        return (i + 'uint32_t irq_guard = 0;   /* страховка: чип не отвечает по I2C */\n'
                + i + 'while (!(irq1_value & (1 << timer_for_timeout))) {\n'
                + i2 + 'irq1_value = mfrc630_irq1();\n'
                + i2 + 'if (++irq_guard > 5000u) break;\n')
    c = pat.sub(repl, c)
    if cnt[0] != 7: fail('mfrc630.c: циклов IRQ %d, ожидалось 7' % cnt[0])
    s = c.index('uint8_t mfrc630_MF_write_block('); e = c.index('void mfrc630_MF_deauth(')
    body = c[s:e]; d = 'uint32_t irq_guard = 0;   /* страховка: чип не отвечает по I2C */'
    i1 = body.index(d); i2 = body.index(d, i1 + 1)
    body = body[:i2] + body[i2:].replace(d, 'irq_guard = 0;   /* сброс перед вторым этапом записи */', 1)
    c = c[:s] + body + c[e:]; ch = True
if '(void)data;' not in c:
    a = 'void mfrc630_print_block(const uint8_t* data, uint16_t len) {\n  uint16_t i;\n'
    if a in c:
        c = c.replace(a, a + '  (void)data;   /* MFRC630_PRINTF может быть no-op */\n', 1); ch = True
    else: fail('mfrc630.c: print_block')
if ch: bk(r); wr(r, c); print('[2] mfrc630.c: надёжность')
else: print('[2] mfrc630.c уже ok')

# --- vector_config.h: VECTOR_NFS_* ---
r = 'Core/VectorLib/Inc/vector_config.h'; v = rd(r)
if 'VECTOR_NFS_POLL_MS' in v:
    print('[3] vector_config.h уже ok')
else:
    t = '#endif /* VECTOR_CONFIG_H */'
    if t in v:
        blk = ('/* --- NFC (Nfs_vector): чтение MAC маячка MK01A через CLRC66301 --- */\n'
               '#ifndef VECTOR_NFS_POLL_MS\n#define VECTOR_NFS_POLL_MS          40u\n#endif\n'
               '#ifndef VECTOR_NFS_MIN_TIMEOUT_MS\n#define VECTOR_NFS_MIN_TIMEOUT_MS   300u\n#endif\n'
               '#ifndef VECTOR_NFS_READ_RETRY\n#define VECTOR_NFS_READ_RETRY       3u\n#endif\n\n')
        bk(r); wr(r, v.replace(t, blk + t, 1)); print('[3] vector_config.h: VECTOR_NFS_*')
    else: fail('vector_config.h: финальный #endif')

print('\nИтог: ' + ('ВСЕ ПРИМЕНЕНО' if ok else 'ЕСТЬ ОШИБКИ'))
sys.exit(0 if ok else 1)