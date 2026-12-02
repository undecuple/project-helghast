#!/usr/bin/env bash
# Host test for KZ3 patch 2224: the transfer ops of libs/video/rsx_draw_packet.h (RES_BARRIER, COPY_TEX, COPY_RES, COPY_BUF,
# DISPATCH), ldp_xs_op, the be_null hashes, plus structural checks on how rsx_live_draw.c records the remaining list calls.
# No game data, no GPU. Linux cc (and MinGW when x86_64-w64-mingw32-gcc exists: the header and the test compile -fsyntax-only).
#   1. tools/smoke/test_draw_xfer_calllog.c builds plain and must PASS.
#   2. Negative controls, each must FAIL (the guarded condition mutated):
#        DROP_XF_BARRIER  emit loses the resource barriers of the transfer ops   (call log)
#        DROP_XF_COPY     emit loses the copy ops                                (call log)
#        XS_NO_FLUSH      a full packet loses the op instead of being replayed   (overflow)
#        XF_NO_RANGE      a payload index outside the packet is replayed         (bad_xf)
#   3. Structure of rsx_live_draw.c (python): between ld_xs_begin() and ld_xs_end() no direct ResourceBarrier/CopyTextureRegion/CopyResource/Dispatch call of
#      g.list; begin and end are balanced; ldb_dispatch_body is the one body of the compute pass. Controls: a direct call inside a sequence, a missing end.
# SKIP without the patched toolkit or patch 2224.
#   nix develop .#ci --command tools/smoke/test_draw_xfer_calllog.sh
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
V="$PT/libs/video"
if ! grep -q LDP_OP_RES_BARRIER "$V/rsx_draw_packet.h" 2>/dev/null; then
  if [[ "${KZ3_ALLOW_SKIP:-0}" == 1 ]]; then echo "[test_draw_xfer_calllog] SKIP: no patched toolkit with patch 2224 ($V) (KZ3_ALLOW_SKIP=1)"; exit 0; fi
  echo "[test_draw_xfer_calllog] FAIL: no patched toolkit with patch 2224 ($V); run tools/ps3recomp-patched.sh, or KZ3_ALLOW_SKIP=1 to skip"; exit 1
fi
O="$ROOT/build/smoke-host/draw_xfer"; [[ -d "$O" ]] && "$ROOT/tools/safe_rm.sh" "$O"; mkdir -p "$O"
rc=0; fail() { echo "[test_draw_xfer_calllog] FAIL: $*"; rc=1; }
CC1="${CC:-cc}"
T="$ROOT/tools/smoke/test_draw_xfer_calllog.c"
build() { local out="$1"; shift; "$CC1" -std=c11 -Wall -Wextra -Werror -O1 "$@" -I"$V" "$T" -o "$out"; }
CROSS=0; [[ "$("$CC1" -dumpmachine 2>/dev/null)" == *mingw* ]] && CROSS=1   # the .#win shell: cc cannot run its output, so only the compiles below run

if [[ $CROSS == 0 ]]; then
build "$O/t" 2>"$O/build.log" || { fail "build: $(head -5 "$O/build.log")"; exit 1; }
"$O/t" >"$O/t.out" 2>&1 || { fail "the plain build did not pass: $(tail -4 "$O/t.out")"; }
grep -E "xfer_calllog\] (calllog|overflow|be_null|bad)" "$O/t.out" | sed 's/^/  /'
for m in LDP_MUTANT_DROP_XF_BARRIER LDP_MUTANT_DROP_XF_COPY LDP_MUTANT_XS_NO_FLUSH LDP_MUTANT_XF_NO_RANGE; do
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
DIRECT = re.compile(r'g\.list->lpVtbl->(ResourceBarrier|CopyTextureRegion|CopyResource|CopyBufferRegion|Dispatch)\b')
def check(lines):
    errs = []
    depth_open = None; nbegin = nend = 0; sequences = 0
    for i, l in enumerate(lines):
        t = l.split('/*')[0]
        if l.startswith('static'): continue
        if re.search(r'\bld_xs_begin\(\);', t): nbegin += 1; depth_open = i; sequences += 1
        elif re.search(r'\bld_xs_end\(\);', t): nend += 1; depth_open = None
        elif depth_open is not None and DIRECT.search(t): errs.append('line %d: a direct list call inside a transfer sequence (begun at line %d)' % (i + 1, depth_open + 1))
    if nbegin != nend: errs.append('ld_xs_begin %d, ld_xs_end %d: unbalanced' % (nbegin, nend))
    if sequences < 9: errs.append('only %d transfer sequences found (want the swin, feedback, depth snapshot, depth window, two blits and three readbacks = 9)' % sequences)
    txt = '\n'.join(lines)
    if len(re.findall(r'ldb_dispatch_body\(', txt)) < 3: errs.append('the compute pass is not one body (ldb_dispatch_body: definition, forward declaration, two callers)')
    if re.search(r'SetComputeRootDescriptorTable\(\s*g\.list,\s*0,\s*source_table', txt): errs.append('zdepth_snapshot still sets its compute tables by hand')
    return errs
mode = sys.argv[2] if len(sys.argv) > 2 else ''
lines = list(src)
if mode == 'DIRECT_IN_SEQ':
    i = next(i for i, l in enumerate(lines) if 'ld_xs_copy_res(s->fb_tex, s->tex);' in l)
    lines.insert(i + 1, '    g.list->lpVtbl->CopyResource(g.list, s->fb_tex, s->tex);')
elif mode == 'MISSING_END':
    i = next(i for i, l in enumerate(lines) if re.search(r'^\s*ld_xs_end\(\);', l) and not l.startswith('static'))
    del lines[i]
errs = check(lines)
if mode: sys.exit(0 if errs else 1)   # a control: must produce an error
for e in errs: print('  ' + e)
sys.exit(1 if errs else 0)
PY
if python3 -I "$O/struct.py" "$SRC" >"$O/struct.out" 2>&1; then echo "  structure of rsx_live_draw.c ok"; else fail "structure: $(cat "$O/struct.out")"; fi
for m in DIRECT_IN_SEQ MISSING_END; do
  if python3 -I "$O/struct.py" "$SRC" "$m" >/dev/null 2>&1; then echo "  structure control $m caught"; else fail "structure control $m was NOT caught"; fi
done

# ---- MinGW: the header and the test compile ----
MG=x86_64-w64-mingw32-gcc
if command -v "$MG" >/dev/null 2>&1; then
  if "$MG" -std=c11 -Wall -Wextra -Werror -fsyntax-only -I"$V" "$T" 2>"$O/mg.log"; then echo "  MinGW: header and test compile"; else fail "MinGW header/test: $(head -3 "$O/mg.log")"; fi
else echo "  MinGW not on PATH: skipped (run in nix develop .#win)"; fi

[[ $rc == 0 ]] && echo "[test_draw_xfer_calllog] PASS" || echo "[test_draw_xfer_calllog] FAIL"
exit $rc
