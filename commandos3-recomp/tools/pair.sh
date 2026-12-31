# pair.sh NAME: two players to the match, both give two orders, then pictures; HX JX HE JE as in net1.sh
cd "$(dirname "$0")/.."; n=$1; H=work/t/$n.nh J=work/t/$n.nj
printf '%s\n' "hit 279 500" "wait 19000" "hit 280 410" "wait 3500" "hit 280 410" "wait 8000" "key 0x31" "wait 700" "move 1000 400" "wait 500" "shot b" "click 1000 400" "wait 5000" "shot c" "wait 1500" "move 1150 330" "wait 400" "click 1150 330" "wait 7000" "shot d" > $H
printf '%s\n' "wait 4000" "hit 519 500" "wait 5000" "hit 400 280" "wait 600" "shot 1" "hit 279 535" "wait 4500" "shot 2" "wait 16000" "key 0x31" "wait 700" "move 800 700" "wait 500" "shot b" "click 800 700" "wait 5000" "shot c" "wait 1500" "move 900 560" "wait 400" "click 900 560" "wait 7000" "shot d" > $J
# LOW=j or h: that one plays at 800x600; PEND: a line for the player before the last wait; JOINONLY=1: JOIN without choosing the line
[ "$LOW" = j ] && sed -i 's/800 700/420 260/g; s/900 560/520 330/g' $J; [ "$LOW" = h ] && sed -i 's/1000 400/420 260/g; s/1150 330/520 330/g' $H
[ -n "$PEND" ] && { sed -i '$d' $J; printf '%s\n' "$PEND" "wait 2500" "shot d" >> $J; }
[ -n "$JOINONLY" ] && sed -i '/400 280/d' $J
COL=4 bash tools/net1.sh $n ${S:-80} $H $J
grep -a -h "\[check\]\|\[net\] our" work/t/$n[hj].log | cut -c1-120 | tail -8
python - $n <<'E2'
import re,sys
def rd(r):
    o={};g={}
    for l in open('work/t/%s%s.log'%(sys.argv[1],r),errors='replace'):
        m=re.match(r'\[sum\] (own|got) turn (\d+) (\w+)',l)
        if m: (o if m[1]=='own' else g)[int(m[2])]=m[3]
    return o,g
a,ag=rd('h'); b,bg=rd('j'); c=sorted(set(a)&set(b)); d=[t for t in c if a[t]!=b[t]]
print('host sums %d (got %d), player %d (got %d); in both %d, different %d %s; distinct values %d'%(len(a),len(ag),len(b),len(bg),len(c),len(d),d[:5],len({a[t] for t in c})))
E2
