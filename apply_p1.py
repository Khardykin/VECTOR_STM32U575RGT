#!/usr/bin/env python3
# apply_p21.py - ble_apply_pulse_payload для CMD_PULSEDATA (симметрично gas)
import re, sys
C="Core/VectorLib/Src/Ble_vector.c"
def L(*a): return "\n".join(a)+"\n"
def fn_span(src,sig):
    pat=re.escape(sig).replace(r"\ ", r"\s*").replace(",", r",\s*")
    m=re.search(pat+r"\s*\{",src)
    if not m: return None
    i=m.start(); j=src.index("{",i); d=0; k=j
    while True:
        ch=src[k]
        if ch=="{": d+=1
        elif ch=="}":
            d-=1
            if d==0: break
        k+=1
    return i,k+1
def strip_code(s):
    out=[];i=0;n=len(s)
    while i<n:
        if s.startswith("/*",i):
            j=s.find("*/",i+2); i=n if j<0 else j+2; continue
        if s.startswith("//",i):
            j=s.find("\n",i); i=n if j<0 else j; continue
        if s[i] in "\"'":
            q=s[i];i+=1
            while i<n and s[i]!=q:
                if s[i]=="\\": i+=1
                i+=1
            i+=1; continue
        out.append(s[i]);i+=1
    return "".join(out)
PULSE=L(
'static void ble_apply_pulse_payload(const uint8_t *p, uint16_t len)',
'{',
'\tif (len < 5u) { return; }',
'\tble_state.stg.bracelet.serial = (uint16_t)(p[0] | ((uint16_t)p[1] << 8));',
'\tble_state.stg.bracelet.charge = p[2];',
'\tble_state.stg.bracelet.pulse = p[3];',
'\tble_state.stg.bracelet.spo2_flags = p[4];',
'\tble_state.stg.bracelet_ms = GetTick();',
'\tble_state.stg.bracelet_dirty = 1u;',
'\tble_state.status.cnt_datasets++;',
'}')
DEV=L(
'static void ble_parse_devdata(BLE_CMD_t cmd)',
'{',
'\tconst char *s = (const char *)ble_state.buffer_uart.receive;',
'\tuint8_t adv[256];',
'\tuint16_t advlen = 0;',
'\tconst char *p = strstr(s, "data=");',
'\twhile ((p != NULL) && (advlen < sizeof(adv))) {',
'\t\tp += 5;',
"\t\twhile ((p[0] != 0) && (p[0] != '\\r') && (p[0] != '\\n') && (advlen < sizeof(adv))) {",
'\t\t\tuint8_t hi = ble_hexval(p[0]);',
'\t\t\tuint8_t lo = (p[1] != 0) ? ble_hexval(p[1]) : 0xFF;',
'\t\t\tif ((hi == 0xFF) || (lo == 0xFF)) { break; }',
'\t\t\tadv[advlen++] = (uint8_t)((hi << 4) | lo);',
'\t\t\tp += 2;',
'\t\t}',
'\t\tp = strstr(p, "data=");',
'\t}',
'\tuint16_t i = 0;',
'\tconst uint8_t *pay = NULL;',
'\tuint16_t paylen = 0;',
'\twhile ((uint16_t)(i + 1) < advlen) {',
'\t\tuint8_t l = adv[i];',
'\t\tuint8_t t = adv[i + 1];',
'\t\tif ((t == 0xFF) && (l >= 3)) { pay = &adv[i + 4]; paylen = (uint16_t)(l - 3); break; }',
'\t\ti = (uint16_t)(i + l + 1);',
'\t}',
'\tif (pay == NULL) { return; }',
'\tif (cmd == CMD_PULSEDATA) {',
'\t\tble_apply_pulse_payload(pay, paylen);',
'\t} else if (cmd == CMD_GASDATA) {',
'\t\tble_apply_gas_payload(pay, paylen);',
'\t}',
'}')
def main():
    c=open(C,encoding="utf-8").read()
    # helper + prototype
    if "ble_apply_pulse_payload" not in c:
        c=c.replace("static void ble_apply_gas_payload(const uint8_t *p, uint16_t len);",
                    "static void ble_apply_gas_payload(const uint8_t *p, uint16_t len);\nstatic void ble_apply_pulse_payload(const uint8_t *p, uint16_t len);",1)
        sp=fn_span(c,"static void ble_apply_gas_payload(const uint8_t *p, uint16_t len)")
        if sp is None: print("[ABORT] gas helper not found"); sys.exit(1)
        a,b=sp; c=c[:b]+"\n"+PULSE+c[b:]
    # devdata -> call helpers
    sp=fn_span(c,"static void ble_parse_devdata(BLE_CMD_t cmd)")
    if sp is None: print("[ABORT] devdata not found"); sys.exit(1)
    a,b=sp; c=c[:a]+DEV+c[b:]
    t=strip_code(c)
    if t.count("{")!=t.count("}") or t.count("(")!=t.count(")"): print("[ABORT] brace imbalance"); sys.exit(1)
    open(C,"w",encoding="utf-8").write(c)
    print("[OK] p21 applied: ble_apply_pulse_payload + вызов из CMD_PULSEDATA")
if __name__=="__main__": main()