# The census of --d3d8-census in a log (docs/mac.md): python tools/d3d8_census.py LOG
import re,sys
v={}
for l in open(sys.argv[1],'rb'):
    m=re.match(rb'\[census\]     (\w+) (\d+) \(([^)]*)\) x(\d+)',l)
    if m: k=(m[1].decode(),int(m[2])); d=v.setdefault(k,{}); a=m[3].decode(); d[a]=d.get(a,0)+int(m[4])
for k in [('Device',28),('Device',31),('Device',76),('Device',37)]:
    print(*k,'; '.join('%s x%d'%(a,n) for a,n in sorted(v.get(k,{}).items(),key=lambda t:-t[1])[:14]))
s={}
for a,n in v.get(('Device',50),{}).items(): x,y=a.split(); s.setdefault(int(x,16),{})[y]=n
print('render states:','; '.join('%d: %s'%(x,' '.join(sorted(s[x])[:12])) for x in sorted(s)))
s={}
for a,n in v.get(('Device',63),{}).items(): g,x,y=a.split(); s.setdefault((g,int(x,16)),{})[y]=n
print('stage states:','; '.join('%s.%d: %s'%(*x,' '.join(sorted(s[x])[:12])) for x in sorted(s) if x[0] in '012'))
