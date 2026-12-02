#!/usr/bin/env bash
# Host test for KZ3 patch 2217 (code motion in the live-draw walker): the ring-reset masks (rsx_ring_reset.h) against
# a golden table of the eight reset sites in the 2213 source, the decode mip-level arena (rsx_tex_arena.h, also built with
# -DLD_SCR_POISON), and source checks on rsx_live_draw.c: no raw ring-cursor reset left, one submit core called twice with the D3D12
# call order of the old copies, one fence wait, every walker switch read once in ld_cfg_init. Negative controls: mutated headers and
# mutated copies of rsx_live_draw.c must FAIL. The flush keeps its non-strict wait (sites 6/7); ld_cfg_init is extracted and run
# against the pre-2217 parse of every switch (test_o5_motion_cfg.c). No game data, no GPU; SKIP without patch 2217.
#   nix develop .#re --command tools/sandbox.sh -- tools/smoke/test_o5_motion.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
V="${KZ3_VTX_DIR:-$PT/libs/video}"
if [[ ! -f "$V/rsx_ring_reset.h" ]]; then echo "[test_o5_motion] SKIP: toolkit without patch 2217 ($V; run tools/ps3recomp-patched.sh)"; exit 0; fi
O="$ROOT/build/smoke-host/o5_motion"; mkdir -p "$O/mut"
CC="${CC:-cc}"
W="-std=gnu11 -Wall -Wextra -Werror -Wno-unused-function -O1 -g"
$CC $W -I"$V" "$ROOT/tools/smoke/test_o5_motion.c" -o "$O/t"
"$O/t"
$CC $W -DLD_SCR_POISON -I"$V" "$ROOT/tools/smoke/test_o5_motion.c" -o "$O/t_poison"
"$O/t_poison" >/dev/null || { echo "[test_o5_motion] FAIL: poison build"; "$O/t_poison"; exit 1; }
echo "[test_o5_motion] poison build (LD_SCR_POISON): PASS"

neg() {   # name, header, sed expression: the mutated header must FAIL the C test
  local h="$2"
  cp "$V/rsx_ring_reset.h" "$V/rsx_tex_arena.h" "$V/rsx_cb_reuse.h" "$V/rsx_const_delta.h" "$O/mut/"
  sed "$3" "$V/$h" > "$O/mut/$h"
  if cmp -s "$V/$h" "$O/mut/$h"; then echo "[test_o5_motion] FAIL: mutation '$1' did not change $h"; exit 1; fi
  $CC $W -I"$O/mut" "$ROOT/tools/smoke/test_o5_motion.c" -o "$O/t_$1"
  if "$O/t_$1" >/dev/null 2>&1; then echo "[test_o5_motion] FAIL: negative control '$1' not detected"; exit 1; fi
  echo "[test_o5_motion] negative control '$1': detected (PASS)"
}
neg dropsmp rsx_ring_reset.h 's#case RR_SITE_VTX:     return RR_TRANSIENT;#case RR_SITE_VTX:     return RR_TRANSIENT \& ~RR_SMP;#'   # vertex overflow forgets the sampler ring
neg nocbr rsx_ring_reset.h 's#{ \*c->cb = 0; ld_cbr_invalidate(c->cbr); ld_cd_invalidate(c->cd); }#{ *c->cb = 0; ld_cd_invalidate(c->cd); }#'                                       # RR_CB no longer drops the 2148 memo
neg nocd rsx_ring_reset.h 's#ld_cbr_invalidate(c->cbr); ld_cd_invalidate(c->cd); }#ld_cbr_invalidate(c->cbr); }#'                    # RR_CB no longer drops the 2216 const-delta record
neg nopcbgen rsx_ring_reset.h 's#{ \*c->pscb = 0; (\*c->pcb_gen)++; }#{ *c->pscb = 0; }#'                                        # RR_PSCB no longer bumps the 2216 pixel ring generation
neg smponly rsx_ring_reset.h 's#return smp_only ? RR_SMP : (RR_SRV | RR_SMP);#return (void)smp_only, (RR_SRV | RR_SMP);#'          # descriptor site ignores 2213 smp_only
neg s7plast rsx_ring_reset.h '/if ((mask \& RR_S7P) \&\& c->s7p_reset) c->s7p_reset(c->s7p_ctx);/d; s#if (mask \& RR_SMP) \*c->smp = 0;#if (mask \& RR_SMP) *c->smp = 0;\n    if ((mask \& RR_S7P) \&\& c->s7p_reset) c->s7p_reset(c->s7p_ctx);#'   # s7p after the stores
neg overlap rsx_tex_arena.h 's#    c->used += n16;#    c->used += 0;#'                                                                   # arena hands out the same block twice

