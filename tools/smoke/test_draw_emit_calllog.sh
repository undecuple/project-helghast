#!/usr/bin/env bash
# Host test for KZ3 patch 2223: the draw packet, ldp_emit, be_null, the private RTV/DSV ring, the cursor latch, the
# occlusion-query chunk tracker and per-list caps (libs/video/rsx_draw_packet.h), plus structural checks on the way rsx_live_draw.c uses them.
# No game data, no GPU. Linux cc (and MinGW when x86_64-w64-mingw32-gcc exists: the header, the test and, in the .#win shell, rsx_live_draw.c are
# compiled -fsyntax-only).
#   1. tools/smoke/test_draw_emit_calllog.c builds plain and must PASS.
#   2. Negative controls, each must FAIL (the guarded condition mutated):
#        DROP_BARRIER   emit loses the barrier ops                                (call log)
#        NO_GEN_CHECK   emit ignores the view generation                          (view_gen)
#        OQ_SPLIT_OK    a query ended in another chunk goes unnoticed             (OQ chunks)
#        GLOBAL_CAPS    caps come from list 0 whatever the packet's list          (per-list caps, call log)
#        NO_ADVANCE     the cursor latch does not advance                         (cursor)
#        LATCH_EARLY    the latch is taken before the drop point                  (cursor; test-side mutant)
#        RING_STALE     a ring wrap keeps the cached indices                      (private ring)
#   3. Structure of rsx_live_draw.c (python): the cursor latch is after the last return of sink_end_impl and the legacy advance is skipped under
#      split; every RTV/DSV create site bumps the view generation. Controls: a return after the latch, the advance without `&& !split`, a create
#      site left on LD_SM_INVALIDATE.
# SKIP without the patched toolkit or patch 2223.
#   nix develop .#re --command tools/sandbox.sh -- tools/smoke/test_draw_emit_calllog.sh
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
V="$PT/libs/video"
if [[ ! -f "$V/rsx_draw_packet.h" ]]; then
  if [[ "${KZ3_ALLOW_SKIP:-0}" == 1 ]]; then echo "[test_draw_emit_calllog] SKIP: no patched toolkit with patch 2223 ($V) (KZ3_ALLOW_SKIP=1)"; exit 0; fi
  echo "[test_draw_emit_calllog] FAIL: no patched toolkit with patch 2223 ($V); run tools/ps3recomp-patched.sh, or KZ3_ALLOW_SKIP=1 to skip"; exit 1
fi
O="$ROOT/build/smoke-host/draw_emit"; [[ -d "$O" ]] && "$ROOT/tools/safe_rm.sh" "$O"; mkdir -p "$O"
rc=0; fail() { echo "[test_draw_emit_calllog] FAIL: $*"; rc=1; }
CC1="${CC:-cc}"
T="$ROOT/tools/smoke/test_draw_emit_calllog.c"
build() { local out="$1"; shift; "$CC1" -std=c11 -Wall -Wextra -Werror -O1 "$@" -I"$V" "$T" -o "$out"; }
CROSS=0; [[ "$("$CC1" -dumpmachine 2>/dev/null)" == *mingw* ]] && CROSS=1   # the .#win shell: cc cannot run its output, so only the compiles below run

if [[ $CROSS == 0 ]]; then
build "$O/t" 2>"$O/build.log" || { fail "build: $(head -5 "$O/build.log")"; exit 1; }
"$O/t" >"$O/t.out" 2>&1 || { fail "the plain build did not pass: $(tail -4 "$O/t.out")"; }
tail -9 "$O/t.out" | grep -E "calllog\]" | sed 's/^/  /'

