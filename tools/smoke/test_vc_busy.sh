#!/usr/bin/env bash
# Host test for KZ3 patch 2224 : the busy rule of libs/video/rsx_vd_seal.h (ldv_wait_idle) at ld_vc_drop and at the
# top of the lookup's state==2 branch, plus structural checks on rsx_live_draw.c.
# No game data, no GPU. Linux cc (and MinGW when x86_64-w64-mingw32-gcc exists: the header and the test compile -fsyntax-only).
#   1. tools/smoke/test_vc_busy.c builds plain and must PASS (inline fills never busy; a pending entry is counted at a drop and at a lookup).
#   2. Negative control, must FAIL: LDV_MUTANT_NO_BUSY_CHECK (the hook does not look at the sequences).
#   3. Structure of rsx_live_draw.c (python): ld_vc_drop's first statement is the hook; the lookup's state==2 branch starts with it; ld_vd_commit stamps
#      busy_seq; ld_vd_bytes publishes g_ld_fill_done. Controls: the drop hook removed, the lookup hook removed, the stamp removed.
# SKIP without the patched toolkit or patch 2224.
#   nix develop .#ci --command tools/smoke/test_vc_busy.sh
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
V="$PT/libs/video"
if [[ ! -f "$V/rsx_vd_seal.h" ]]; then
  if [[ "${KZ3_ALLOW_SKIP:-0}" == 1 ]]; then echo "[test_vc_busy] SKIP: no patched toolkit with patch 2224 ($V) (KZ3_ALLOW_SKIP=1)"; exit 0; fi
  echo "[test_vc_busy] FAIL: no patched toolkit with patch 2224 ($V); run tools/ps3recomp-patched.sh, or KZ3_ALLOW_SKIP=1 to skip"; exit 1
fi
O="$ROOT/build/smoke-host/vc_busy"; [[ -d "$O" ]] && "$ROOT/tools/safe_rm.sh" "$O"; mkdir -p "$O"
rc=0; fail() { echo "[test_vc_busy] FAIL: $*"; rc=1; }
CC1="${CC:-cc}"
T="$ROOT/tools/smoke/test_vc_busy.c"
build() { local out="$1"; shift; "$CC1" -std=c11 -Wall -Wextra -Werror -O1 "$@" -I"$V" "$T" -o "$out"; }
CROSS=0; [[ "$("$CC1" -dumpmachine 2>/dev/null)" == *mingw* ]] && CROSS=1   # the .#win shell: cc cannot run its output, so only the compiles below run

if [[ $CROSS == 0 ]]; then
build "$O/t" 2>"$O/build.log" || { fail "build: $(head -5 "$O/build.log")"; exit 1; }
"$O/t" >"$O/t.out" 2>&1 || { fail "the plain build did not pass: $(tail -4 "$O/t.out")"; }
grep -E "test_vc_busy\] (inline|lagging)" "$O/t.out" | sed 's/^/  /'
m=LDV_MUTANT_NO_BUSY_CHECK
if ! build "$O/t_$m" -D"$m" 2>"$O/b_$m.log"; then
  fail "build of mutant $m: $(head -3 "$O/b_$m.log")"
elif "$O/t_$m" >"$O/m_$m.out" 2>&1; then
  fail "mutant $m was NOT caught (the test passed with the guarded condition mutated)"
else
  echo "  control $m caught: $(grep -m1 'FAIL:' "$O/m_$m.out" | cut -c1-150)"
fi
else echo "  cross shell: the run and the mutants need nix develop .#ci; compiling only"; fi

# ---- structure of rsx_live_draw.c ----
SRC="$V/rsx_live_draw.c"
cat >"$O/struct.py" <<'PY'
import re, sys
src = open(sys.argv[1]).read().split('\n')
def func(lines, name):
    a = next((i for i, l in enumerate(lines) if re.match(r'static [^;]*\b' + re.escape(name) + r'\(', l) and not l.rstrip().endswith(';')), None)
    if a is None: return None
    b = next((i for i in range(a + 1, len(lines)) if lines[i].startswith('}')), len(lines))
    return lines[a:b]
def code(lines): return [l.split('/*')[0].strip() for l in lines if l.split('/*')[0].strip() and l.strip() != '{']
def check(lines):
    errs = []
    f = func(lines, 'ld_vc_drop')
    if f is None: errs.append('ld_vc_drop not found')
    else:
        c = code(f)[1:]   # drop the signature
        if not c or 'ldv_wait_idle(' not in c[0]: errs.append('ld_vc_drop: the first statement is not the busy hook')
    f = func(lines, 'ld_vc_lookup')
    if f is None: errs.append('ld_vc_lookup not found')
    else:
        i = next((i for i, l in enumerate(f) if l.strip().startswith('if (e->state == 2) {')), None)
        if i is None: errs.append('ld_vc_lookup: the state==2 branch not found')
        else:
            nxt = next((l for l in f[i + 1:] if l.split('/*')[0].strip()), '')
            if 'ldv_wait_idle(' not in nxt: errs.append('ld_vc_lookup: the state==2 branch does not start with the busy hook')
    f = func(lines, 'ld_vd_commit')
    if f is None or not any('e->busy_seq = j->seq' in l for l in f): errs.append('ld_vd_commit does not stamp busy_seq')
    f = func(lines, 'ld_vd_bytes')
    if f is None or not any('g_ld_fill_done' in l for l in f): errs.append('ld_vd_bytes does not publish g_ld_fill_done')
    return errs
mode = sys.argv[2] if len(sys.argv) > 2 else ''
lines = list(src)
if mode == 'NO_DROP_HOOK':
    a = next(i for i, l in enumerate(lines) if l.startswith('static void ld_vc_drop(')); k = next(k for k in range(a, len(lines)) if 'ldv_wait_idle(' in lines[k]); del lines[k]
elif mode == 'NO_LOOKUP_HOOK':
    a = next(i for i, l in enumerate(lines) if l.startswith('static ld_vc_entry* ld_vc_lookup(')); k = next(k for k in range(a, len(lines)) if 'ldv_wait_idle(' in lines[k]); del lines[k]
elif mode == 'NO_STAMP':
    lines = [l.replace('e->busy_seq = j->seq;', '') for l in lines]
errs = check(lines)
if mode: sys.exit(0 if errs else 1)   # a control: must produce an error
for e in errs: print('  ' + e)
sys.exit(1 if errs else 0)
PY
if python3 -I "$O/struct.py" "$SRC" >"$O/struct.out" 2>&1; then echo "  structure of rsx_live_draw.c ok"; else fail "structure: $(cat "$O/struct.out")"; fi
for m in NO_DROP_HOOK NO_LOOKUP_HOOK NO_STAMP; do
  if python3 -I "$O/struct.py" "$SRC" "$m" >/dev/null 2>&1; then echo "  structure control $m caught"; else fail "structure control $m was NOT caught"; fi
done

# ---- MinGW: the header and the test compile ----
MG=x86_64-w64-mingw32-gcc
if command -v "$MG" >/dev/null 2>&1; then
  if "$MG" -std=c11 -Wall -Wextra -Werror -fsyntax-only -I"$V" "$T" 2>"$O/mg.log"; then echo "  MinGW: header and test compile"; else fail "MinGW header/test: $(head -3 "$O/mg.log")"; fi
else echo "  MinGW not on PATH: skipped (run in nix develop .#win)"; fi

[[ $rc == 0 ]] && echo "[test_vc_busy] PASS" || echo "[test_vc_busy] FAIL"
exit $rc
