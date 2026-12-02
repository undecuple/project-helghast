#!/usr/bin/env bash
# Host tool and test for KZ3 patch 2225: the L2a matrix.
# One capture is replayed through the walker's real funnel (cellGcmSys.c / rsx_commands.c), P (rsx_pub.c over libs/kzr) and the harness
# (tools/smoke/test_log_replay.c), once on the direct path (RSX_PUB=0, the oracle) and then for every cell of
#   mode {1, verify} x lag {0, 7, 64} x jitter {off, seed1 .. seedN}
# and every cell must be IDENTICAL to the oracle: the guest-write trace (seq kind ea val stream_off, wall-clock report words masked), the guest-memory digest,
# the per-draw register-file digests of the re-captured stream (tools: `test_log_replay drawdig`) and the event stream (`cmp`); every record retired, 0 [pub-bad],
# no empty / owner violations, the report value computed once. RSX_SPINE_JITTER=seed (host only, read by the harness) makes P hold a seeded-random number of
# records at every push and burst-retire at random (rsx_pub.c pub_hold), so inline completion happens in a different order for every seed; the result must not move.
# "Jitter is real": different seeds give different hold signatures (jit=), the same seed twice gives the same one, and jittered cells really held records.
# Captures: the synthetic one built here, and the in-level capture when present (KZ3_R157_CAP, never committed, game data).
# KZ3_L2A_SEEDS (default 6; r157: KZ3_L2A_SEEDS_R157, default 2) sets the seeds per cell. Seeds are 1..N, fixed, so a run repeats exactly.
# Negative controls (each must be caught by a named check): JITDROP (jitter loses the word stores: trace, memory), NOJIT (the jitter is ignored: the jitter-is-real check), TRACE (one trace line altered:
# the trace compare), DRAW (one per-draw digest altered), MEM (one digest line altered).
# Not a control here: a jitter that also holds the barrier kinds: no replay re-reads a held barrier word, so L2a cannot see it;
# test_pub_locks.sh's NOBARRIER control covers held barrier kinds.
# NOT covered, on purpose: the legs through prepare / be_null and the LD_EMIT_SPLIT=0 oracle of the design (patches 2223 and 2224: ld_draw_prepare/emit, be_null)
# are not on main. The cell list in cells() is where an EMIT_SPLIT axis and the be_null op-stream digest plug in; until then L2a covers CG + P + the harness.
# The L2b live-renderer replay hook is part 2 (maintainer, native Windows 11). SKIP without the patched toolkit or patch 2225; a skipped required check
# makes the test FAIL unless KZ3_ALLOW_SKIP=1.
#   nix develop .#ci --command tools/smoke/test_l2a.sh
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
V="$PT/libs/video"; K="$PT/libs/kzr"
source "$ROOT/tools/smoke/pub_srcs.inc"
if ! grep -q rsx_pub_set_jitter "$V/rsx_pub.h" 2>/dev/null; then
  if [[ "${KZ3_ALLOW_SKIP:-0}" == 1 ]]; then echo "[test_l2a] SKIP: no patched toolkit with patch 2225 ($V) (KZ3_ALLOW_SKIP=1)"; exit 0; fi
  echo "[test_l2a] FAIL: no patched toolkit with patch 2225 ($V); run tools/ps3recomp-patched.sh, or KZ3_ALLOW_SKIP=1 to skip"; exit 1
fi
O="$ROOT/build/smoke-host/l2a"; [[ -e "$O" ]] && "$ROOT/tools/safe_rm.sh" "$O"; mkdir -p "$O/work"
rc=0; fail() { echo "[test_l2a] FAIL: $*"; rc=1; }
CF=(-std=gnu17 -O1 -g -w -ffunction-sections -fdata-sections "-Wl,--gc-sections" -pthread)
build() { # out [extra gcc args]
  local out="$1"; shift
  local ex=(); [[ -f "$V/rsx_tiling.c" ]] && ex=("$V/rsx_tiling.c")
  pub_src_args "$V" "$K"
  "${CC:-gcc}" "${CF[@]}" -I "$PT/include" -I "$V" "$@" "$ROOT/tools/smoke/test_log_replay.c" "$ROOT/tools/smoke/test_sync_hist_stubs.c" "$ROOT/tools/smoke/test_log_replay_stubs.c" \
      "$V/rsx_commands.c" "${PUB_SRC[@]}" "${ex[@]}" -lm -o "$out"
}
build "$O/t" || { echo "[test_l2a] FAIL: build"; exit 1; }
build "$O/t_drop" -DRSX_PUB_MUTANT_JITDROP || fail "build JITDROP"
build "$O/t_nojit" -DRSX_PUB_MUTANT_NOJIT || fail "build NOJIT"
"$O/t" gen "$O/work/cap" >"$O/gen.out" 2>&1 || { fail "gen: $(tail -2 "$O/gen.out")"; exit 1; }

