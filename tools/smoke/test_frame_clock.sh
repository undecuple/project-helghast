#!/usr/bin/env bash
# Host test for KZ3 patch 2234 (KZ3_FRAME_CLOCK): the vclock schedule (port/kz3/kz3_fclock.h: exact absolute deadlines,
# the backlog rules, kz3fc_round in real time with injected work: tick count and lateness) and the walker wake protocol
# (libs/video/rsx_walker_wake.h: missed-wake stress with no backstop, the forced first-arm race rescued by the vblank
# kick, the shipped ready / end-parked / put-once rules and the fenced-slot timed wake), with negative controls on
# mutated copies of the shipped headers (kz3fc_round sleeping one period after the work must run late, a truncated
# period must miss the exact deadlines, a ready() check before the waiter count must lose a wake, no vblank kick must
# lose the first-arm wake, each rule mutation must fail T2c; the callback without its fence is run and reported, not
# asserted), a source check that cellGcmSys.c and port/kz3/main.cpp call the new pieces in order (with controls), and a
# host syntax check of main.cpp's KZ3_FRAME_CLOCK block against the toolkit's win32 shim. No game data, no GPU; SKIP
# without patch 2234.
#   nix develop .#re --command tools/sandbox.sh -- tools/smoke/test_frame_clock.sh
# KZ3_FC_RT_SECS (default 10) and KZ3_FC_HANDOFFS (default 300000 / 20000 first-arm) shorten or lengthen the runs.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
V="$PT/libs/video"
if [[ ! -f "$V/rsx_walker_wake.h" ]]; then echo "[test_frame_clock] SKIP: toolkit without patch 2234 ($V; run tools/ps3recomp-patched.sh)"; exit 0; fi
O="$ROOT/build/smoke-host/frame_clock"; mkdir -p "$O/mut"
CC="${CC:-cc}"
W=(-std=gnu11 -Wall -Wextra -Werror -Wno-unused-function -O2 -g -pthread)
K="$ROOT/port/kz3"
$CC "${W[@]}" -I"$V" -I"$K" "$ROOT/tools/smoke/test_frame_clock.c" -o "$O/t"
"$O/t" sched
"$O/t" realtime     # alone, not beside the wake stress, so the scheduler is the only noise
"$O/t" wake
"$O/t" firstarm
"$O/t" rules

# negative controls
neg_build() {   # name, header dir, extra flags...
  local n="$1" d="$2"; shift 2
  $CC "${W[@]}" -I"$d" -I"$K" "$@" "$ROOT/tools/smoke/test_frame_clock.c" -o "$O/t_$n"
}
# 1. kz3fc_round returning "now + one period" after the work (the old frame_clock pattern): the catch-up keeps the
#    count, the ticks run late
mkdir -p "$O/mut/relative"
sed 's#return kz3fc_next(s);   /\*SLEEP_UNTIL\*/#return now(now_arg) + s->qpf / (2 * s->limit);#' "$K/kz3_fclock.h" > "$O/mut/relative/kz3_fclock.h"
cmp -s "$K/kz3_fclock.h" "$O/mut/relative/kz3_fclock.h" && { echo "[test_frame_clock] FAIL: mutation 'relative' did not change kz3_fclock.h"; exit 1; }
$CC "${W[@]}" -I"$V" -I"$O/mut/relative" "$ROOT/tools/smoke/test_frame_clock.c" -o "$O/t_relative"
if KZ3_FC_RT_SECS="${KZ3_FC_RT_SECS:-10}" "$O/t_relative" realtime > "$O/relative.out" 2>&1; then
  cat "$O/relative.out"; echo "[test_frame_clock] FAIL: negative control 'relative sleep' not detected"; exit 1; fi
