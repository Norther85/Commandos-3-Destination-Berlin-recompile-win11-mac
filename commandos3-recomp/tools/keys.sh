# keys.sh: Ctrl+F9 to F12 must do nothing in the game, F9 (map) and F11 (camera) must
cd "$(dirname "$0")/.."; X=build/commandos3.exe; export TAIL=1
K=("wait 3500" "key 0x1B" "wait 2000" "key 0x1B" "wait 3500" "click 400 290" "wait 2500" "click 400 370" "wait 11000" "ckey 0x78" "wait 900" "shot a" "ckey 0x78" "wait 700" "ckey 0x7A" "wait 900" "shot b" "ckey 0x7A" "wait 700" "key 0x78" "wait 900" "shot c" "key 0x78" "wait 900" "shot d" "quit")
bash tools/one.sh k1 a 45 $X "--size 1920x1080" "${K[@]}" >/dev/null &
bash tools/one.sh k2 b 45 $X "--size 1920x1080" "${K[@]}" >/dev/null &
bash tools/one.sh k3 c 45 $X "--size 1920x1080" "${K[@]}" >/dev/null &
bash tools/one.sh k4 d 45 $X "--size 1920x1080" "${K[@]}" >/dev/null & wait
cd work/t; I=(); F=; L=; n=0; for r in k1 k2 k3 k4; do for s in a b c d; do I+=(-i $r-$s.png); F+="[$n]scale=480:270,setsar=1[v$n];"; L+="[v$n]"; n=$((n+1)); done; done
ffmpeg -nostdin -v error -y "${I[@]}" -filter_complex "$F${L}concat=n=$n:v=1,tile=4x4" -frames:v 1 keys.png; grep -a -c "=== fault" k[1-4].log