for m in LDP_MUTANT_DROP_BARRIER LDP_MUTANT_NO_GEN_CHECK LDP_MUTANT_OQ_SPLIT_OK LDP_MUTANT_GLOBAL_CAPS LDP_MUTANT_NO_ADVANCE TEST_LATCH_EARLY LDP_MUTANT_RING_STALE; do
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
def check(lines):
    errs = []
    txt = '\n'.join(lines)
    a = next((i for i, l in enumerate(lines) if l.startswith('static void sink_end_impl(')), None)
    b = next((i for i, l in enumerate(lines) if l.startswith('static void sink_end(')), None)
    if a is None or b is None: return ['sink_end_impl / sink_end not found']
    # the body ends at sink_end_impl's closing brace (patch 2218 put its W0 group helpers between sink_end_impl and sink_end)
    b = next((i for i in range(a + 1, b) if lines[i].startswith('}')), b)
    body = lines[a:b]
    lat = [i for i, l in enumerate(body) if 'ldp_latch(' in l]
    if len(lat) != 1: errs.append('want exactly one ldp_latch in sink_end_impl, found %d' % len(lat))
    else:
        late = [i for i in range(lat[0], len(body)) if re.match(r'\s*return\b', body[i])]
        if late: errs.append('a return after the cursor latch (line +%d of sink_end_impl): a draw dropped after commit would have advanced the cursors' % late[0])
        pre = [i for i in range(0, lat[0]) if re.match(r'\s*return\b', body[i])]
        if not pre: errs.append('no early return found before the latch (structure changed: re-check where the last drop is)')
    if 'if (!vd_hit && !split)' not in '\n'.join(body): errs.append('the legacy cursor advance is not skipped under split')
    n_create = len(re.findall(r'Create(?:RenderTarget|DepthStencil)View\(', txt))
    n_bump = len(re.findall(r'LD_VIEW_INVALIDATE\(\),\s*g\.dev->lpVtbl->Create(?:RenderTarget|DepthStencil)View\(', txt))
    if n_create != n_bump: errs.append('%d RTV/DSV create sites, %d bump the view generation' % (n_create, n_bump))
    if 'g_ld_caps.list1' in '\n'.join(l for l in lines if 'ldb_bind_state' in l): errs.append('x')
    return errs
mode = sys.argv[2] if len(sys.argv) > 2 else ''
lines = list(src)
if mode == 'RET_AFTER_LATCH':
    i = next(i for i, l in enumerate(lines) if 'ldp_latch(' in l); lines.insert(i + 1, '        return;')
elif mode == 'ADVANCE_UNGATED':
    lines = [l.replace('if (!vd_hit && !split)', 'if (!vd_hit)') for l in lines]
elif mode == 'CREATE_UNBUMPED':
    i = next(i for i, l in enumerate(lines) if 'LD_VIEW_INVALIDATE(), g.dev->lpVtbl->CreateRenderTargetView(g.dev, g.backbuf' in l)
    lines[i] = lines[i].replace('LD_VIEW_INVALIDATE()', 'LD_SM_INVALIDATE()')
errs = check(lines)
if mode:
    sys.exit(0 if errs else 1)   # a control: must produce an error
for e in errs: print('  ' + e)
sys.exit(1 if errs else 0)
PY
if python3 -I "$O/struct.py" "$SRC" >"$O/struct.out" 2>&1; then echo "  structure of rsx_live_draw.c ok"; else fail "structure: $(cat "$O/struct.out")"; fi
for m in RET_AFTER_LATCH ADVANCE_UNGATED CREATE_UNBUMPED; do
  if python3 -I "$O/struct.py" "$SRC" "$m" >/dev/null 2>&1; then echo "  structure control $m caught"; else fail "structure control $m was NOT caught"; fi
done

# ---- MinGW: the header, the test and (in a shell that has the toolkit's headers) the live renderer compile ----
MG=x86_64-w64-mingw32-gcc
if command -v "$MG" >/dev/null 2>&1; then
  if "$MG" -std=c11 -Wall -Wextra -Werror -fsyntax-only -I"$V" "$T" 2>"$O/mg.log"; then echo "  MinGW: header and test compile"; else fail "MinGW header/test: $(head -3 "$O/mg.log")"; fi
  if [[ -d "$PT/include" ]]; then
    if (cd "$PT" && "$MG" -std=gnu17 -w -fsyntax-only -DPS3RECOMP_LL_STRIPED=1 -Iinclude -Ilibs/kzr/include -Ilibs/system -Ilibs/video -Iruntime libs/video/rsx_live_draw.c) 2>"$O/mg2.log"; then
      echo "  MinGW: rsx_live_draw.c compiles (-fsyntax-only)"; else fail "MinGW rsx_live_draw.c: $(head -4 "$O/mg2.log")"; fi
  fi
else echo "  MinGW not on PATH: skipped (run in nix develop .#win for the live-renderer compile)"; fi

[[ $rc == 0 ]] && echo "[test_draw_emit_calllog] PASS" || echo "[test_draw_emit_calllog] FAIL"
exit $rc
