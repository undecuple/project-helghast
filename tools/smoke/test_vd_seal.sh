#!/usr/bin/env bash
# Host test for KZ3 patch 2224: the seal list with oq_close first, the B1 fill edge and the seal assert
# (libs/video/rsx_vd_seal.h), plus structural checks on how rsx_live_draw.c uses them.
# No game data, no GPU. Linux cc (and MinGW when x86_64-w64-mingw32-gcc exists: the header and the test compile -fsyntax-only).
#   1. tools/smoke/test_vd_seal.c builds plain and must PASS (a seal between a decision and its commit, early appends, staging after the seal, seal order,
#      query chunks).
#   2. Negative controls, each must FAIL (the guarded condition mutated):
#        LDF_MUTANT_NO_EDGE         an append before its fill goes unnoticed
#        LDF_MUTANT_NO_SEAL_CHECK   the submit does not look at the staging sequence
#        LDV_MUTANT_SEAL_NO_ORDER   the seal does not check that oq_close is first
#        LDP_MUTANT_OQ_SPLIT_OK     a query ended in another chunk goes unnoticed
#   3. Structure of rsx_live_draw.c (python): the flush, the ring-wrap submit, the write-back chunk and 2213's sampler-only wrap submit go through ld_seal
#      and not a bare ld_oq_close; ld_seal
#      records oq_close first; ld_vbd_submit asserts the fills before it reads the table; ld_vd_fill runs decide, bytes, commit in that order and the table
#      append is in commit only. Controls: a bare ld_oq_close in the flush (and in ld_smp_wrap_nodrain), the seal assert removed, commit before bytes, the append moved into decide.
# SKIP without the patched toolkit or patch 2224.
#   nix develop .#ci --command tools/smoke/test_vd_seal.sh
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
V="$PT/libs/video"
if [[ ! -f "$V/rsx_vd_seal.h" ]]; then
  if [[ "${KZ3_ALLOW_SKIP:-0}" == 1 ]]; then echo "[test_vd_seal] SKIP: no patched toolkit with patch 2224 ($V) (KZ3_ALLOW_SKIP=1)"; exit 0; fi
  echo "[test_vd_seal] FAIL: no patched toolkit with patch 2224 ($V); run tools/ps3recomp-patched.sh, or KZ3_ALLOW_SKIP=1 to skip"; exit 1
fi
O="$ROOT/build/smoke-host/vd_seal"; [[ -d "$O" ]] && "$ROOT/tools/safe_rm.sh" "$O"; mkdir -p "$O"
rc=0; fail() { echo "[test_vd_seal] FAIL: $*"; rc=1; }
CC1="${CC:-cc}"
T="$ROOT/tools/smoke/test_vd_seal.c"
build() { local out="$1"; shift; "$CC1" -std=c11 -Wall -Wextra -Werror -O1 "$@" -I"$V" "$T" -o "$out"; }
CROSS=0; [[ "$("$CC1" -dumpmachine 2>/dev/null)" == *mingw* ]] && CROSS=1   # the .#win shell: cc cannot run its output, so only the compiles below run

if [[ $CROSS == 0 ]]; then
build "$O/t" 2>"$O/build.log" || { fail "build: $(head -5 "$O/build.log")"; exit 1; }
"$O/t" >"$O/t.out" 2>&1 || { fail "the plain build did not pass: $(tail -4 "$O/t.out")"; }
grep -E "test_vd_seal\] (fill|seal|queries)" "$O/t.out" | sed 's/^/  /'
for m in LDF_MUTANT_NO_EDGE LDF_MUTANT_NO_SEAL_CHECK LDV_MUTANT_SEAL_NO_ORDER LDP_MUTANT_OQ_SPLIT_OK; do
  if ! build "$O/t_$m" -D"$m" 2>"$O/b_$m.log"; then fail "build of mutant $m: $(head -3 "$O/b_$m.log")"; continue; fi
  if "$O/t_$m" >"$O/m_$m.out" 2>&1; then fail "mutant $m was NOT caught (the test passed with the guarded condition mutated)"
  else echo "  control $m caught: $(grep -m1 'FAIL:' "$O/m_$m.out" | cut -c1-150)"; fi
done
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
    return [l.split('/*')[0] for l in lines[a:b]]