# run BIN CAP TAG [ENV=VAL ...]: replay with trace, memory digest, stats; then the per-draw digests of the re-capture (tag.draw)
run() {
  local bin="$1" cap="$2" tag="$3"; shift 3
  mkdir -p "$O/work/o_$tag"
  env "$@" LD_REPLAY_PUBTRACE="$O/$tag.trace" LD_REPLAY_MEMDIGEST="$O/$tag.dig" "$bin" replay "$cap" "$O/work/o_$tag" >"$O/$tag.out" 2>"$O/$tag.err"
  local r=$?
  [[ $r == 0 || $r == 4 || ( "${RUN_TOL:-0}" == 1 && $r == 1 ) ]] || { fail "$tag: replay rc $r: $(tail -2 "$O/$tag.out") $(head -2 "$O/$tag.err")"; return 1; }
  "$O/t" drawdig "$O/work/o_$tag/fifo-capture.kz3fc" >"$O/$tag.draw" 2>&1 || { fail "$tag: drawdig"; return 1; }
}
st() { sed -n "s/.*\[replay-pub\].* $2=\([0-9a-f]*\).*/\1/p" "$O/$1.out" | head -1; }   # st TAG FIELD
cmpev() { "$O/t" cmp "$O/work/o_$1/fifo-capture.kz3fc" "$O/work/o_$2/fifo-capture.kz3fc" 2>&1 | grep -c "mismatches 0"; }

# cells MODE LAG SEED  -> the matrix, one line each. An EMIT_SPLIT / be_null axis plugs in here.
cells() { local m l s; for m in 1 verify; do for l in 0 7 64; do echo "$m $l 0"; for s in $(seq 1 "$1"); do echo "$m $l $s"; done; done; done; }

