# net1.sh NAME SECONDS HOSTFILE JOINFILE: host (copy a) and player (copy b) up to the list of games, then each file's lines.
# HX, JX: further options; HE, JE: their programs
cd "$(dirname "$0")/.."; n=$1 s=$2; mapfile -t h < $3; mapfile -t j < $4; export TAIL=1; X=build/commandos3.exe
C=("wait 3500" "key 0x1B" "wait 2000" "key 0x1B" "wait 3500" "hit 400 330" "wait 6000" "hit 400 280" "wait 600" "key 0x28" "wait 900" "shot 0" "key 0x0D" "wait 4500")
bash tools/one.sh ${n}h a $s ${HE:-$X} "--net ${HX:---size 1920x1080}" "${C[@]}" "${h[@]}" >/dev/null &
bash tools/one.sh ${n}j b $s ${JE:-$X} "--net ${JX:---size 1920x1080}" "${C[@]}" "${j[@]}" >/dev/null & wait
cd work/t; I=(); F=; k=0; for f in ${n}h-*.png ${n}j-*.png; do I+=(-i $f); F+="[$k]scale=640:480:force_original_aspect_ratio=decrease,pad=640:480,setsar=1[v$k];"; k=$((k+1)); done
L=; for ((i=0;i<k;i++)); do L+="[v$i]"; done; ffmpeg -nostdin -v error -y "${I[@]}" -filter_complex "$F${L}concat=n=$k:v=1,tile=${COL:-4}x$(((k+${COL:-4}-1)/${COL:-4}))" -frames:v 1 $n.png
grep -a "=== fault" ${n}[hj].log; for r in h j; do echo "$r: $(grep -a -c '\[net\].*send' $n$r.log) sent, $(grep -a -c '\[net\].*got' $n$r.log) got"; done