grep -E 'T1b' "$O/relative.out" | sed 's/^/  (control) /' || true
echo "[test_frame_clock] negative control 'kz3fc_round sleeps one period after the work': detected (PASS)"
# 2. a truncated whole-tick period (t0 + k * (qpf / hz)) must miss the exact deadlines
mkdir -p "$O/mut/trunc"
sed 's#return s->t0 + (int64_t)((k \* (uint64_t)s->qpf) / (2u \* (uint64_t)s->limit));   /\*ABSOLUTE\*/#return s->t0 + (int64_t)(k * ((uint64_t)s->qpf / (2u * (uint64_t)s->limit)));#' "$K/kz3_fclock.h" > "$O/mut/trunc/kz3_fclock.h"
cmp -s "$K/kz3_fclock.h" "$O/mut/trunc/kz3_fclock.h" && { echo "[test_frame_clock] FAIL: mutation 'trunc' did not change kz3_fclock.h"; exit 1; }
$CC "${W[@]}" -I"$V" -I"$O/mut/trunc" "$ROOT/tools/smoke/test_frame_clock.c" -o "$O/t_trunc"
if "$O/t_trunc" sched > "$O/trunc.out" 2>&1; then cat "$O/trunc.out"; echo "[test_frame_clock] FAIL: negative control 'truncated period' not detected"; exit 1; fi
echo "[test_frame_clock] negative control 'truncated period': detected (PASS)"
# 3. ready() checked before the waiter count (prepare), with a yield in the window: a wake is lost, the watchdog fires
mkdir -p "$O/mut/early"
sed -e '/\/\*PREPARE\*\//d' \
    -e 's#^\(    \)if (ready(arg)) { rsx_ww_ev_cancel(&w->ev); \(.*\) return 0; }   /\*CHECK\*/#\1if (ready(arg)) { \2 return 0; } rsx_ww_yield(); uint64_t seen = rsx_ww_ev_prepare(\&w->ev);#' \
    "$V/rsx_walker_wake.h" > "$O/mut/early/rsx_walker_wake.h"
grep -q 'rsx_ww_yield(); uint64_t seen' "$O/mut/early/rsx_walker_wake.h" || { echo "[test_frame_clock] FAIL: mutation 'early' did not apply"; exit 1; }
neg_build early "$O/mut/early"
if KZ3_FC_HANDOFFS="${KZ3_FC_NEG_HANDOFFS:-300000}" timeout 120 "$O/t_early" wake > "$O/early.out" 2>&1; then
  cat "$O/early.out"; echo "[test_frame_clock] FAIL: negative control 'check before prepare' not detected"; exit 1; fi
grep -m1 -E 'missed wake|no hand-off' "$O/early.out" | sed 's/^/  (control) /' || true
echo "[test_frame_clock] negative control 'ready() before prepare': detected (PASS)"
# 3b. the first-arm race with no vblank kick: the lost wake must not be rescued (the backstop is what T2b passes on)
if KZ3_FC_NO_VBLANK=1 timeout 60 "$O/t" firstarm > "$O/novb.out" 2>&1; then
  cat "$O/novb.out"; echo "[test_frame_clock] FAIL: negative control 'no vblank kick' not detected"; exit 1; fi
