#!/usr/bin/env bash
# Host test for KZ3 patch 1168 (no lost wakeup with KZ3_SPURS_WAKE_SKIP): plain, ASan and TSan builds, modes 0/1 and the
# negative control (mode 2). Run: nix develop .#re --command tools/spu/test_spurs_wake_skip.sh [seconds-per-run-ms]
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
INC="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}/runtime/spu"
OUT="${TMPDIR:-/tmp}/kz3-wake-skip-test.$$"; mkdir -p "$OUT"; trap 'rm -rf "$OUT"' EXIT
MS="${1:-2000}"; rc=0
for san in none address thread; do
  flags=(-O1 -g -pthread -I"$INC"); [[ $san != none ]] && flags+=("-fsanitize=$san")
  cc "${flags[@]}" -o "$OUT/t_$san" "$ROOT/tools/spu/test_spurs_wake_skip.c"
  for m in 0 1 2; do echo "== $san mode $m"; "$OUT/t_$san" "$m" "$MS" || rc=1; done
done
exit $rc