one() { # label capture seeds
  local L="$1" cap="$2" ns="$3"
  echo "[test_l2a] == $L (oracle RSX_PUB=0, $ns seed(s) per cell)"
  run "$O/t" "$cap" "$L.ref" RSX_PUB=0 || return
  local n; n=$(wc -l <"$O/$L.ref.trace"); [[ "$n" -gt 20 ]] || fail "$L: too few guest signals traced ($n)"
  local nd; nd=$(sed -n 's/.*draws=\([0-9]*\).*/\1/p' "$O/$L.ref.draw"); [[ "${nd:-0}" -gt 0 ]] || fail "$L: no draws in the oracle's re-capture"
  local ncell=0 m l s tag
  declare -A SIGS=()
  while read -r m l s; do
    tag="$L.m${m}_l${l}_s${s}"
    local args=(RSX_PUB="$m" RSX_PUB_LAG="$l"); [[ "$s" != 0 ]] && args+=(RSX_SPINE_JITTER="$s")
    run "$O/t" "$cap" "$tag" "${args[@]}" || continue
    ncell=$((ncell+1))
    cmp -s "$O/$L.ref.trace" "$O/$tag.trace" || fail "$tag: guest-write trace differs from the oracle: $(diff "$O/$L.ref.trace" "$O/$tag.trace" | head -3 | tr '\n' ' ')"
    cmp -s "$O/$L.ref.dig" "$O/$tag.dig" || fail "$tag: guest memory differs from the oracle: $(diff "$O/$L.ref.dig" "$O/$tag.dig" | head -3 | tr '\n' ' ')"
    cmp -s "$O/$L.ref.draw" "$O/$tag.draw" || fail "$tag: per-draw digests differ from the oracle: $(diff "$O/$L.ref.draw" "$O/$tag.draw" | head -3 | tr '\n' ' ')"
    [[ "$(cmpev "$L.ref" "$tag")" == 1 ]] || fail "$tag: re-captured event stream differs from the oracle"
    [[ "$(st "$tag" rec)" == "$n" && "$(st "$tag" retired)" == "$n" && "$(st "$tag" pending)" == 0 ]] || fail "$tag: rec/retired/pending: $(grep -m1 replay-pub "$O/$tag.out") (want $n traced)"
    [[ "$(st "$tag" bad)" == 0 && "$(st "$tag" empty_bad)" == 0 && "$(st "$tag" owner_bad)" == 0 ]] || fail "$tag: violations: $(grep -m1 replay-pub "$O/$tag.out")"
    [[ "$(st "$tag" rep)" == "$(st "$tag" repcalc)" ]] || fail "$tag: report value computed $(st "$tag" repcalc)x for $(st "$tag" rep) reports"
    grep -q '^\[pub-bad\]' "$O/$tag.err" && fail "$tag: printed [pub-bad]: $(grep -m1 '^\[pub-bad\]' "$O/$tag.err")"
    if [[ "$s" != 0 ]]; then
      local h sg; h="$(st "$tag" held_max)"; sg="$(st "$tag" jit)"
      [[ "${h:-0}" -ge 2 ]] || fail "$tag: jittered cell held at most ${h:-0} record(s): the jitter is not real"
      [[ -n "$sg" && "$sg" != 0 ]] || fail "$tag: no jitter signature"
      [[ "$m/$l" == "1/0" ]] && SIGS[$s]="$sg"
    fi
  done < <(cells "$ns")
  # jitter is real: distinct seeds -> distinct signatures; the same seed twice -> the same one
  local -A seen=(); local dup=0 k
  for k in "${!SIGS[@]}"; do [[ -n "${seen[${SIGS[$k]}]:-}" ]] && dup=1; seen[${SIGS[$k]}]=1; done
  [[ $ns -lt 2 || $dup == 0 ]] || fail "$L: two seeds drew the same hold sequence (signatures ${SIGS[*]})"
  run "$O/t" "$cap" "$L.rep1" RSX_PUB=1 RSX_PUB_LAG=0 RSX_SPINE_JITTER=1 || return
  [[ "$(st "$L.rep1" jit)" == "${SIGS[1]:-x}" ]] || fail "$L: seed 1 twice drew different holds ($(st "$L.rep1" jit) vs ${SIGS[1]:-none})"
  echo "[test_l2a] $L: $ncell cells identical to the oracle (trace, memory, $nd per-draw digests, event stream); $n signals; jitter signatures ${SIGS[*]:-none}"
  # ---- negative controls (each must be caught)
  run "$O/t_drop" "$cap" "$L.n_drop" RSX_PUB=1 RSX_SPINE_JITTER=3 && {
    cmp -s "$O/$L.ref.trace" "$O/$L.n_drop.trace" && fail "$L: control JITDROP not caught by the trace" || echo "[test_l2a] $L control JITDROP: trace differs as it must"
    cmp -s "$O/$L.ref.dig" "$O/$L.n_drop.dig" && echo "[test_l2a] $L control JITDROP: memory digest equal (the lost stores were rewritten or not in the final image); the trace catches it" || echo "[test_l2a] $L control JITDROP: memory digest differs as it must"; }
  run "$O/t_nojit" "$cap" "$L.n_nj" RSX_PUB=1 RSX_SPINE_JITTER=3 && run "$O/t_nojit" "$cap" "$L.n_nj2" RSX_PUB=1 RSX_SPINE_JITTER=4 && {
    # the same checks the matrix makes: held_max >= 2 and two seeds drawing different holds
    if [[ "$(st "$L.n_nj" held_max)" -ge 2 && "$(st "$L.n_nj" jit)" != "$(st "$L.n_nj2" jit)" ]]; then fail "$L: control NOJIT not caught (jit $(st "$L.n_nj") / $(st "$L.n_nj2"), held_max $(st "$L.n_nj" held_max))"
    else echo "[test_l2a] $L control NOJIT: held_max $(st "$L.n_nj" held_max), seeds 3 and 4 signatures $(st "$L.n_nj" jit) / $(st "$L.n_nj2" jit): the jitter-is-real check fails as it must"; fi; }
  # TRACE / MEM / DRAW: the compares themselves on a damaged copy of a cell's output
  head -n -1 "$O/$L.ref.trace" >"$O/$L.n_tr.trace"; echo "9 9 0 0 0" >>"$O/$L.n_tr.trace"
  cmp -s "$O/$L.ref.trace" "$O/$L.n_tr.trace" && fail "$L: control TRACE not caught" || echo "[test_l2a] $L control TRACE: an altered trace line differs as it must"
  { head -n -1 "$O/$L.ref.dig"; echo "0 0"; } >"$O/$L.n_mem.dig"
  cmp -s "$O/$L.ref.dig" "$O/$L.n_mem.dig" && fail "$L: control MEM not caught" || echo "[test_l2a] $L control MEM: an altered digest line differs as it must"
  { head -n -1 "$O/$L.ref.draw" | sed '1s/ [0-9a-f]*$/ 0000000000000000/'; tail -n 1 "$O/$L.ref.draw"; } >"$O/$L.n_dr.draw"
  cmp -s "$O/$L.ref.draw" "$O/$L.n_dr.draw" && fail "$L: control DRAW not caught" || echo "[test_l2a] $L control DRAW: an altered per-draw digest differs as it must"
}
one synth "$O/work/cap/fifo-capture.kz3fc" "${KZ3_L2A_SEEDS:-6}"
RCAP="${KZ3_R157_CAP:-$ROOT/work/rsx/r157/cap/fifo-capture.kz3fc}"
if [[ -f "$RCAP" ]]; then one r157 "$RCAP" "${KZ3_L2A_SEEDS_R157:-2}"; else echo "[test_l2a] SKIP r157: no capture ($RCAP; optional)"; fi
if [[ $rc != 0 ]]; then echo "[test_l2a] FAIL"; exit 1; fi
echo "[test_l2a] PASS"