# ---- source checks on rsx_live_draw.c ----
F="$V/rsx_live_draw.c"
if [[ ! -f "$F" ]]; then echo "[test_o5_motion] PASS (no rsx_live_draw.c: source checks skipped)"; exit 0; fi
srcchk() {   # file; prints the first failure, returns 1
  local f="$1" n seq want
  # C: no raw ring-cursor reset outside rsx_ring_reset.h
  n=$(grep -cE 'g\.(upload|vb|ib|cb|ps_cb|srv_ring|smp_ring)_used *= *0 *;' "$f" || true)
  [[ "$n" == 0 ]] || { echo "raw ring-cursor reset(s) left: $n"; return 1; }
  n=$(grep -cE 'ld_ring_reset\(RR_SITE_[A-Z]+, ' "$f" || true)
  [[ "$n" == 8 ]] || { echo "ld_ring_reset sites: $n (want 8)"; return 1; }
  grep -qF 'ld_ring_reset(RR_SITE_DESC, rsx_rr_desc_mask(smp_only));' "$f" || { echo "descriptor site lost smp_only"; return 1; }
  # A: one submit core, called twice, with the old D3D12 call order
  n=$(grep -cF 'ld_submit_core("' "$f" || true)
  [[ "$n" == 2 ]] || { echo "ld_submit_core calls: $n (want 2)"; return 1; }
  seq=$(awk '/^static int ld_submit_core\(/{f=1} f&&/^}/{exit} f' "$f" |
        grep -oE 'ld_gt_close\(|lpVtbl->Close\(|ld_vbd_submit\(|ExecuteCommandLists\(|\+\+g\.fence_value|ld_gm_note\(|ld_rm_note_submit\(|ld_smp_note_submit\(|lpVtbl->Signal\(|ld_rb_stamp\(' | tr '\n' ' ')
  want='ld_gt_close( lpVtbl->Close( ld_vbd_submit( ExecuteCommandLists( ++g.fence_value ld_gm_note( ld_rm_note_submit( ld_smp_note_submit( lpVtbl->Signal( ld_rb_stamp( '
  [[ "$seq" == "$want" ]] || { echo "submit core call order: '$seq'"; return 1; }
  for c in 'ld_rm_note_submit(v);' 'ld_smp_note_submit(v);' 'ExecuteCommandLists(g.queue, 1, lists);'; do
    n=$(grep -cF "$c" "$f" || true); [[ "$n" == 1 ]] || { echo "'$c' appears $n times (want 1: only in the core)"; return 1; }
  done
  # B: one fence wait (strict wrapper + the flush's non-strict call)
  n=$(grep -cF 'WaitForSingleObject(g.fence_event, INFINITE)' "$f" || true)
  [[ "$n" == 1 ]] || { echo "fence-event waits: $n (want 1, in ld_wait_fence_ex)"; return 1; }
  grep -qF 'static int ld_wait_fence(u64 v) { return ld_wait_fence_ex(v, RSX_SB_X_WAITO, 0, 1, 0); }' "$f" || { echo "ld_wait_fence is not the strict wrapper"; return 1; }
  # B: the flush keeps its own policy: non-strict (no 2157 fail-closed), readback -> RBWAIT tag + wait site 6, else X_WAITO + 7
  n=$(grep -cE 'ld_wait_fence_ex\(' "$f" || true)
  [[ "$n" == 3 ]] || { echo "ld_wait_fence_ex mentions: $n (want 3: definition, strict wrapper, flush)"; return 1; }
  tr -s ' \n' ' ' < "$f" | grep -qF 'ld_wait_fence_ex(v, reason == LD_FLUSH_READBACK ? RSX_SB_RBWAIT : RSX_SB_X_WAITO, reason == LD_FLUSH_READBACK ? 6 : 7, 0, (int)reason)' ||
    { echo "flush wait is not the non-strict call with the readback/other tags and sites 6/7"; return 1; }
  body=$(awk '/^static int ld_wait_fence_ex\(/{f=1} f&&/^}/{exit} f' "$f")
  grep -qF 'if (strict && done0 == ~(u64)0) {' <<<"$body" || { echo "all-ones fail-closed check is not strict-only"; return 1; }
  grep -qF 'if (strict && !v) return 1;' <<<"$body" || { echo "v==0 early return is not strict-only"; return 1; }
  [[ $(grep -cF 'g.ready = 0;' <<<"$body") == 3 ]] || { echo "ld_wait_fence_ex: fail-closed sites changed"; return 1; }
  awk '/if \(!strict\) \{/{f=1} f&&/return 1;/{ok=1; exit} END{exit !ok}' <<<"$body" || { echo "non-strict path does not return before the 2157 checks"; return 1; }
  # D: every g_ld_cfg field assigned once, inside ld_cfg_init; its switches read nowhere else; called at the gate
  local body fields all
  body=$(awk '/^static void ld_cfg_init\(void\)/{f=1} f&&/^}/{exit} f' "$f")
  fields=$(grep -oE 'g_ld_cfg\.[a-z_0-9]+ =' <<<"$body" | sort)
  all=$(grep -oE 'g_ld_cfg\.[a-z_0-9]+ =' "$f" | sort)
  [[ "$fields" == "$all" ]] || { echo "g_ld_cfg assigned outside ld_cfg_init"; return 1; }
  [[ -z "$(uniq -d <<<"$fields")" ]] || { echo "g_ld_cfg field assigned twice: $(uniq -d <<<"$fields" | tr '\n' ' ')"; return 1; }
  for e in $(grep -oE 'getenv\("[A-Z0-9_]+"\)' <<<"$body" | sed -E 's/getenv\("(.*)"\)/\1/' | sort -u); do
    [[ "$e" == LD_ZPROBE ]] && continue   # ld_zprobe_on/ld_zp_note keep their own reads (not walker switches of this list)
    n=$(grep -cF "getenv(\"$e\")" "$f" || true); [[ "$n" == 1 ]] || { echo "switch $e read $n times (want 1, in ld_cfg_init)"; return 1; }
  done
  grep -qF 'if (e && e[0] != '"'"'0'"'"') ld_cfg_init();' "$f" || { echo "ld_cfg_init not called at the gate"; return 1; }
  # E: the decode levels come from the arena; no free of a level buffer left
  n=$(awk '/^static ID3D12Resource\* decode_guest_texture_3d\(/{f=1} /^static ID3D12Resource\* decode_guest_texture_profiled\(/{f=0} f' "$f" |
      grep -cE 'free\((rgba|buf|tmp)' || true)
  [[ "$n" == 0 ]] || { echo "decode level free(s) left: $n"; return 1; }
  n=$(grep -cF 'rsx_ta_alloc(&ld_scr()->tex_lv,' "$f" || true)
  [[ "$n" == 6 ]] || { echo "arena allocs: $n (want 6: 3d, float, b8, argb, cube, 2d)"; return 1; }
  n=$(grep -cF 'rsx_ta_reset(&ld_scr()->tex_lv);' "$f" || true)
  [[ "$n" == 1 ]] || { echo "arena resets: $n (want 1, at decode_guest_texture entry)"; return 1; }
  return 0
}
if ! r=$(srcchk "$F"); then echo "[test_o5_motion] FAIL: source check: $r"; exit 1; fi
echo "[test_o5_motion] source checks (ring sites, submit core order, one wait, flush wait policy, cfg at init, arena): PASS"

