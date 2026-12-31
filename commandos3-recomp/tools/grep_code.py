#!/usr/bin/env python3
"""grep_code.py FROM TO REGEX: instructions of the lifted functions between two addresses that match.
Prints function, address, instruction. Run in commandos3-recomp, after the lift. Delete work/starts.pk after a new one."""
import capstone,glob,re,sys,pickle,os
d=open('work/rebased/Commandos3.exe','rb').read(); B=0x400000
md=capstone.Cs(capstone.CS_ARCH_X86,capstone.CS_MODE_32); md.skipdata=True
if not os.path.exists('work/starts.pk'):
    pickle.dump(sorted({int(m,16) for f in glob.glob('src/recomp/gen/Commandos3/recomp_*.c') for m in re.findall(r'^void sub_([0-9A-F]{8})\(void\)',open(f,encoding='utf-8',errors='replace').read(),re.M)}),open('work/starts.pk','wb'))
st=pickle.load(open('work/starts.pk','rb')); lo,hi=int(sys.argv[1],16),int(sys.argv[2],16)
for i,s in enumerate(st[:-1]):
    if lo<=s<hi:
        for x in md.disasm(d[s-B:st[i+1]-B],s):
            t=f'{x.mnemonic} {x.op_str}'
            if re.search(sys.argv[3],t): print(f'{s:X} {x.address:X} {t}')
