#!/usr/bin/env bash
# Throwaway: measures how often PPSSPPHeadless 2.0 dies on this runner, per option set, and gets a
# backtrace of one crash. Runs inside the skiff-ppsspp image with the EBOOTs at /src/pbp.
set -u
MODE="${1:-rates}"
RUNS="${RUNS:-15}"
BASE=(--graphics=software --timeout=30 --nand="$SKIFF_PPSSPP_NAND")
WORK="$(mktemp -d)"

echo "== host"
grep -m1 'model name' /proc/cpuinfo
grep -m1 '^flags' /proc/cpuinfo | tr ' ' '\n' | grep -E '^(avx|avx2|avx512f|fma|bmi2|sse4_2|lzcnt|movbe)$' | tr '\n' ' '
echo
df -h /dev/shm | tail -1

variant() {
  local label="$1" target="$2" name="$3"
  shift 3
  local ok=0 crash=0 other=0 codes=""
  cp -R "/src/pbp/$target" "$WORK/$target"
  for _ in $(seq 1 "$RUNS"); do
    PPSSPPHeadless "${BASE[@]}" "$@" "$WORK/$target/EBOOT.PBP" >"$WORK/out" 2>/dev/null
    code=$?
    if grep -q "^SKIFF $name OK" "$WORK/out"; then ok=$((ok + 1)); elif [[ $code -ge 128 ]]; then crash=$((crash + 1)); codes+=" $code"; else other=$((other + 1)); codes+=" $code"; fi
  done
  rm -rf "${WORK:?}/$target"
  printf '%-22s %-12s ok %2d  crash %2d  other %2d %s\n' "$label" "$target" "$ok" "$crash" "$other" "$codes"
}

if [[ "$MODE" == rates ]]; then
echo "== crash rates ($RUNS runs each)"
for t in "skiff_bench|BENCH NO ARK" "skiff_app_smoke|APP SMOKE" "skiff_selftest|SELFTEST"; do
  target="${t%%|*}"
  name="${t#*|}"
  variant default "$target" "$name"
  variant cpu=ir "$target" "$name" --cpu=ir
  variant cpu=interpreter "$target" "$name" --cpu=interpreter
  variant vertex-jit=false "$target" "$name" --vertex-jit=false
done

exit 0
fi

echo "== backtrace of the first crash (default options, bench)"
cp -R /src/pbp/skiff_bench "$WORK/bench"
# shellcheck disable=SC2016 # gdb expressions, not shell ones
for attempt in $(seq 1 40); do
  gdb -q -batch -ex 'handle SIGSEGV nostop noprint pass' -ex run -ex 'info signal' \
    -ex 'p $_siginfo' -ex 'thread apply all bt 25' -ex 'info registers rip rsp' -ex 'x/8i $pc-16' \
    --args PPSSPPHeadless "${BASE[@]}" "$WORK/bench/EBOOT.PBP" >"$WORK/gdb" 2>&1
  if grep -q 'SIGBUS' "$WORK/gdb"; then
    echo "crashed on attempt $attempt"
    grep -v '^\(SKIFF\|PASS\|FAIL\|  \)' "$WORK/gdb" | tail -250
    exit 0
  fi
done
echo "no SIGBUS under gdb in 40 attempts"
tail -20 "$WORK/gdb"