grep -m1 -E 'missed wake|no hand-off' "$O/novb.out" | sed 's/^/  (control) /' || true
echo "[test_frame_clock] negative control 'first-arm race without the vblank kick': detected (PASS)"
# 3c. rule mutations: each must fail T2c (ref slot ignored, end-parked ignoring a moved get, no deadline, a kick per write)
rule_mut() {   # name, sed expression
  mkdir -p "$O/mut/$1"
  sed -e "$2" "$V/rsx_walker_wake.h" > "$O/mut/$1/rsx_walker_wake.h"
  cmp -s "$V/rsx_walker_wake.h" "$O/mut/$1/rsx_walker_wake.h" && { echo "[test_frame_clock] FAIL: mutation '$1' did not apply"; exit 1; }
  neg_build "$1" "$O/mut/$1" -Wno-unused-parameter   # a mutation may leave a parameter unused
  if timeout 30 "$O/t_$1" rules > "$O/$1.out" 2>&1; then
    cat "$O/$1.out"; echo "[test_frame_clock] FAIL: negative control '$1' not detected"; exit 1; fi
  echo "[test_frame_clock] negative control '$1': detected (PASS)"
}
rule_mut noref   '/\/\*R_REF\*\//d'
rule_mut endpark 's#armed_io != RSX_WW_NONE \&\& armed_io == getoff;   /\*R_ENDPARK\*/#armed_io != RSX_WW_NONE;#'
rule_mut nodue   's#due_ns(arg) : 0;   /\*DUE\*/#0 : 0;#'
rule_mut putmany '/\/\*PUT_ONCE\*\//d'
# 4. the watch callbacks without their seq_cst fence: run and reported only (x86 rarely shows the store-load reorder)
mkdir -p "$O/mut/nofence"
sed -e 's#__atomic_thread_fence(__ATOMIC_SEQ_CST);   /\*FENCE_PARK\*/##' -e 's#__atomic_thread_fence(__ATOMIC_SEQ_CST);   /\*FENCE_PUT\*/##' \
    "$V/rsx_walker_wake.h" > "$O/mut/nofence/rsx_walker_wake.h"
[[ "$(grep -c '__atomic_thread_fence(__ATOMIC_SEQ_CST)' "$O/mut/nofence/rsx_walker_wake.h")" == 0 ]] || { echo "[test_frame_clock] FAIL: mutation 'nofence' did not apply"; exit 1; }
neg_build nofence "$O/mut/nofence"
if KZ3_FC_HANDOFFS=100000 timeout 120 "$O/t_nofence" wake > "$O/nofence.out" 2>&1; then
  echo "[test_frame_clock] control 'callback without fence': not reproduced on this host (reported, not asserted)"
else echo "[test_frame_clock] control 'callback without fence': lost a wake on this host (reported, not asserted)"; fi

