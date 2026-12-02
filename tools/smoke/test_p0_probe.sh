#!/usr/bin/env bash
# Host test for KZ3 patch 2241 (KZ3_P0_PROBE): rsx_p0_probe.h (parser, class rule, counters, line formatters, the order-free digest)
# in tools/smoke/test_p0_probe.c; a source check that every hook in rsx_live_draw.c / cellGcmSys.c is behind the switch and that the
# switch off prints nothing; negative controls (mutations of the header or the source) that must FAIL. rsx_live_draw.c and
# cellGcmSys.c are Windows-only and are NOT compiled here. No game data, no GPU; SKIP without patch 2241.
#   nix develop .#re --command tools/sandbox.sh -- tools/smoke/test_p0_probe.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
V="${KZ3_VTX_DIR:-$PT/libs/video}"
if [[ ! -f "$V/rsx_p0_probe.h" ]]; then echo "[test_p0_probe] SKIP: toolkit without patch 2241 ($V; run tools/ps3recomp-patched.sh)"; exit 0; fi
O="$ROOT/build/smoke-host/p0_probe"; mkdir -p "$O/mut"
CCW="${CC:-cc} -std=gnu11 -Wall -Wextra -Werror -Wno-unused-function -O2"
$CCW -I"$V" "$ROOT/tools/smoke/test_p0_probe.c" -o "$O/t"
"$O/t"

neg() {   # name, sed expression on the header: the test must FAIL
  local name="$1" how="$2"
  mkdir -p "$O/mut/$name"
  sed "$how" "$V/rsx_p0_probe.h" > "$O/mut/$name/rsx_p0_probe.h"
  if cmp -s "$V/rsx_p0_probe.h" "$O/mut/$name/rsx_p0_probe.h"; then echo "[test_p0_probe] FAIL: mutation '$name' did not change the header"; exit 1; fi
  ${CCW/-Werror/-Wno-error} -I"$O/mut/$name" "$ROOT/tools/smoke/test_p0_probe.c" -o "$O/t_$name"
  if "$O/t_$name" > "$O/t_$name.out" 2>&1; then echo "[test_p0_probe] FAIL: negative control '$name' not detected"; exit 1; fi
  echo "[test_p0_probe] negative control '$name': detected (PASS) - $(grep -m1 '^\[FAIL\]' "$O/t_$name.out" | cut -c1-110 || true)"
}
neg mix_ignores_offset 's#uint64_t x = ((uint64_t)off << 32) | v;#uint64_t x = (uint64_t)v + 0u * off;#'
neg digest_sum_only 's#const uint64_t m = rsx_p0_mix(off, v); p->d_val_set += m; p->c_val_set += m;#(void)off; p->d_val_set += v; p->c_val_set += v;#'
neg shadow_class_lost 's#return depth_fmt == 1u ? RSX_P0_G_SHADOW : RSX_P0_G_ZONLY;#return RSX_P0_G_ZONLY;#'
neg held_not_summed 's#p->oq_ref_held\[s\] += held;#p->oq_ref_held[s] += 0;#'
neg hist_bucket 's#held == 0 ? 0 : held < 16 ? 1#held == 0 ? 1 : held < 16 ? 1#'
neg fence_ticks_dropped 's#p->w_fence\[reason\] += (uint64_t)ticks;#p->w_fence[reason] += 0;#'
neg parse_all_always 's#if (!e || !e\[0\] || !strcmp(e, "0")) return 0;#if (!e) return 0;#'
neg vcb_frame_not_reset 's#p->vcb_frame = 0;#p->vcb_frame += 0;#'
neg dig_every_flip 's#(frames \& 255u) != 0#(frames \& 0u) != 0#'
neg dig_repeats_same_flip 's#|| frames == p->dig_last) return 0;#) return 0;#'
neg first_tick_flush_only 's#static inline void rsx_p0_first_tick(rsx_p0\* p) { rsx_p0_clear_oq(p); rsx_p0_clear_grp(p); rsx_p0_clear_flush(p); rsx_p0_clear_wbd(p); rsx_p0_clear_dig(p); }#static inline void rsx_p0_first_tick(rsx_p0* p) { rsx_p0_clear_flush(p); }#'

