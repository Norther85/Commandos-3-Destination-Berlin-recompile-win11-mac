#!/bin/bash
# one.sh NAME GAMECOPY SECONDS EXE "args" "line"...: hidden run with its own game copy
cd "$(dirname "$0")/.."; P=$(cygpath -m "$PWD"); T=$P/work/t; n=$1 g=$2 s=$3 x=$4 a=$5; shift 5
rm -f work/t/$n-*.bmp work/t/$n-*.png; : > work/t/$n.txt
for l in "$@"; do case "$l" in hit*) printf '%s\n' "move ${l#hit }" "wait 500" "click ${l#hit }";; shot*) echo "shot $T/$n-${l#shot }.bmp";; tut) printf '%s\n' "wait 3500" "key 0x1B" "wait 2000" "key 0x1B" "wait 3500" "click 400 290" "wait 2500" "click 400 290" "wait 2500" "click 400 244" "wait 2500" "click 400 554" "wait 6000" "key 0x1B" "wait 3000";; *) echo "$l";; esac >> work/t/$n.txt; done
timeout $((s+12)) $x --run --headless --game $P/work/g/$g --control work/t/$n.txt --watchdog $s $a > work/t/$n.log 2>&1
for b in work/t/$n-*.bmp; do [ -f $b ] && ffmpeg -nostdin -v error -y -i $b ${b%.bmp}.png && rm $b; done
echo "== $n"; grep -av '^\[sound\] buffer\|control\|^\[shot\|  0x\|bind\|^\[file\] read' work/t/$n.log | cut -c1-150 | tail -${TAIL:-8}
