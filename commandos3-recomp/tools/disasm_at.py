#!/usr/bin/env python3
"""Disassemble a PE at a VA, imports named, strings shown: disasm_at.py FILE VA [COUNT|ret]"""
import re, struct, sys
import pefile
from capstone import Cs, CS_ARCH_X86, CS_MODE_32
p = pefile.PE(sys.argv[1]); im = bytes(p.get_memory_mapped_image()); b = p.OPTIONAL_HEADER.ImageBase
imp = {i.address: (i.name or b'#%d' % (i.ordinal or 0)).decode() for d in getattr(p, 'DIRECTORY_ENTRY_IMPORT', []) for i in d.imports}
va = int(sys.argv[2], 16); n = int(sys.argv[3]) if len(sys.argv) > 3 else 60
def name(t):
    o = t - b
    if 0 <= o < len(im) - 6 and im[o:o + 2] == b'\xff\x25': return imp.get(struct.unpack_from('<I', im, o + 2)[0], '')
    return imp.get(t, '')
def text(t):
    o = t - b
    if 0x1000 <= o < len(im):
        m = re.match(rb'[\t\n\r\x20-\x7e]{3,}\0', im[o:o + 200])
        if m: return repr(m.group()[:-1].decode())
    return ''
for k, i in enumerate(Cs(CS_ARCH_X86, CS_MODE_32).disasm(im[va - b:va - b + 16 * n], va)):
    if k >= n: break
    c = ' '.join(filter(None, (name(int(x, 16)) or text(int(x, 16)) for x in re.findall(r'0x[0-9a-f]{6,8}', i.op_str))))
    print('%08X  %-7s %s%s' % (i.address, i.mnemonic, i.op_str, '   ; ' + c if c else ''))
