#!/bin/bash
# bisect.sh NAME SECONDS LO HI [LO HI ...]: the original code with the ranges lifted, hidden. "ok" when it runs to the end of the time.
cd "$(dirname "$0")/.."; N=$1; S=$2; shift 2; A=""; while [ $# -gt 1 ]; do A="$A --lift-range $1 $2"; shift 2; done
[ -d work/g/$N ] || { mkdir -p work/g/$N; cp -rl game/* work/g/$N/; rm -rf work/g/$N/Output; cp -r game/Output work/g/$N/Output; }
timeout $((S+10)) ./build/commandos3.exe --run --headless --game work/g/$N --watchdog $S $A > work/t/bi-$N.log 2>&1
grep -qa '^\[watchdog\]' work/t/bi-$N.log && r=ok || r=BAD; echo "$N $A: $r $(grep -a 'in lifted\|frames$' work/t/bi-$N.log | head -1)"
