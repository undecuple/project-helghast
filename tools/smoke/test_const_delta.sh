#!/usr/bin/env bash
# Host test for KZ3 patch 2216 (KZ3_CONST_DELTA, default off): rsx_vp_const_use against the decompiler's HLSL, and
# >= 30000 simulated draws (real rsx_dispatch.c, rsx_vp_decompiler.c, rsx_pso_memo.h, rsx_const_delta.h) where the bytes
# at each draw's vertex CBV over the program's read set + tail, and each pixel block, equal a full copy; verify mode's
# used-set check (ld_cd_hlsl_covered) passes the scanned mask and rejects a dropped slot or a non-full indexed mask. Five
# negative controls (a010 store without its dirty bit, reuse without the written-superset check, index_const ignored,
# pixel reuse ignoring alpha_ref, ld_cd_hlsl_covered ignoring the mask) must FAIL; a source check that rsx_live_draw.c wires the switch. gcc and clang at -O0 and -O2,
# plus ASan/UBSan. No game data, no GPU; SKIP without patch 2216.
#   nix develop .#re --command tools/sandbox.sh -- tools/smoke/test_const_delta.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
V="$PT/libs/video"
if [[ ! -f "$V/rsx_const_delta.h" || ! -d "$PT/include" ]]; then
  echo "[test_const_delta] SKIP: toolkit without patch 2216 ($V; run tools/ps3recomp-patched.sh)"; exit 0; fi
O="$ROOT/build/smoke-host/const_delta"; mkdir -p "$O/mut"
W=(-std=gnu11 -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-parameter -Wno-cpp)   # -Wno-cpp: the -O0 build under a _FORTIFY_SOURCE toolchain

# build DIR CC OPT OUT [extra flags]: the test against the sources in DIR (the toolkit's own .c files are compiled
# with -w, their warnings are not this test's business)
build() {
  local dir="$1" cc="$2" opt="$3" out="$4"; shift 4
  local objs=()
  for f in rsx_dispatch rsx_vp_decompiler rsx_fp_decompiler; do
    "$cc" -std=gnu11 -w "$opt" "$@" -I"$dir" -I"$V" -I"$PT/include" -c "$dir/$f.c" -o "$out.$f.o"; objs+=("$out.$f.o"); done
  "$cc" "${W[@]}" "$opt" "$@" -I"$dir" -I"$V" -I"$PT/include" "$ROOT/tools/smoke/test_const_delta.c" "${objs[@]}" -o "$out" -lm
}
have() { command -v "$1" >/dev/null 2>&1; }

CCS=("${CC:-cc}"); have clang && [[ "${CC:-cc}" != clang ]] && CCS+=(clang)
for cc in "${CCS[@]}"; do
  for opt in -O0 -O2; do
    build "$V" "$cc" "$opt" "$O/t_$(basename "$cc")$opt"
    "$O/t_$(basename "$cc")$opt" | tail -2
    [[ ${PIPESTATUS[0]} -eq 0 ]] || { echo "[test_const_delta] FAIL ($cc $opt)"; exit 1; }
    echo "[test_const_delta] $cc $opt: PASS"
  done
done
if echo "int main(void){return 0;}" | "${CC:-cc}" -fsanitize=address,undefined -x c - -o "$O/probe" 2>/dev/null && "$O/probe"; then
  build "$V" "${CC:-cc}" -O1 "$O/t_asan" -g -fsanitize=address,undefined -fno-sanitize-recover=all
  "$O/t_asan" | tail -1
  [[ ${PIPESTATUS[0]} -eq 0 ]] || { echo "[test_const_delta] FAIL (ASan/UBSan)"; exit 1; }
  echo "[test_const_delta] ASan/UBSan: PASS"
else
  echo "[test_const_delta] ASan/UBSan: not available with ${CC:-cc} (skipped)"
fi

