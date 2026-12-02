#!/usr/bin/env bash
# Patch 2239 host test: KZ3_WAIT_ACCT's exact run-level totals (jobs= pmpre= pm= other= dropped= dropjob=) and
# KZ3_PM_EMPTY_STATS's [pm-empty] line (see test_wacct_totals.c), the PM-run call sites in cellSpurs.c, the jn read
# order (spurs_policy.c, after the context setup) and the per-kernel pm-worker names, and nine
# negative controls (each a deliberately broken copy that must FAIL). SKIP without the patched toolkit or patch 2239
# (WACCT_TREE=DIR to point at another tree). No game data, no GPU.
#   nix develop .#re --command tools/sandbox.sh -- tools/smoke/test_wacct_totals.sh
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; O="$ROOT/work/smoke/wacct_totals"; mkdir -p "$O"
T="${WACCT_TREE:-$ROOT/work/ps3recomp-patched}"
[[ -f "$T/runtime/diag/kz3_wait_acct.c" ]] || { echo "SKIP: no patched toolkit at $T"; exit 0; }
grep -q KZ3_PM_EMPTY_STATS "$T/runtime/diag/kz3_wait_acct.c" || { echo "SKIP: patch 2239 not in $T (run tools/ps3recomp-patched.sh)"; exit 0; }
command -v gcc >/dev/null || { echo "SKIP: no gcc"; exit 0; }

