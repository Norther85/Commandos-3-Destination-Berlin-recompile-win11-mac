#!/bin/bash
# A hidden test run: drive.sh NAME SECONDS "line" "line" ... (the lines of --control, host.c).
# Pictures go to work/t/NAME-*.png, the log to work/t/NAME.log.
cd "$(dirname "$0")/.."; T=$(cygpath -m "$PWD")/work/t; mkdir -p work/t; N=$1; S=$2; shift 2
rm -f work/t/$N-*.bmp work/t/$N-*.png; : > work/t/$N.txt
for l in "$@"; do case "$l" in shot*) echo "shot $T/$N-${l#shot }.bmp";; *) echo "$l";; esac >> work/t/$N.txt; done
timeout $((S+15)) ./${BUILD_DIR:-build}/commandos3.exe --run --headless --control work/t/$N.txt --watchdog $S $COMM3_ARGS > work/t/$N.log 2>&1
for b in work/t/$N-*.bmp; do [ -f "$b" ] && ffmpeg -v error -y -i "$b" "${b%.bmp}.png" && rm "$b"; done
grep -av '^  0x\|bind\|^thread\|^\[control\|^\[shot\|present\]' work/t/$N.log | cut -c1-170 | uniq -c | tail -${TAIL:-25}
