#!/bin/bash
# Float vs double check (port test tool): runs the same headless bot script on the desktop double build
# (build/pc) and the float build (build/pcf, cmake -DSUGAR_LUA_FLOAT=ON, the PSP's number type), then reports
# every frame dump that differs and the first point where the two RNG call logs part.
#   tools/test/float_check.sh [frames=6000] [every=100] [--reseed]
# --reseed calls srand(4242) at each new_level so a floor's board can be compared even when the menus before it
# consumed the RNG differently.
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
FRAMES=${1:-6000}; EVERY=${2:-100}; EXTRA=()
[ "$3" = "--reseed" ] && EXTRA=(--patch "$ROOT/tools/test/reseed_floor.lua")
PRESS=$(python3 -c "print(','.join(f'{f}:a:4' for f in range(300,1900,120)))")
OUT=${OUT:-/tmp/float_check}; rm -rf "$OUT"
for b in pc pcf; do
  D=$OUT/$b; mkdir -p "$D/dump"
  ln -s "$ROOT/extracted" "$D/extracted"; ln -s "$ROOT/game" "$D/game"; ln -s "$ROOT/runtime" "$D/runtime"
  (cd "$D" && "$ROOT/build/$b/sugar_headless" --psp --pad --fixedseed --virtclock "${EXTRA[@]}" \
     --patch "$ROOT/tools/test/start_lvl5.lua" --patch "$ROOT/tools/test/autoplay.lua" \
     --patch "$ROOT/tools/test/rng_log.lua" --press "$PRESS" --frames "$FRAMES" --dump dump --every "$EVERY" \
     > log.txt 2>&1) &
done
wait
n=0; d=0
for f in "$OUT"/pc/dump/*.png; do
  n=$((n+1)); b=$(basename "$f")
  if ! cmp -s "$f" "$OUT/pcf/dump/$b"; then d=$((d+1)); echo "differs: $b"; fi
done
echo "frames: $d of $n differ"
python3 - "$OUT/pc/rng.log" "$OUT/pcf/rng.log" <<'PY'
import sys
a=open(sys.argv[1]).read().splitlines(); b=open(sys.argv[2]).read().splitlines()
for i,(x,y) in enumerate(zip(a,b)):
    if x!=y:
        print("RNG logs part at call %d:\n  double: %s\n  float:  %s" % (i+1, x, y)); break
else:
    print("RNG logs equal over %d calls" % min(len(a),len(b)))
PY