def check(lines):
    errs = []
    for name in ('ld_flush_body', 'ld_rm_try_wrap', 'ld_wbd_chunk', 'ld_smp_wrap_nodrain'):   # the last: patch 2213's sampler-only wrap submit
        f = func(lines, name)
        if f is None: errs.append('%s not found' % name); continue
        t = '\n'.join(f)
        if 'ld_seal(' not in t: errs.append('%s does not go through ld_seal' % name)
        if re.search(r'\bld_oq_close\(\);', t): errs.append('%s calls ld_oq_close directly (a bare close skips the seal funnel)' % name)
    f = func(lines, 'ld_seal')
    if f is None: errs.append('ld_seal not found')
    else:
        t = '\n'.join(f)
        a, b, c = t.find('ldv_seal_begin('), t.find('LDV_STEP_OQ_CLOSE'), t.find('ld_oq_close();')
        if not (0 <= a < b < c): errs.append('ld_seal: begin, the oq_close step and ld_oq_close are not in that order')
    f = func(lines, 'ld_vbd_submit')
    if f is None: errs.append('ld_vbd_submit not found')
    else:
        t = '\n'.join(f); a, b = t.find('ldf_seal_check('), t.find('Reset(g.clist')
        if a < 0: errs.append('ld_vbd_submit does not assert the fills (ldf_seal_check)')
        elif b >= 0 and a > b: errs.append('ld_vbd_submit asserts the fills after it reset the copy list')
    f = func(lines, 'ld_vd_fill')
    if f is None: errs.append('ld_vd_fill not found')
    else:
        t = '\n'.join(f); p = [t.find('ld_vd_decide('), t.find('ld_vd_bytes('), t.find('ld_vd_commit(')]
        if min(p) < 0 or not (p[0] < p[1] < p[2]): errs.append('ld_vd_fill does not run decide, bytes, commit in that order')
    for name, want, deny in (('ld_vd_decide', None, ('ldf_append(', 'g_vd.n_cp++', 'rsx_vd_stage_write(')),
                             ('ld_vd_bytes', 'rsx_vd_stage_write(', ('ldf_append(', 'g_vd.n_cp')),
                             ('ld_vd_commit', 'ldf_append(', ('rsx_vd_stage_write(',))):
        f = func(lines, name)
        if f is None: errs.append('%s not found' % name); continue
        t = '\n'.join(f)
        if want and want not in t: errs.append('%s does not contain %s' % (name, want))
        for d in deny:
            if d in t: errs.append('%s contains %s (the fill edge: staging bytes first, the table append at commit)' % (name, d))
    return errs
mode = sys.argv[2] if len(sys.argv) > 2 else ''
lines = list(src)
if mode == 'BARE_CLOSE':
    a = next(i for i, l in enumerate(lines) if l.startswith('static void ld_flush_body('))
    i = next(i for i in range(a, len(lines)) if 'ld_seal(' in lines[i]); lines[i] = '    ld_oq_close();'
elif mode == 'BARE_CLOSE_SMP':   # patch 2213's sampler-only wrap submit back on a bare close
    a = next(i for i, l in enumerate(lines) if l.startswith('static int ld_smp_wrap_nodrain('))
    i = next(i for i in range(a, len(lines)) if 'ld_seal(' in lines[i]); lines[i] = '    ld_oq_close();'
elif mode == 'NO_SEAL_ASSERT':
    lines = [l.replace('ldf_seal_check(', 'ldf_noop_check(') for l in lines]
elif mode == 'COMMIT_BEFORE_BYTES':
    lines = [l for l in lines]
    i = next(i for i, l in enumerate(lines) if l.strip() == 'ld_vd_bytes(&j);'); j = next(k for k in range(i, len(lines)) if lines[k].strip() == 'ld_vd_commit(&j);')
    lines[i], lines[j] = lines[j], lines[i]
elif mode == 'APPEND_IN_DECIDE':
    i = next(i for i, l in enumerate(lines) if l.startswith('static int ld_vd_decide('))
    k = next(k for k in range(i, len(lines)) if lines[k].startswith('{'))
    lines.insert(k + 1, '    ldf_append(g_vd.cp, &g_vd.n_cp, LD_VD_COPIES, 0, 0, 0, 0, &g_ld_fillst);')
errs = check(lines)
if mode: sys.exit(0 if errs else 1)   # a control: must produce an error
for e in errs: print('  ' + e)
sys.exit(1 if errs else 0)
PY
if python3 -I "$O/struct.py" "$SRC" >"$O/struct.out" 2>&1; then echo "  structure of rsx_live_draw.c ok"; else fail "structure: $(cat "$O/struct.out")"; fi
for m in BARE_CLOSE BARE_CLOSE_SMP NO_SEAL_ASSERT COMMIT_BEFORE_BYTES APPEND_IN_DECIDE; do
  if python3 -I "$O/struct.py" "$SRC" "$m" >/dev/null 2>&1; then echo "  structure control $m caught"; else fail "structure control $m was NOT caught"; fi
done

# ---- MinGW: the header and the test compile ----
MG=x86_64-w64-mingw32-gcc
if command -v "$MG" >/dev/null 2>&1; then
  if "$MG" -std=c11 -Wall -Wextra -Werror -fsyntax-only -I"$V" "$T" 2>"$O/mg.log"; then echo "  MinGW: header and test compile"; else fail "MinGW header/test: $(head -3 "$O/mg.log")"; fi
else echo "  MinGW not on PATH: skipped (run in nix develop .#win)"; fi

[[ $rc == 0 ]] && echo "[test_vd_seal] PASS" || echo "[test_vd_seal] FAIL"
exit $rc