# Source check: the switch off counts nothing, prints nothing. Every rsx_p0_ hook call in rsx_live_draw.c is either on a line with P0_ON, or one of the
# listed forms guarded by an enclosing test; ld_p0_tick returns before any print when the mask is 0; cellGcmSys.c's wrapper returns the body at once.
src_check() {   # dir with rsx_live_draw.c and cellGcmSys.c; prints problems
  local d="$1" bad=0 f
  f="$d/rsx_live_draw.c"
  local un
  un="$(grep -nE 'rsx_p0_(oq|grp|flush|vcb|wrap|wbd_[a-z]+|dig_[a-z]+)\(' "$f" | grep -v 'P0_ON' | grep -vE 'if \(p0_t\)|rsx_p0_grp\(&g_p0, c,|rsx_p0_flush\(&g_p0, \(int\)reason|rsx_p0_vcb\(&g_p0\);$' || true)"
  if [[ -n "$un" ]]; then echo "unguarded hook: $un" | head -3; bad=1; fi
  grep -q 'if (!g_p0.mask) return;' "$f" || { echo "ld_p0_tick/ld_p0_init lack the mask-0 return"; bad=1; }
  awk '/^static void ld_p0_tick/,/^}/' "$f" | awk '/if \(!g_p0.mask\) return;/{g=1} /fputs|fprintf/{ if(!g) {print "print before the mask check"; exit 1} }' || bad=1
  grep -q 'if (__builtin_expect(!P0_ON(RSX_P0_FLUSH), 1)) { ld_flush_w0_body' "$f" || { echo "ld_flush_w0 lacks its off path"; bad=1; }
  grep -q 'if (__builtin_expect(!s_p0_park_on, 1)) return gcm_park_wake_wait_body' "$d/cellGcmSys.c" || { echo "park wrapper lacks its off path"; bad=1; }
  grep -q 'rsx_p0_first_tick(&g_p0)' "$f" || { echo "ld_p0_tick's first tick does not call rsx_p0_first_tick"; bad=1; }
  awk '/^static void ld_p0_tick/,/^}/' "$f" | awk '/rsx_p0_dig_due/{d=1} /win_ms < 1000.0/{ if(!d) {print "the dig line is behind the 1 s window"; exit 1} }' || bad=1
  grep -q 'g_p0_held != 0xFFFFFFFFu ? g_p0_held : g_ld_unsubmitted' "$f" || { echo "the oq hook does not use the held count captured before the forced 1"; bad=1; }
  [[ "$(grep -c 'g_p0_held = ' "$f")" -ge 8 ]] || { echo "a forced-1 submit site does not record the held count"; bad=1; }
  grep -q 'if (P0_ON(RSX_P0_WBD)) g_p0_wr = reason;' "$f" || { echo "ld_wbd_touch stores g_p0_wr unconditionally"; bad=1; }
  return $bad
}
if ! src_check "$V"; then echo "[test_p0_probe] FAIL: source check"; exit 1; fi
echo "[test_p0_probe] source check: every hook is behind KZ3_P0_PROBE, the tick prints nothing at mask 0: PASS"
srcneg() {   # name, sed expression on rsx_live_draw.c, must be detected
  local name="$1" how="$2"; mkdir -p "$O/mut/s_$name"
  sed "$how" "$V/rsx_live_draw.c" > "$O/mut/s_$name/rsx_live_draw.c"; cp "$V/cellGcmSys.c" "$O/mut/s_$name/"
  if cmp -s "$V/rsx_live_draw.c" "$O/mut/s_$name/rsx_live_draw.c"; then echo "[test_p0_probe] FAIL: source mutation '$name' did not change the file"; exit 1; fi
  if src_check "$O/mut/s_$name" > "$O/mut/s_$name.out" 2>&1; then echo "[test_p0_probe] FAIL: source negative control '$name' not detected"; exit 1; fi
  echo "[test_p0_probe] source negative control '$name': detected (PASS) - $(head -1 "$O/mut/s_$name.out" | cut -c1-110)"
}
srcneg oq_unguarded 's#if (P0_ON(RSX_P0_OQ) \&\& d != RSX_OQS_S_SUBMIT)#if (d != RSX_OQS_S_SUBMIT)#'
srcneg dig_unguarded 's#if (P0_ON(RSX_P0_DIG)) rsx_p0_dig_report#rsx_p0_dig_report#'
srcneg tick_prints_first 's#^    if (!g_p0_inited) ld_p0_init();#    fputs("x", stderr); if (!g_p0_inited) ld_p0_init();#'
srcneg oq_held_forced 's#g_p0_held != 0xFFFFFFFFu ? g_p0_held : g_ld_unsubmitted#g_ld_unsubmitted#'
srcneg wr_ungated 's#if (P0_ON(RSX_P0_WBD)) g_p0_wr = reason;#g_p0_wr = reason;#'
srcneg first_tick_flush 's#rsx_p0_first_tick(&g_p0)#rsx_p0_clear_flush(\&g_p0)#'
srcneg dig_in_window 's#rsx_p0_dig_due(&g_p0, g_ld_frames)#(g_ld_frames \&\& (g_p0.t_last + 1))#'
echo "[test_p0_probe] PASS"