# source check: the runtime and main.cpp call the new pieces
srcchk() { local n; n=$(grep -cF -- "$2" "$1" || true); [[ "$n" -ge "$3" ]] || { echo "[test_frame_clock] FAIL: $1 lacks '$2' (found $n, need $3)"; return 1; }; }
G="$V/cellGcmSys.c"; M="$K/main.cpp"
srcchk "$G" 'if (pea && park_io != s_ww_armed_io) gcm_walker_arm_park(park_io, pea, park_word);' 1
srcchk "$G" 'spu_coh_watch_add(&s_ww_watch[s_ww_nlines], ea, gcm_park_watch_wake, NULL);' 1
srcchk "$G" 'spu_coh_watch_add(&s_ww_put_watch, GCM_CONTROL_GUEST_ADDR + 0, gcm_put_watch_wake, NULL);' 1
srcchk "$G" 'gcm_ww_control_watch_init_ext(); }   /* patch 2234' 1
srcchk "$G" 'if (s_fclk_mode == 1) { if (!rsx_ww_on_park_write(&s_ww, gcm_ww_rd32)) return; }' 1
srcchk "$G" 'rsx_ww_on_put_write(&s_ww, GCM_CONTROL_GUEST_ADDR + 0, gcm_ww_rd32);' 1
srcchk "$G" 'if (pw != 0xFFFFFFFFu && pw - io < size) rsx_ww_kick(&s_ww, RSX_WW_SPU_PUT); }' 1
srcchk "$G" 'gcm_ww_kick(RSX_WW_KICK);' 3
srcchk "$G" 'const int o_pk = gcm_park_wake_wait(s_fifo_getoff, w_raw);' 1
srcchk "$G" 'gcm_ww_pass_begin();   /* patch 2234' 1
srcchk "$G" 'gcm_ww_pass_end(why, s_sema_blocked_pass || s_report_hold_pass);' 1
srcchk "$G" 'gcm_ww_pass_publish(put);   /* patch 2234' 1
srcchk "$G" 's_ww_end_parked = rsx_ww_end_parked_rule(s_ww_end_park_wait, s_ww_armed_io, s_fifo_getoff);' 1
srcchk "$G" 'return rsx_ww_ready_rule(&s_ww, &v, gcm_ww_rd32);' 1
srcchk "$G" 'v.ref_queued = s_ref_qhead != s_ref_qtail;' 1
srcchk "$G" 'return rsx_ww_wait(&s_ww, gcm_ww_ready, gcm_ww_due, NULL, gcm_ww_now_ns);' 1
srcchk "$G" 'if (s_fclk_mode > 0) rsx_ww_publish_put(&s_ww, io_begin);' 1
srcchk "$V/rsx_walker_wake.h" '__atomic_thread_fence(__ATOMIC_SEQ_CST);   /*FENCE_PARK*/' 1
srcchk "$V/rsx_walker_wake.h" '__atomic_thread_fence(__ATOMIC_SEQ_CST);   /*FENCE_PUT*/' 1
srcchk "$M" 'cellGcm_walker_kick(KZ3_WW_VBLANK);' 1
srcchk "$M" 'enum { KZ3_WW_VBLANK = 4 };' 1
srcchk "$M" 'const int64_t until = kz3fc_round(&fc, (int)s_fps_eff, kz3_vclock_now, NULL, kz3_vclock_tick, NULL, &fired);' 1
srcchk "$M" 'if (InterlockedExchange(&s_fc_flip_beats, 0)) cellGcmTickFlip();' 1
srcchk "$M" 'cellGcm_walker_wait(kz3_vblank_tick_ms() < 16 ? 1u : 4u);' 1
srcchk "$M" 'if (fclock == 1 && rsx_ok) return frame_clock_evented();' 1
# order: the walker publishes put / parked after the recycle and the stuck-get rule, before its own get write; the
# recycle publishes before its put write; the vclock tick does not complete flips (the frame thread does, before it presents)
line_of() { grep -nF -- "$2" "$1" | head -1 | cut -d: -f1; }
before() { local a b; a=$(line_of "$1" "$2"); b=$(line_of "$1" "$3"); [[ -n "$a" && -n "$b" && "$a" -lt "$b" ]] || { echo "[test_frame_clock] FAIL: $1: '$2' (line $a) not before '$3' (line $b)"; return 1; }; }
before "$G" 'gcm_fifo_resync_why("stuck-get", &s_fifo_getoff, put);' 'gcm_ww_pass_publish(put);   /* patch 2234'
before "$G" 's_fifo_back_jumps++;' 'gcm_ww_pass_publish(put);   /* patch 2234'
before "$G" 'gcm_ww_pass_publish(put);   /* patch 2234' 'gcm_guest_signal(RSX_GS_GET_END, GCM_CONTROL_GUEST_ADDR + 4'
before "$G" 'if (s_fclk_mode > 0) rsx_ww_publish_put(&s_ww, io_begin);' 'gcm_guest_signal(RSX_GS_PUT_RECYCLE, GCM_CONTROL_GUEST_ADDR + 0, io_begin);'
sed -n '/^static DWORD frame_clock_evented(void)/,/^}/p' "$M" > "$O/evented.cpp"
before "$O/evented.cpp" 'if (InterlockedExchange(&s_fc_flip_beats, 0)) cellGcmTickFlip();' 'if (cellGcm_take_flip_pending()) {'
before "$O/evented.cpp" 'if (cellGcm_take_flip_pending()) {' 'kz3_rsx_drain_timed();'
vtick="$(sed -n '/^static void kz3_vclock_tick(/,/^}/p' "$M")"
[[ -n "$vtick" ]] || { echo "[test_frame_clock] FAIL: kz3_vclock_tick not found"; exit 1; }
grep -qF 'cellGcm_walker_kick(KZ3_WW_VBLANK);' <<<"$vtick" || { echo "[test_frame_clock] FAIL: kz3_vclock_tick does not kick the walker"; exit 1; }
if grep -qF 'cellGcmTickFlip();' <<<"$vtick"; then echo "[test_frame_clock] FAIL: kz3_vclock_tick completes flips off the frame thread"; exit 1; fi
grep -vF 'gcm_walker_arm_park(park_io, pea, park_word);' "$G" > "$O/mut/cellGcmSys.c"
if srcchk "$O/mut/cellGcmSys.c" 'if (pea && park_io != s_ww_armed_io) gcm_walker_arm_park(park_io, pea, park_word);' 1 >/dev/null 2>&1; then
  echo "[test_frame_clock] FAIL: source-check control not detected"; exit 1; fi