# ---- D: ld_cfg_init values against the pre-2217 parse of every switch (real function, extracted) ----
cfgchk() {   # file [quiet]; builds and runs the cfg harness on that source
  local f="$1" d
  d="$O/cfg_$(basename "$f" .c)"
  mkdir -p "$d"
  { awk '/^static struct ld_cfg \{/{f=1} f; f&&/^static volatile LONG g_ld_cfg_once;/{exit}' "$f"
    awk '/^static void ld_cfg_init\(void\)/{f=1} f; f&&/^}/{exit}' "$f"; } > "$d/o5_cfg_extract.h"
  $CC $W -I"$d" "$ROOT/tools/smoke/test_o5_motion_cfg.c" -o "$d/t" || return 1
  local want have
  want=$(grep -oE 'g_ld_cfg\.[a-z_0-9]+ =' "$d/o5_cfg_extract.h" | sed -E 's/g_ld_cfg\.([a-z_0-9]+) =/\1/' | grep -vx ready | sort -u)
  have=$("$d/t" --fields | sort -u)
  [[ "$want" == "$have" ]] || { echo "cfg table does not cover the assigned fields: $(comm -3 <(echo "$want") <(echo "$have") | tr -s '\n\t' ' ')"; return 1; }
  "$d/t" 2>/dev/null
}
if ! r=$(cfgchk "$F"); then echo "[test_o5_motion] FAIL: cfg check: $r"; exit 1; fi
echo "$r" | tail -1
negcfg() {   # name: the mutated copy in $O/mut/ld.c must fail the cfg check
  if cmp -s "$F" "$O/mut/ld.c"; then echo "[test_o5_motion] FAIL: cfg mutation '$1' did not change the file"; exit 1; fi
  if cfgchk "$O/mut/ld.c" >/dev/null 2>&1; then echo "[test_o5_motion] FAIL: cfg negative control '$1' not detected"; exit 1; fi
  echo "[test_o5_motion] cfg negative control '$1': detected (PASS)"
}
sed 's#e = getenv("LD_SRGB_OUT"); g_ld_cfg.srgb_out = (e \&\& e\[0\] == .0.) ? 0 : 1;#e = getenv("LD_SRGB_OUT"); g_ld_cfg.srgb_out = (e \&\& e[0] == '"'"'1'"'"') ? 1 : 0;#' "$F" > "$O/mut/ld.c"; negcfg srgbdefault
sed 's#g_ld_cfg.tex_refresh = getenv("RSX_NO_TEX_REFRESH") ? 0 : 1;#g_ld_cfg.tex_refresh = getenv("RSX_NO_TEX_REFRESH") ? 1 : 0;#' "$F" > "$O/mut/ld.c"; negcfg texrefresh
sed 's#(int64_t)strtoul(e, 0, 16) : -1;#(int64_t)strtoul(e, 0, 16) : 0;#' "$F" > "$O/mut/ld.c"; negcfg skipsentinel
sed 's#if (k == 1) k = 0; g_ld_cfg.force_col0_key = k;#g_ld_cfg.force_col0_key = k;#' "$F" > "$O/mut/ld.c"; negcfg col0key
sed '/g_ld_cfg.uvdbg = getenv("LD_UVDBG") ? 1 : 0;/d' "$F" > "$O/mut/ld.c"; negcfg dropfield
negsrc() {   # name, sed/awk-produced copy: the source check must FAIL on it
  if cmp -s "$F" "$O/mut/ld.c"; then echo "[test_o5_motion] FAIL: source mutation '$1' did not change the file"; exit 1; fi
  if srcchk "$O/mut/ld.c" >/dev/null; then echo "[test_o5_motion] FAIL: source negative control '$1' not detected"; exit 1; fi
  echo "[test_o5_motion] source negative control '$1': detected (PASS)"
}
sed 's#ld_ring_reset(RR_SITE_VCB, rsx_rr_site_mask(RR_SITE_VCB));#&\n        g.smp_ring_used = 0;#' "$F" > "$O/mut/ld.c"; negsrc rawreset
awk '/^static int ld_submit_core\(/{f=1} f&&/ld_rm_note_submit\(v\);/{held=$0; next} f&&/ld_smp_note_submit\(v\);/{print; print held; next} {print} f&&/^}/{f=0}' "$F" > "$O/mut/ld.c"; negsrc swapnote
sed 's#    if (g_ld_cfg.no_depth) rs->depth_test = 0;#    if (getenv("LD_NO_DEPTH")) rs->depth_test = 0;#' "$F" > "$O/mut/ld.c"; negsrc lazyenv
sed 's#ld_ring_reset(RR_SITE_DESC, rsx_rr_desc_mask(smp_only));#ld_ring_reset(RR_SITE_DESC, rsx_rr_desc_mask(0));#' "$F" > "$O/mut/ld.c"; negsrc descmask
sed 's#reason == LD_FLUSH_READBACK ? 6 : 7, 0, (int)reason))#reason == LD_FLUSH_READBACK ? 7 : 6, 1, (int)reason))#' "$F" > "$O/mut/ld.c"; negsrc flushstrict   # extra mutation
sed 's#reason == LD_FLUSH_READBACK ? 6 : 7, 0, (int)reason))#reason == LD_FLUSH_READBACK ? 6 : 7, 1, (int)reason))#' "$F" > "$O/mut/ld.c"; negsrc flushfailclosed
sed 's#    if (strict \&\& done0 == ~(u64)0) {#    if (done0 == ~(u64)0) {#' "$F" > "$O/mut/ld.c"; negsrc allonesboth
echo "[test_o5_motion] PASS"
