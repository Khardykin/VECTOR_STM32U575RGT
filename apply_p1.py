#!/usr/bin/env python3
# apply_p25.py - удалить неиспользуемые структуры пакетов v1
import re
H="Core/VectorLib/Inc/Ble_vector.h"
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
def balanced(s):
    t=strip_code(s); return t.count("{")==t.count("}") and t.count("(")==t.count(")")
def main():
    h=open(H,encoding="utf-8").read()
    # удалить enum BLE_PKT_TYPE
    h=re.sub(r"typedef enum\s*\{[^}]*\}\s*BLE_PKT_TYPE;\s*\n","",h,flags=re.DOTALL)
    # удалить макрос BLE_PKT_HEADER
    h=re.sub(r"#define BLE_PKT_HEADER[^\n]*\n","",h)
    # удалить макросы BLE_AGG_BLOCK_*
    h=re.sub(r"#define BLE_AGG_BLOCK_[A-Z]+[^\n]*\n","",h)
    # удалить структуры пакетов
    for pkt in ["ble_pkt_beacons_t","ble_pkt_beacon_adv_t","ble_pkt_ppe_t",
                "ble_pkt_ppe_adv_t","ble_pkt_subdev_t","ble_pkt_agg_t"]:
        h=re.sub(r"typedef struct[^;]*"+re.escape(pkt)+r";\s*\n","",h,flags=re.DOTALL)
    # удалить комментарий про протокол v1
    h=re.sub(r"//[=\-]*\n// ПРОТОКОЛ ДАННЫХ v1.*?(?=//[=\-]*\n|typedef enum[^}]*BLE_CMD_t)","",h,flags=re.DOTALL)
    if not balanced(h):
        print("[ABORT] brace imbalance"); return
    open(H,"w",encoding="utf-8").write(h)
    print("[OK] p25 applied: удалены структуры пакетов v1")
if __name__=="__main__": main()