echo "[test_frame_clock] source check + negative control: PASS"

# host syntax check of main.cpp's KZ3_FRAME_CLOCK block (main.cpp itself only builds for Windows): the block between its
# two markers, compiled against the toolkit's win32 shim with the frame thread's helpers declared
CXX="${CXX:-c++}"
if command -v "$CXX" >/dev/null 2>&1 && [[ -f "$PT/runtime/platform/win32_compat.h" ]]; then
  B="$O/main_block.cpp"
  {
    echo '#include "win32_compat.h"'
    echo '#include <stdint.h>'; echo '#include <stdio.h>'; echo '#include <stdlib.h>'; echo '#include <string.h>'
    echo 'static volatile LONG s_fps_eff = 30;'
    echo 'enum { KZ3_SEC_DRAIN, KZ3_SEC_PRESENT, KZ3_SEC_PUMP, KZ3_SEC_IDLE, KZ3_SEC_N };'
    echo 'static void kz3_log_set_thread_label(const char*) {} static int kz3_attrib_on(void) { return 0; }'
    echo 'extern "C" void kz3_vbd_late(long long, long long); extern "C" void kz3_vbd_pass(int);'
    echo 'extern "C" void cellGcmTickVBlank(void); extern "C" void cellGcmTickFlip(void);'
    echo 'extern "C" int cellGcm_take_flip_pending(void); extern "C" unsigned cellGcm_flip_request_count(void);'
    echo 'static void present_guest_frame(void) {} static void kz3_rsx_drain_timed(void) {} static int kz3_rsx_pump_timed(void) { return 0; }'
    echo 'static void kz3_exit_on_window_close(void) {} static void kz3_pump_note(int) {} static void kz3_close_ask_poll(void) {}'
    echo 'static void kz3_rsx_present(void) {} static LONGLONG kz3_sec_begin(void) { return 0; } static void kz3_sec_end(int, LONGLONG) {}'
    echo 'static unsigned kz3_vblank_tick_ms(void) { return 16; }'
    sed -n '/^\/\* Patch 2234: KZ3_FRAME_CLOCK (read once in cellGcmSys.c/,/^static DWORD WINAPI frame_clock(LPVOID)$/p' "$M" | sed '$d'
    echo 'int main(void) { (void)frame_clock_evented; (void)kz3_fclock_probe_report; return 0; }'
  } > "$B"
  [[ "$(wc -l < "$B")" -gt 60 ]] || { echo "[test_frame_clock] FAIL: main.cpp KZ3_FRAME_CLOCK block not found"; exit 1; }
  "$CXX" -std=gnu++17 -fsyntax-only -Wall -Wextra -Werror -Wno-unused-function -I"$PT/runtime/platform" -I"$K" "$B"
  echo "[test_frame_clock] main.cpp KZ3_FRAME_CLOCK block compiles on the host (win32 shim; the Windows build is the maintainer's): PASS"
else
  echo "[test_frame_clock] main.cpp block syntax check: SKIP (no $CXX or no win32 shim)"
fi
echo "[test_frame_clock] PASS"
