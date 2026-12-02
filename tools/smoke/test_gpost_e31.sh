#!/usr/bin/env bash
# Host test for KZ3 patch 2237 (KZ3_GPOST_E31, the S36 Upsample-over on the GPU): the integer model of rsx_gpost_e31.h (the C twin
# of its HLSL) against a per-tile SPU reference (independent in structure, sharing the model's G9 edge and odd-th origin
# ASSUMPTIONs, which only a mode-2 run checks), the claim ring's frame association, the idx0 state after a GPU over, the views per remap, the claim-word order shared with
# port/spu/kz3_gpost.h, the verify counters and the HLSL string; negative controls: mutated copies of the header must FAIL
# (each mutation is one plausible model error); a source check that rsx_live_draw.c / cellGcmSys.c call the new functions where
# the design puts them. No game data, no GPU; SKIP without patch 2237. Honours $CC (run it under gcc and clang).
#   nix develop .#re --command tools/sandbox.sh -- tools/smoke/test_gpost_e31.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
[[ "$PT" = /* ]] || PT="$ROOT/$PT"
V="${KZ3_VTX_DIR:-$PT/libs/video}"
if [[ ! -f "$V/rsx_gpost_e31.h" ]]; then echo "[test_gpost_e31] SKIP: toolkit without patch 2237 ($V; run tools/ps3recomp-patched.sh)"; exit 0; fi
O="$ROOT/build/smoke-host/gpost_e31"; mkdir -p "$O/mut"
CC="${CC:-cc}"
echo "[test_gpost_e31] compiler: $CC = $($CC --version 2>&1 | head -1)"
W="-std=gnu11 -Wall -Wextra -Werror -Wno-unused-function -O1 -g"
$CC $W -I"$V" -I"$ROOT/port/spu" "$ROOT/tools/smoke/test_gpost_e31.c" -o "$O/t"
"$O/t"
neg() {   # name, sed expression: the mutated header must FAIL the test
  sed "$2" "$V/rsx_gpost_e31.h" > "$O/mut/rsx_gpost_e31.h"
  if cmp -s "$V/rsx_gpost_e31.h" "$O/mut/rsx_gpost_e31.h"; then echo "[test_gpost_e31] FAIL: mutation '$1' did not change the header"; exit 1; fi
  $CC $W -I"$O/mut" -I"$ROOT/port/spu" "$ROOT/tools/smoke/test_gpost_e31.c" -o "$O/t_$1"
  if "$O/t_$1" >/dev/null 2>&1; then echo "[test_gpost_e31] FAIL: negative control '$1' not detected"; exit 1; fi
  echo "[test_gpost_e31] negative control '$1': detected (PASS)"
}
neg weights   's#o\[c\] = (uint8_t)((3u \* h0 + h1) >> 4);   /\*E31_UP\*/#o[c] = (uint8_t)((2u * h0 + 2u * h1) >> 4);#'     # 8/8 weights instead of 9/3/3/1
neg shift7    's#const uint32_t v = a\[c\] + ((b\[c\] \* k) >> 8);   /\*E31_OVER\*/#const uint32_t v = a[c] + ((b[c] * k) >> 7);#'   # >>7
neg noclamp   's#o\[c\] = (uint8_t)(v > 255u ? 255u : v);           /\*E31_CLAMP\*/#o[c] = (uint8_t)v;#'                     # low byte, no clamp
neg dstalpha  's#const uint32_t k = 256u - a\[0\];   /\*E31_ALPHA\*/#const uint32_t k = 256u - b[0];#'                             # the earlier formula: alpha from idx0
neg round     's#o\[c\] = (uint8_t)((3u \* h0 + h1) >> 4);   /\*E31_UP\*/#o[c] = (uint8_t)((3u * h0 + h1 + 8u) >> 4);#'     # round to nearest
neg oddrow    's#    if ((th & 1u) && th > 1u && ty == th - 1u) ty--;   /\*E31_ODD_TH\*/##'                                    # odd th: no duplicated last row
neg newest    's#if (!s || s == a->done_seq || s <= a->seq_at_flip) {   /\*E31_FRAME\*/#if (!s || s == a->done_seq) {#'      # bind takes the newest claim, ignoring the flip record
neg keep      's#if (dst_ea != a->copy_dst_ea \&\& a->idx0_ea \&\& a->copy_dst_ea == a->idx0_ea) { a->kept++; return 0; } /\*E31_KEEP\*/##'   # a second copy elsewhere replaces idx0's snapshot
neg chain     's#    if (a->out_valid \&\& a->out_dst_ea == out\[RSX_E31_W_DST_EA\]) return RSX_E31_T_CHAIN;   /\*E31_CHAIN\*/##'   # no-copy claim after a GPU over runs on stale guest idx0
neg fresh     's#    if (dst_ea == a->out_dst_ea) a->out_valid = 0; /\* guest idx0 rewritten whole: current again \*/ /\*E31_FRESH\*/##'   # a copy to idx0 does not end HOLD
neg view      's#if (v->remap\[i\] == remap) { \*build = 0; return i; }   /\*E31_VIEW\*/#if (v->remap[i] == remap || 1) { *build = 0; return i; }#'   # one view for every remap
neg missed    's#    if (a->done_seq \&\& s > a->done_seq + 1u) a->missed += s - a->done_seq - 1u;   /\*E31_MISSED\*/##'   # never-taken claims not counted
neg noedge    's#return v < 0 ? 0u : ((uint32_t)v >= n ? n - 1u : (uint32_t)v);#return (uint32_t)v < n ? (uint32_t)v : 0u;#'   # image edge wraps to 0 instead of replicating
# the sources must call the new functions where the design puts them
F="$V/rsx_live_draw.c"
if [[ -f "$F" ]]; then
  srcchk() { local n; n=$(grep -cF -- "$2" "$1" || true); [[ "$n" -ge "$3" ]] || { echo "[test_gpost_e31] FAIL: $(basename "$1") lacks '$2' (found $n, need $3)"; return 1; }; }
  srcchk "$F" 'if (r0 <= s0 && r1 >= s1) { ld_host_aa(i); ld_e31_copy(i); }' 1
  srcchk "$F" '{ const u32 e31 = ld_e31_bind(t); if (e31) return e31; }' 2
  srcchk "$F" 'static const char source[] = RSX_E31_HLSL;' 1
  srcchk "$F" 'if (!rsx_e31_note_copy(&g_e31_as, g_ld_frames, dst_ea)) return;' 1
  srcchk "$F" 'ld_e31_flip();  /* patch 2237 */' 2
  srcchk "$F" 'rsx_e31_note_out(&g_e31_as, g_e31_claim[RSX_E31_W_DST_EA]);' 1
  srcchk "$F" 'if (handled) return g_e31_kind == 1 ? ld_e31_view(t) : 0;' 1
  srcchk "$F" 'const UINT k[6] = { W, H, SW, SH, c[RSX_E31_W_TH], chain ? 1u : 0u };' 1
  srcchk "$F" 'const int k = rsx_e31_take(&g_e31_as, &g_e31_ring, g_ld_frames, c);' 1
  srcchk "$F" 'rsx_e31_apply_cpu(d, dstp, W, H, up, upp, SW, SH, g_e31_claim[RSX_E31_W_TH]);' 1
  srcchk "$F" '#define SRV_CPU_HEAP_SLOTS (SRV_E31_OUT + 16)' 1
  srcchk "$V/cellGcmSys.c" 'rsx_live_draw_gpost_e31_copy_dst(dl ? 0u : (u32)lo_out);' 1
  srcchk "$ROOT/port/spu/kz3_ppu_overrides.cpp" 'kz3_e31_before_runner(&m, build, item, renderer, s_e31, &e31_held)' 1
  srcchk "$ROOT/port/spu/kz3_ppu_overrides.cpp" 'kz3_e31_after_runner(&m, renderer, &e31_held);' 2
  grep -vF '{ const u32 e31 = ld_e31_bind(t); if (e31) return e31; }' "$F" > "$O/mut/rsx_live_draw.c"
  if srcchk "$O/mut/rsx_live_draw.c" '{ const u32 e31 = ld_e31_bind(t); if (e31) return e31; }' 2 >/dev/null 2>&1; then
    echo "[test_gpost_e31] FAIL: source-check control not detected"; exit 1; fi
  echo "[test_gpost_e31] source check + negative control: PASS"
fi
echo "[test_gpost_e31] PASS"
