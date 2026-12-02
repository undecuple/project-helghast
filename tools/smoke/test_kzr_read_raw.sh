#!/usr/bin/env bash
# Host test for KZ3 patch 2226 (KZR_READ_STRICT): a pending 2185 write is visible to the vertex fetch plan when strict, stale when not;
# the env rule. Builds tools/smoke/test_kzr_read_raw.c with libs/video/rsx_vertex_compact.c of the patched toolkit. Negative controls
# (the mutated header must FAIL the test): the pick ignores strict (always the raw provider), and the env rule defaulting on.
#   nix develop .#ci --command tools/smoke/test_kzr_read_raw.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
V="${KZ3_VTX_DIR:-$PT/libs/video}"
if [[ ! -f "$V/rsx_read_strict.h" ]]; then echo "[test_kzr_read_raw] SKIP: toolkit without patch 2226 ($V; run tools/ps3recomp-patched.sh)"; exit 0; fi
O="$ROOT/build/smoke-host/kzr_read_raw"; mkdir -p "$O/mut"
CC="${CC:-cc}"
W=(-std=gnu11 -Wall -Wextra -Werror -Wno-unused-function -I"$V" -I"$PT/include")
SRC=("$ROOT/tools/smoke/test_kzr_read_raw.c" "$V/rsx_vertex_compact.c" -lm)
$CC "${W[@]}" -O2 "${SRC[@]}" -o "$O/t"
"$O/t"
neg() {   # name, sed expression
  sed "$2" "$V/rsx_read_strict.h" > "$O/mut/rsx_read_strict.h"
  if cmp -s "$V/rsx_read_strict.h" "$O/mut/rsx_read_strict.h"; then echo "[test_kzr_read_raw] FAIL: mutation '$1' did not change the header"; exit 1; fi
  $CC -I"$O/mut" "${W[@]}" -O2 "${SRC[@]}" -o "$O/t_$1"
  if "$O/t_$1" >/dev/null 2>&1; then echo "[test_kzr_read_raw] FAIL: negative control '$1' not detected"; exit 1; fi
  echo "[test_kzr_read_raw] negative control '$1': detected (PASS)"
}
neg pickraw 's#return strict ? draining : raw;#return (void)strict, (void)draining, raw;#'
neg envdefaulton 's#return v \&\& v\[0\] \&\& v\[0\] != .0.;#return !(v \&\& v[0] == 48);#'
# Glue: the fetch plan's provider in rsx_live_draw.c is chosen by the pick (a raw g.guest_ptr there is the gap), the switch is read once.
LD="$V/rsx_live_draw.c"
if [[ -f "$LD" ]]; then
  glue() { grep -A3 'rsx_vertex_fetch_plan_init(' "$1" | grep -q 'rsx_read_strict_pick(ld_read_strict()'; }
  glue "$LD" || { echo "[test_kzr_read_raw] FAIL: rsx_live_draw.c does not hand the fetch plan the picked provider"; exit 1; }
  sed 's#rsx_read_strict_pick(ld_read_strict(), (rsx_rs_ptr_fn)g.guest_ptr, ld_fetch_guest_ptr)#(rsx_rs_ptr_fn)g.guest_ptr#' "$LD" > "$O/mut/ld_glue.c"
  if glue "$O/mut/ld_glue.c"; then echo "[test_kzr_read_raw] FAIL: glue negative control not detected"; exit 1; fi
  echo "[test_kzr_read_raw] glue check and its negative control: PASS"
  [[ $(grep -c 'getenv("KZR_READ_STRICT")' "$LD") == 1 ]] || { echo "[test_kzr_read_raw] FAIL: KZR_READ_STRICT must be read exactly once"; exit 1; }
fi
echo "[test_kzr_read_raw] PASS"
