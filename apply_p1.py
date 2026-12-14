#!/usr/bin/env python3
# apply_p36.py - убрать избыточный Ble_GetTelemetry (глобальный Ble_telemetry остаётся)
import re, sys
H="Core/VectorLib/Inc/Ble_vector.h"; C="Core/VectorLib/Src/Ble_vector.c"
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
def balanced(s):
    t=re.sub(r'//.*?\n','\n',s); t=re.sub(r'/\*.*?\*/','',t,flags=re.DOTALL)
    t=re.sub(r'"[^"\\]*(?:\\.[^"\\]*)*"','""',t)
    return t.count('{')==t.count('}') and t.count('(')==t.count(')')
h=open(H,encoding='utf-8').read(); c=open(C,encoding='utf-8').read()
h=re.sub(r'extern\s+void\s+Ble_GetTelemetry\s*\(\s*ble_stage_t\s*\*\s*out\s*\)\s*;\n','',h)
sp=fn_span(c,"void Ble_GetTelemetry(ble_stage_t *out)")
if sp: a,b=sp; c=c[:a]+c[b:]
if not balanced(h) or not balanced(c): print("[ABORT] brace imbalance"); sys.exit(1)
open(H,'w',encoding='utf-8').write(h); open(C,'w',encoding='utf-8').write(c)
print("[OK] p36: Ble_GetTelemetry удалён; глобальный Ble_telemetry + producer остаются")