# build DIAGDIR OUT: the test against the kz3_wait_acct.{c,h} in DIAGDIR
build() {
  rm -f "$2"
  gcc -std=gnu17 -O1 -w -pthread -DKZ3_WACCT_TEST_CLOCK -I "$1" -I "$T/include" -o "$2" "$ROOT/tools/smoke/test_wacct_totals.c" 2>&1 | grep -m8 "error\|undefined"
  [[ -x "$2" ]]
}
# run BIN DIR: all three modes, outputs in DIR; prints the result lines, exit 0 only when all pass
run_all() {
  local rc=0 m
  for m in on noempty off; do
    timeout 60 "$1" "$m" "$2" > "$2/out_$m.txt" 2>&1 || rc=1
    grep -E "^(FAIL|PASS)" "$2/out_$m.txt" | head -6
  done
  return $rc
}
# srccheck CELLSPURS SPUCHANNELS: exactly 4 kz3_wacct_pm_begin() sites, each followed by kz3_wacct_job(0); before its
# kz3_wacct_end(KZ3_WA_PMRUN, and the SPU hot path still gated on g_kz3_wacct > 0
srccheck() {
  local n bad
  n=$(grep -c "kz3_wacct_pm_begin()" "$1")
  [[ "$n" == 4 ]] || { echo "FAIL srccheck: $n kz3_wacct_pm_begin() sites in cellSpurs.c, expected 4"; return 1; }
  bad=$(awk '/kz3_wacct_pm_begin\(\)/ {open=1; job=0; next}
             open && /kz3_wacct_job\(0\);/ {job=1}
             open && /kz3_wacct_end\(KZ3_WA_PMRUN/ {if (!job) bad++; open=0}
             END {print bad+0}' "$1")
  [[ "$bad" == 0 ]] || { echo "FAIL srccheck: $bad PM run(s) end without kz3_wacct_job(0) first"; return 1; }
  n=$(grep -c "if (g_kz3_wacct > 0) kz3_wacct_job(" "$2")
  [[ "$n" == 2 ]] || { echo "FAIL srccheck: spu_channels.c has $n gated kz3_wacct_job( sites, expected 2"; return 1; }
  echo "PASS srccheck: 4 pm_begin sites, job(0) before each PMRUN end, SPU hot path gated"
}

# jncheck CELLSPURS SPURSPOLICY: [pm-empty]'s jn reads LS 0x12E2 at the run start only AFTER spu_run_policy_module's
# context setup (a fresh/reset context reloads the PM image, so a pre-setup read would count a reset as a moved job
# number); kz3_spu_loop asks for it (-2) before the run and calls kz3_wacct_pm_note after; pm-worker record names carry
# the kernel (a record has one writer, the seqlock's assumption)
jncheck() {
  local ok
  ok=$(awk '/^int spu_run_policy_module\(/ {f=1}
            f && /memcpy\(ctx->ls \+ 0xA00/ {cp=NR}
            f && /g_spurs_pm_jn0 = / && !st {st=NR}
            f && /^}/ {f=0}
            END {print (cp && st > cp) ? 1 : 0}' "$2")
  [[ "$ok" == 1 ]] || { echo "FAIL jncheck: spurs_policy.c stores g_spurs_pm_jn0 before (or without) the PM image copy"; return 1; }
  ok=$(awk '/^static DWORD WINAPI kz3_spu_loop|^static .*kz3_spu_loop\(/ {f=1}
            f && /g_spurs_pm_jn0 = -2;/ {ask=NR}
            f && /ls\[0x12E2\]/ && ask && !run {early=1}
            f && /spu_run_policy_module\(/ && ask && !run {run=NR}
            f && /kz3_wacct_pm_note\(/ && run {note=NR}
            f && /^}/ {f=0}
            END {print (ask && run && note && !early) ? 1 : 0}' "$1")
  [[ "$ok" == 1 ]] || { echo "FAIL jncheck: kz3_spu_loop does not ask for jn0 before the run, reads LS 0x12E2 before it, or has no kz3_wacct_pm_note after it"; return 1; }
  grep -q '"pm-worker:k%d/wid%u/spu%u:%s"' "$1" || { echo "FAIL jncheck: pm-worker [wacct] name without the kernel"; return 1; }
  echo "PASS jncheck: jn0 read after the PM context setup, asked before and noted after the kz3_spu_loop run, pm-worker names per kernel"
}

fail=0
build "$T/runtime/diag" "$O/t_wacct_totals" || { echo "FAIL: build"; exit 1; }
run_all "$O/t_wacct_totals" "$O" || fail=1
srccheck "$T/libs/spurs/cellSpurs.c" "$T/runtime/spu/spu_channels.c" || fail=1
jncheck "$T/libs/spurs/cellSpurs.c" "$T/runtime/spu/spurs_policy.c" || fail=1

# negative controls: each mutation must make the test fail
C="$O/neg"; mkdir -p "$C"
neg() {   # neg NAME SED-EXPR
  mkdir -p "$C/$1"; cp "$T/runtime/diag/kz3_wait_acct.c" "$T/runtime/diag/kz3_wait_acct.h" "$C/$1/"
  sed -i "$2" "$C/$1/kz3_wait_acct.c" "$C/$1/kz3_wait_acct.h"
  if cmp -s "$C/$1/kz3_wait_acct.c" "$T/runtime/diag/kz3_wait_acct.c" && cmp -s "$C/$1/kz3_wait_acct.h" "$T/runtime/diag/kz3_wait_acct.h"; then
    echo "FAIL negative control $1: the mutation did not apply"; fail=1; return; fi
  if ! build "$C/$1" "$C/$1/t"; then echo "FAIL negative control $1: build"; fail=1; return; fi
  if run_all "$C/$1/t" "$C/$1" >"$C/$1/result.txt" 2>&1; then echo "FAIL negative control $1: the broken variant passed"; fail=1
  else echo "PASS negative control $1: $(grep -m1 '^FAIL' "$C/$1/result.txt")"; fi
}
neg nodrop  's|/\* drop-computed \*/|drop_ns = 0; drop_n = 0; dropj_ns = 0; dropj_n = 0;|'
neg jobleak 's|t->run_job_ns = 0; /\* pm-run-reset \*/||'
neg hotpath 's|return kz3_wacct_on() ? kz3_wacct_pm_begin_slow() : 0;|return kz3_wacct_pm_begin_slow();|'
neg annzero 's|if (t \&\& image \&\& t->pm_t0) t->run_ann++;|if (t \&\& t->pm_t0) t->run_ann++;|'
mkdir -p "$C/src"; cp "$T/libs/spurs/cellSpurs.c" "$C/src/cellSpurs.c"
sed -i '0,/kz3_wacct_pm_begin()/s//kz3_wacct_begin()/' "$C/src/cellSpurs.c"
if srccheck "$C/src/cellSpurs.c" "$T/runtime/spu/spu_channels.c" >"$C/src/result.txt"; then echo "FAIL negative control srccheck: passed with a site removed"; fail=1
else echo "PASS negative control srccheck: $(cat "$C/src/result.txt")"; fi
# jncheck negative controls: NAME FILE(cellSpurs|policy) SED-EXPR
negjn() {
  mkdir -p "$C/$1"; cp "$T/libs/spurs/cellSpurs.c" "$T/runtime/spu/spurs_policy.c" "$C/$1/"
  sed -i "$3" "$C/$1/$2"
  if cmp -s "$C/$1/$2" "$( [[ $2 == cellSpurs.c ]] && echo "$T/libs/spurs/$2" || echo "$T/runtime/spu/$2")"; then
    echo "FAIL negative control $1: the mutation did not apply"; fail=1; return; fi
  if jncheck "$C/$1/cellSpurs.c" "$C/$1/spurs_policy.c" >"$C/$1/result.txt"; then echo "FAIL negative control $1: the broken variant passed"; fail=1
  else echo "PASS negative control $1: $(cat "$C/$1/result.txt")"; fi
}
negjn jnearly spurs_policy.c '/    s_pm_data\[wid\]\[spu_num\] = wkl_data;/i\    if (g_spurs_pm_jn0 == -2) g_spurs_pm_jn0 = 0;'
negjn jnpeek  cellSpurs.c    '/if (wa0 \&\& g_kz3_pmempty) g_spurs_pm_jn0 = -2;/a\            { volatile int pre = t_kz3_pmc ? t_kz3_pmc->ls[0x12E2] : 0; (void)pre; }'
negjn nonote  cellSpurs.c    's|kz3_wacct_pm_note(g_spurs_pm_polls,|(void)(g_spurs_pm_polls,|'
negjn wname   cellSpurs.c    's|"pm-worker:k%d/wid%u/spu%u:%s", a->kt, |"pm-worker:wid%u/spu%u", |'

[[ $fail == 0 ]] && echo "PASS test_wacct_totals" || echo "FAIL test_wacct_totals"
exit $fail
