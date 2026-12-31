#!/usr/bin/env python3
"""crc.py HOSTLOG PLAYERLOG: the sums two games sent (--net and --check, message 0x1F), turn by turn."""
import re,sys
def own(f):
    r={}
    for l in open(f,encoding='latin1'):
        m=re.search(r'send (\w+) to \w+: 18 bytes, \w+: 1F ((?:\w\w ){17})',l)
        if m:
            b=bytes.fromhex(m[2]); r.setdefault(m[1],{})[int.from_bytes(b[:4],'little')]=b[4:12].hex()
    return r
a,b=[own(x) for x in sys.argv[1:3]]
A=a['1']; B={k:v for k,v in b.items()}; B=list(B.values())[0]; t=sorted(set(A)&set(B)); d=[x for x in t if A[x]!=B[x]]
print(len(t),'turns on both,',len(d),'differ; first',d[:3],'; different sums:',len({A[x] for x in t}))