# Negative controls: copy the sources, mutate one file with sed, the test must FAIL.
neg() {   # name, file, sed expression
  local d="$O/mut/$1"; mkdir -p "$d"
  for f in rsx_dispatch.c rsx_dispatch.h rsx_vp_decompiler.c rsx_vp_decompiler.h rsx_fp_decompiler.c rsx_const_delta.h rsx_pso_memo.h; do cp "$V/$f" "$d/$f"; done
  sed "$3" "$V/$2" > "$d/$2"
  if cmp -s "$V/$2" "$d/$2"; then echo "[test_const_delta] FAIL: mutation '$1' did not change $2"; exit 1; fi
  build "$d" "${CC:-cc}" -O1 "$d/t"
  if "$d/t" >/dev/null 2>&1; then echo "[test_const_delta] FAIL: negative control '$1' not detected"; exit 1; fi
  echo "[test_const_delta] negative control '$1': detected (PASS)"
}
neg a010_nodirty  rsx_dispatch.h      's#/\*A010\*/ rsx_dsp_const_dirty(rsx, slot);#/*A010*/ (void)0;#'
neg no_written    rsx_const_delta.h   's#/\*WRITTEN\*/ ld_cd_subset(used, r->written) &&#/*WRITTEN*/#'
neg no_index      rsx_vp_decompiler.c 's#if (/\*INDEX\*/ index_const) idx = 1;#if (/*INDEX*/ 0) idx = 1;#'
neg no_alpha      rsx_const_delta.h   's#/\*ALPHA\*/ memcmp(&p->alpha_ref, &alpha_ref, sizeof alpha_ref) == 0 &&#/*ALPHA*/#'
neg no_hcov       rsx_const_delta.h   's#if (/\*HCOV\*/ !(mask\[n >> 6\] >> (n \& 63u) \& 1u)) return 0;#if (/*HCOV*/ 0) return 0;#'

