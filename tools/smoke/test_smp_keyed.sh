#!/usr/bin/env bash
# Host test for KZ3 patch 2214 (KZ3_SMP_KEYED=2, counting probe): the used-unit keyed sampler-table lookup (rsx_smp_keyed.h)
# against linear reference models, built twice (real hash; every key in one bucket); negative controls (-DSMP_KEYED_BROKEN
# ignores the mask in the compare; header mutations: exact probe without the key check, reset that keeps the index, a
# preflight that uses only the exact probe) and a source check that the draw path, the resets and the flip call the probe.
# No game data, no GPU; SKIP without patch 2214.
#   nix develop .#re --command tools/sandbox.sh -- tools/smoke/test_smp_keyed.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
V="${KZ3_VTX_DIR:-$PT/libs/video}"
if [[ ! -f "$V/rsx_smp_keyed.h" ]]; then echo "[test_smp_keyed] SKIP: toolkit without patch 2214 ($V; run tools/ps3recomp-patched.sh)"; exit 0; fi
O="$ROOT/build/smoke-host/smp_keyed"; mkdir -p "$O/mut"
CC="${CC:-cc}"
W="-std=gnu11 -Wall -Wextra -Werror -Wno-unused-function -O1 -g"
T="$ROOT/tools/smoke/test_smp_keyed.c"
FORCE=(-DFORCED_HASH '-DRSX_SMPK_HASH(m,s)=((void)(m),(void)(s),7ull)')
$CC $W -I"$V" "$T" -o "$O/t"
"$O/t"
$CC $W -I"$V" "${FORCE[@]}" "$T" -o "$O/t_forced"
"$O/t_forced"
must_fail() {   # name, binary: the control must FAIL A CHECK (exit 1); a pass, a hang (timeout 124) or a crash does not count
  local rc=0; timeout 20 "$2" >/dev/null 2>&1 || rc=$?
  if [[ "$rc" -ne 1 ]]; then echo "[test_smp_keyed] FAIL: negative control '$1' not detected as a failed check (exit $rc)"; exit 1; fi
  echo "[test_smp_keyed] negative control '$1': detected (PASS)"
}
# the broken variant the patch header names: the compare ignores the mask
$CC $W -I"$V" -DSMP_KEYED_BROKEN "$T" -o "$O/t_broken"
must_fail broken_mask "$O/t_broken"
neg() {   # name, sed expression, extra cflags: the mutated header must FAIL the test
  local name="$1" expr="$2"; shift 2
  sed "$expr" "$V/rsx_smp_keyed.h" > "$O/mut/rsx_smp_keyed.h"
  if cmp -s "$V/rsx_smp_keyed.h" "$O/mut/rsx_smp_keyed.h"; then echo "[test_smp_keyed] FAIL: mutation '$name' did not change the header"; exit 1; fi
  $CC $W -I"$O/mut" "$@" "$T" -o "$O/t_$name"
  must_fail "$name" "$O/t_$name"
}
neg nokeyeq 's#/\*KEYEQ\*/ if (e < k->n && rsx_smpk_key_eq(k, e, mask, slots)) return (int)e;#if (e < k->n) return (int)e;#' "${FORCE[@]}"
neg noreset 's#/\*RESET\*/ memset(k->idx, 0, sizeof k->idx);#(void)0;#'
neg takegate 's#/\*GATE\*/ if (p->flip_wraps_ex > 0u) { p->flips_wrap_ex++; if (p->flip_wraps_co < p->flip_wraps_ex) p->flips_fewer_co++; }#if (p->flip_take_ex > RSX_SMPK_CAP) { p->flips_wrap_ex++; if (p->flip_take_co <= RSX_SMPK_CAP) p->flips_fewer_co++; }#'
neg flush_exact_only 's#return rsx_smpk_lookup(k, mask, slots, NULL) == RSX_SMPK_MISS;#return rsx_smpk_find_exact(k, mask, slots) < 0;#'
# the sources must call the probe at the draw, the resets and the flip
if [[ -f "$V/rsx_live_draw.c" ]]; then
  srcchk() { local n; n=$(grep -cF -- "$2" "$1" || true); [[ "$n" -ge "$3" ]] || { echo "[test_smp_keyed] FAIL: $1 lacks '$2' (found $n, need $3)"; return 1; }; }
  F="$V/rsx_live_draw.c"
  srcchk "$F" '#include "rsx_smp_keyed.h"' 1
  srcchk "$F" 'ld_smpk_note(smp_slots);' 1
  srcchk "$F" 'ld_smpk_reset();   /* patch 2214 */' 3
  srcchk "$F" 'ld_smpk_flip(); ld_smpk_reset();' 1
  srcchk "$F" 'if (srv_ring_full) ld_smpk_reset(); else ld_smpk_real_wrap();' 1
  srcchk "$F" 'getenv("KZ3_SMP_KEYED")' 1
  srcchk "$F" 'ld_smpk_take_fail(); D3D12_GPU_DESCRIPTOR_HANDLE invalid' 1
  # the keyed shadow gets the draw's used-unit mask (patch 2045's g_ld_fp_units_cur), not all units or a stale value
  MASKSITE='rsx_smpk_probe_note(&g_ld_smpk, g_ld_fp_units_cur & RSX_SMPK_ALL, slots);'
  srcchk "$F" "$MASKSITE" 1
  # the note sits outside the smptbl/desc timers, then the timers, then the real lookup (same slots, same draw)
  grep -A3 -F 'ld_smpk_note(smp_slots);' "$F" | tr -d ' \n' | grep -qF 'LDW_T0(smptbl_t0);LDT_T0(dsc2_t0);constD3D12_GPU_DESCRIPTOR_HANDLEstbl=sampler_table(smp_slots);' \
    || { echo "[test_smp_keyed] FAIL: ld_smpk_note is not just before the smptbl/desc timers and sampler_table"; exit 1; }
  # source-check controls: a missing note and a note fed all 16 units must both be caught
  grep -vF 'ld_smpk_note(smp_slots);' "$F" > "$O/mut/rsx_live_draw.c"
  if srcchk "$O/mut/rsx_live_draw.c" 'ld_smpk_note(smp_slots);' 1 >/dev/null 2>&1; then echo "[test_smp_keyed] FAIL: source-check control (no note) not detected"; exit 1; fi
  sed 's#g_ld_fp_units_cur & RSX_SMPK_ALL, slots#RSX_SMPK_ALL, slots#' "$F" > "$O/mut/rsx_live_draw.c"
  if srcchk "$O/mut/rsx_live_draw.c" "$MASKSITE" 1 >/dev/null 2>&1; then echo "[test_smp_keyed] FAIL: source-check control (mask) not detected"; exit 1; fi
  echo "[test_smp_keyed] source check + negative controls: PASS"
fi
echo "[test_smp_keyed] PASS"
