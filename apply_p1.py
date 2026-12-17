#!/usr/bin/env python3
# apply_p39.py - PresenceMask/charge_count считать в Lora_UpdateInputData, не в CompleteDataSet
import re, sys
L="Core/VectorLib/Src/Lora_S7678S.c"
def balanced(s):
    t=re.sub(r'//.*?\n','\n',s); t=re.sub(r'/\*.*?\*/','',t,flags=re.DOTALL)
    t=re.sub(r'"[^"\\]*(?:\\.[^"\\]*)*"','""',t)
    return t.count('{')==t.count('}') and t.count('(')==t.count(')')
l=open(L,encoding='utf-8').read()
# 1) поля в lora_input_t
old_field="    ble_ppe_item_t ppe[BLE_PPE_MAX];  /* СИЗ (PpeType, Serial, Present, Charge) */"
new_field=old_field+"\n    uint8_t  ppe_presence;      /* PresenceMask: бит k = k-й слот СИЗ присутствует */\n    uint8_t  ppe_charge_count;  /* число присутствующих СИЗ (для charge-блока)   */"
if old_field not in l: print("[ABORT] ppe field anchor"); sys.exit(1)
l=l.replace(old_field,new_field,1)
# 2) расчёт в мосту после копирования ppe
old_copy="""    lora_in.ppe_count = BLE_PPE_MAX;
    for (i = 0; i < BLE_PPE_MAX; i++) {
        lora_in.ppe[i] = tel_snap.ppe[i];
    }"""
new_copy=old_copy+"""
    /* PresenceMask и charge_count — один раз в мосту (снимок уже под TX_DISABLE). */
    lora_in.ppe_presence = 0u;
    lora_in.ppe_charge_count = 0u;
    for (i = 0; i < BLE_PPE_MAX; i++) {
        if (lora_in.ppe[i].Present != 0u) {
            lora_in.ppe_presence |= (uint8_t)(1u << i);
            lora_in.ppe_charge_count++;
        }
    }"""
if old_copy not in l: print("[ABORT] ppe copy anchor"); sys.exit(1)
l=l.replace(old_copy,new_copy,1)
# 3) в CompleteDataSet заменить цикл на готовое
old_loop="""        for (uint8_t i = 0; i < lora_in.ppe_count; i++) {
            if (lora_in.ppe[i].Present != 0u) {
                presence |= (uint8_t)(1u << i);
                charge_count++;
            }
        }"""
new_loop="""        presence = lora_in.ppe_presence;
        charge_count = lora_in.ppe_charge_count;"""
if old_loop not in l: print("[ABORT] complete loop anchor"); sys.exit(1)
l=l.replace(old_loop,new_loop,1)
if not balanced(l): print("[ABORT] brace imbalance"); sys.exit(1)
open(L,'w',encoding='utf-8').write(l)
print("[OK] p39: PresenceMask/charge_count считаются в Lora_UpdateInputData")