# Source check: rsx_live_draw.c wires the switch (read once at init), the a010 store helper, the used set from get_pso,
# the invalidations next to every LD_CB_REUSE one, and the pixel generation at every ps_cb cursor restart.
if [[ -f "$V/rsx_live_draw.c" ]]; then
  F="$V/rsx_live_draw.c"
  srcchk() { local n; n=$(grep -cF -- "$2" "$1" || true); [[ "$n" -ge "$3" ]] || { echo "[test_const_delta] FAIL: $1 lacks '$2' (found $n, need $3)"; return 1; }; }
  srcchk "$F" 'const char* e = getenv("KZ3_CONST_DELTA");' 1
  srcchk "$F" 'rsx_dsp_const_store(&g.rsx, 108 + i / 4, i % 4,' 1
  srcchk "$F" 'cb_reused = ld_cd_vertex(&cb_slot, xf);' 1
  srcchk "$F" 'memcpy(g_ld_current_pso.cmask, pv->cmask, sizeof g_ld_current_pso.cmask); g_ld_current_pso.cmask_ok = 1;' 1
  # With patch 2217 (rsx_ring_reset.h) every ring-cursor reset goes through rsx_rr_apply: the cb and ps_cb side effects
  # live there once (test_o5_motion.sh checks each site's mask against the golden table, including these two columns).
  RR="$V/rsx_ring_reset.h"
  if [[ -f "$RR" ]]; then
    srcchk "$RR" 'if (mask & RR_CB) { *c->cb = 0; ld_cbr_invalidate(c->cbr); ld_cd_invalidate(c->cd); }' 1
    srcchk "$RR" 'if (mask & RR_PSCB) { *c->pscb = 0; (*c->pcb_gen)++; }' 1
    srcchk "$F" '&g_ld_cd, &g_ld_cd_pcb_gen,' 1
    sed 's#ld_cbr_invalidate(c->cbr); ld_cd_invalidate(c->cd); }#ld_cbr_invalidate(c->cbr); }#' "$RR" > "$O/mut/rsx_ring_reset.h"
    if srcchk "$O/mut/rsx_ring_reset.h" 'if (mask & RR_CB) { *c->cb = 0; ld_cbr_invalidate(c->cbr); ld_cd_invalidate(c->cd); }' 1 >/dev/null 2>&1; then
      echo "[test_const_delta] FAIL: ring-reset source-check control not detected"; exit 1; fi
    # patch 2238's ld_ab_apply (RSX_AB_ACT_CD_INVAL) drops the cd/pcb/cbr records on a same-run toggle: that is a record invalidation, not a ring-cursor reset, so exactly that one line is the sanctioned exception
    n=$(grep -E 'g_ld_cd_pcb_gen\+\+|ld_cbr_invalidate\(&g_ld_cbr\)' "$F" | grep -vc 'if (a & RSX_AB_ACT_CD_INVAL)' || true)
    [[ "$n" == 0 ]] || { echo "[test_const_delta] FAIL: $n direct cb/pcb side effect(s) outside ld_ring_reset"; exit 1; }
  else
  srcchk "$F" 'ld_cbr_invalidate(&g_ld_cbr); ld_cd_invalidate(&g_ld_cd);' 5
  srcchk "$F" 'g.ps_cb_used = 0; g_ld_cd_pcb_gen++;' 5
  fi
  srcchk "$F" 'ld_cd_flip();   /* patch 2216 */' 2
  srcchk "$F" 'return on && !g_ld_cd_mode;' 1
  srcchk "$F" 'ld_cd_hlsl_note(vs_hlsl, g_ld_current_pso.cmask, key, "get_pso");' 1
  srcchk "$F" 'ld_cd_hlsl_note(vs_hlsl, m, key, "prewarm");' 1
  # get_pso: the cmask copy sits inside patch 2163's if (pm) body and is gated on the switch, so the size-scan else
  # still pairs with if (pm) (switch off = the unchanged path); the line before that else must close the if (pm) block
  srcchk "$F" 'if (g_ld_cd_mode && pv->instrs && !pv->cidx) {' 1
  else_ok() { local prev; prev=$(grep -B1 -F 'else vp_instrs = rsx_vp_program_size_instrs(vp_uc, (RSX_DSP_VP_INSTR - start) * 16);' "$1" | head -1)
    [[ "$prev" =~ ^[[:space:]]*\}[[:space:]]*$ ]]; }
  else_ok "$F" || { echo "[test_const_delta] FAIL: get_pso's size-scan else does not follow the if (pm) block"; exit 1; }
  # control: the round-1 shape (cmask if between if (pm) and its else) must fail the check
  awk '/else vp_instrs = rsx_vp_program_size_instrs\(vp_uc, \(RSX_DSP_VP_INSTR - start\) \* 16\);/ { print "        memcpy(g_ld_current_pso.cmask, pv->cmask, 64); g_ld_current_pso.cmask_ok = 1; }" } { print }' "$F" > "$O/mut/else_shape.c"
  if else_ok "$O/mut/else_shape.c"; then echo "[test_const_delta] FAIL: else-pairing control not detected"; exit 1; fi
  # every remaining direct store into g.rsx.constants would bypass the dirty set
  if grep -nE 'g\.rsx\.constants\[[^]]*\]\[[^]]*\] *=[^=]' "$F"; then echo "[test_const_delta] FAIL: a direct g.rsx.constants store bypasses rsx_dsp_const_store"; exit 1; fi
  n_inv=$(grep 'ld_cbr_invalidate(&g_ld_cbr)' "$F" | grep -vc 'if (a & RSX_AB_ACT_CD_INVAL)' || true);   # 2238's ld_ab_apply line drops cd, pcb and cbr together (checked below)
  [[ "$(grep -c 'if (a & RSX_AB_ACT_CD_INVAL) { ld_cd_invalidate(&g_ld_cd); g_ld_cd_pcb.valid = 0; ld_cbr_invalidate(&g_ld_cbr); }' "$F")" == 1 ]] || { echo "[test_const_delta] FAIL: ld_ab_apply's CD_INVAL line changed"; exit 1; }
  n_both=$(grep -c 'ld_cbr_invalidate(&g_ld_cbr); ld_cd_invalidate(&g_ld_cd);' "$F" || true)
  [[ "$n_inv" == "$n_both" ]] || { echo "[test_const_delta] FAIL: $n_inv LD_CB_REUSE invalidations, only $n_both also invalidate the const-delta record"; exit 1; }
  if [[ ! -f "$V/rsx_ring_reset.h" ]]; then
  grep -v 'ld_cbr_invalidate(&g_ld_cbr); ld_cd_invalidate(&g_ld_cd);' "$F" > "$O/mut/rsx_live_draw.c"
  if srcchk "$O/mut/rsx_live_draw.c" 'ld_cbr_invalidate(&g_ld_cbr); ld_cd_invalidate(&g_ld_cd);' 5 >/dev/null 2>&1; then
    echo "[test_const_delta] FAIL: source-check control not detected"; exit 1; fi
  fi
  echo "[test_const_delta] source check + negative control: PASS"
fi
echo "[test_const_delta] PASS"
