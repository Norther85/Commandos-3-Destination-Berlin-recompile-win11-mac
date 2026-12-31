#!/usr/bin/env python3
"""xrefs.py HEX...: the lifted functions that name an address. Run in commandos3-recomp, after the lift."""
import re,glob,sys
F={}
for f in glob.glob('src/recomp/gen/Commandos3/recomp_*.c'):
    cur=None
    for l in open(f,encoding='utf-8',errors='replace'):
        m=re.match(r'^void sub_([0-9A-F]{8})\(void\)',l)
        if m: cur=m[1]
        for a in sys.argv[1:]:
            if re.search(r'(0x0*|sub_0*)'+a+r'\b',l,re.I) and not (m and m[1].lstrip('0')==a.upper()): F.setdefault((a,cur),[]).append(l.strip()[:110])
for k,v in sorted(F.items()): print(k,len(v),v[:3])
