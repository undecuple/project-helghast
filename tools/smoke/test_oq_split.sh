#!/usr/bin/env bash
# Host test for KZ3 patch 2233 (KZ3_OQ_SPLIT): the occlusion-query segment state machine (rsx_oq_seg.h) on a mock GPU against the RSX
# ZPASS counter oracle (test_oq_split.c), modes 0/1/2, built twice (NQ=64 NRB=16: index wrap and reuse, ring drops; the real 8192/4096).
# Negative controls (sed on the header, each must FAIL): dropseg, dropfirst, doubleboundary, oldalways, noclose, lazyclear, anymulti
# (MULTI for any several-segment window: N-Q1 changes windows no split touched), nocadence (mode 2 ignores inlist_mark), stalemark (the
# list reset keeps the mark); and the walker model built with -DCTL_INLIST_ZERO (an in-list split zeroes the unsubmitted count). Source check:
# rsx_live_draw.c opens every segment through ld_oq_open_seg, the no-wait submit decides through ld_oqs_split_decide and the list reset's
# ld_gt_begin reopens and clears the in-list mark (ld_oqs_list_start), mode 2 splits at mode 1's cadence and keeps g_ld_unsubmitted,
# a failed sum pipeline falls back to mode 0, a missing witness heap records no witness query, sink_report classifies through rsx_oqs_report and sets OQ_PENDING_MULTI, the draw paths treat PENDING_MULTI as resolved;
# a mutated copy must fail it.
# Verify witnesses (KZ3_OQ_SPLIT=2[w|c|n] / 1n): runs 0, 1, 1n, 2w, 2c, 2wc, 2n with the vk_rule (one active query at a time) in the runs
# without w / c; rsx_oqs_tally / rsx_oqs_verdict unit vectors; model controls -DCTL_BOUNDARY_OVER (must FAIL with sw over, sc equal, null
# nz > 0 and combined verdict LEAK), -DCTL_WHOLE_UNDER (must FAIL with 2wc and combined verdict AMBIGUOUS_NEED_NATIVE) and -DCTL_LAZY_OVER
# (vkd3d's lazy Begin: the segment over-counts, the null probe reads 0; must FAIL with the same AMBIGUOUS_NEED_NATIVE: a clean null run
# never settles sum != whole); header controls tallyabs32, tallyflip, tallyswap, nullbefore (the null probe before the End: vk_rule),
# nullsettles (a clean null run taken as proof), feedswap / feednocw / feedmulti (rsx_oqs_vfeed), nullnz (rsx_oqs_null_add), witndrop /
# wit2alone / witbad (rsx_oqs_wit_parse); source check: the chained twin inside the segment's Begin / End on the direct and packet paths,
# the null probes resolved before Close, ld_oqs_vdrain feeds through rsx_oqs_vfeed / rsx_oqs_null_add with the right arguments and counts
# nothing by itself, ld_oqs_wit_env takes the parser's letters unchanged; 5 more mutated copies (twin dropped from ldb_oq_end, twin End after
# the segment End, chained sum fed as the segment sum, null value not counted, letters overridden). No game data, no GPU; SKIP without 2233.
#   nix develop .#ci --command tools/smoke/test_oq_split.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
V="$PT/libs/video"
T="[test_oq_split]"
if [[ ! -f "$V/rsx_oq_seg.h" ]]; then echo "$T SKIP: toolkit without patch 2233 ($V; run tools/ps3recomp-patched.sh)"; exit 0; fi
O="$ROOT/build/smoke-host/oq_split"; mkdir -p "$O/mut"
CC="${CC:-cc}"
W="-std=gnu11 -Wall -Wextra -Werror -O2"
$CC $W -I"$V" "$ROOT/tools/smoke/test_oq_split.c" -o "$O/t"
$CC $W -DNQ=64u -DNRB=16u -I"$V" "$ROOT/tools/smoke/test_oq_split.c" -o "$O/t64"
"$O/t64"
"$O/t"
neg() {   # name, sed expression: the mutated header must FAIL the test (the small build: wrap and reuse happen)
  sed "$2" "$V/rsx_oq_seg.h" > "$O/mut/rsx_oq_seg.h"
  if cmp -s "$V/rsx_oq_seg.h" "$O/mut/rsx_oq_seg.h"; then echo "$T FAIL: mutation '$1' did not change the header"; exit 1; fi
  $CC $W -DNQ=64u -DNRB=16u -I"$O/mut" "$ROOT/tools/smoke/test_oq_split.c" -o "$O/t_$1"
  if "$O/t_$1" 0x2233 20000 > "$O/t_$1.out" 2>&1; then echo "$T FAIL: negative control '$1' not detected"; exit 1; fi
  echo "$T negative control '$1': detected ($(grep -m1 'FAIL: ' "$O/t_$1.out" | sed 's/^\[test_oq_split\] //'))"
}
neg dropseg        's#\*n = s->segs;#*n = s->segs - 1;#'                                            # the sum misses the newest segment
neg dropfirst      's#\*first = s->first_serial;#*first = s->first_serial + 1;#'                    # the sum starts one segment late
neg doubleboundary 's#rsx_oqs_open(s, be); s->reopen++;#rsx_oqs_open(s, be); s->open = 0; s->reopen++;#'   # eager reopen leaves open=0: overlapping segments
neg oldalways      's#if (s->mode == 0) return RSX_OQS_R_ALWAYS_MULTI;#return RSX_OQS_R_ALWAYS_MULTI;#'    # several segments back to ALWAYS (0xFFFF)
neg noclose        's#    rsx_oqs_close(s, be, RSX_OQS_C_SPLIT);#    s->open = 0;#'                   # split without End: a submit with an open query
neg lazyclear      's#    s->first_serial = s->serial;#    (void)0;#'                                   # CLEAR does not restart first_serial
neg anymulti       's#    if (s->segs != s->win_splits + 1u) return RSX_OQS_R_ALWAYS_MULTI;#    (void)0;#'   # N-Q1 for windows no split touched
neg nocadence      's#    return v > threshold;#    return (void)v, unsub > threshold;#'                        # mode 2 splits at every chunk-site call
neg stalemark      's#static inline void rsx_oqs_list_reset(rsx_oqs_seg\* s) { s->inlist_mark = 0; }#static inline void rsx_oqs_list_reset(rsx_oqs_seg* s) { (void)s; }#'   # the mark outlives the list
$CC $W -DNQ=64u -DNRB=16u -DCTL_INLIST_ZERO -I"$V" "$ROOT/tools/smoke/test_oq_split.c" -o "$O/t_inlistzero"
if "$O/t_inlistzero" 0x2233 20000 > "$O/t_inlistzero.out" 2>&1; then echo "$T FAIL: negative control 'inlistzero' not detected"; exit 1; fi
echo "$T negative control 'inlistzero': detected ($(grep -m1 'FAIL: ' "$O/t_inlistzero.out" | sed 's/^\[test_oq_split\] //'))"
# verify witnesses: header controls (the tally, the null probe's place, the decision rule)
neg tallyabs32  's#const uint64_t d = over ? a - ref : ref - a;#const uint64_t d = (uint32_t)(over ? a - ref : ref - a);#'   # the difference in 32 bits
neg tallyflip   's#if ((a == 0) != (ref == 0)) t->flip++;#(void)0;#'                                                 # no zero / nonzero flip count
neg tallyswap   's#if (over) t->over++; else t->under++;#if (over) t->under++; else t->over++;#'                    # over and under swapped
neg nullbefore  $'/rsx_oqs_nprobe(s, be);   \\/\\* W_NULL: after the End/d\ns#^    rsx_oqs_close(s, be, RSX_OQS_C_SPLIT);#    if (s->mode == 2) rsx_oqs_nprobe(s, be);\\n    rsx_oqs_close(s, be, RSX_OQS_C_SPLIT);#'   # the probe while the segment is open
neg nullsettles 's#        return RSX_OQS_V_AMBIGUOUS_NEED_NATIVE; #        return null_n ? RSX_OQS_V_PASS : RSX_OQS_V_AMBIGUOUS_NEED_NATIVE; #'   # a clean null run taken as proof
neg feedswap    's#if (hw) { rsx_oqs_tally_add(&sw\[m\], sum, whole);#if (hw) { rsx_oqs_tally_add(\&sw[m], sum, ch);#'   # sw fed with the chained sum
neg feednocw    's#rsx_oqs_tally_add(&cw\[m\], ch, whole); rsx_oqs_tally_add(&cw\[2\], ch, whole);#(void)cw;#'           # cw never fed
neg feedmulti   's#    const int m = multi != 0;#    const int m = 0; (void)multi;#'                                            # every window counted single
neg nullnz      's#    if (x) { t->nz++;#    if (0) { t->nz++;#'                                                     # a nonzero null probe not counted
neg witndrop    's#if ((wt \& RSX_OQS_W_NULL) \&\& (wt \& (RSX_OQS_W_WHOLE | RSX_OQS_W_CHAIN)))#if (0)#'          # 2wn keeps the probe beside the witness
neg wit2alone   's#    if (mode == 2 \&\& !e\[1\]) wt = RSX_OQS_W_WHOLE;#    (void)0;#'                                # KZ3_OQ_SPLIT=2 no longer 2w
neg witbad      's#        else { \*note = RSX_OQS_WN_BAD; return 0; }#        else continue;#'                         # a mistyped letter silently runs another condition
# model controls: each must FAIL and show the decision rule's reading
ctl() {   # name, define, then grep patterns the output must hold
  local n="$1" d="$2"; shift 2
  $CC $W -DNQ=64u -DNRB=16u -D"$d" -I"$V" "$ROOT/tools/smoke/test_oq_split.c" -o "$O/t_$n"
  if "$O/t_$n" 0x2233 20000 > "$O/t_$n.out" 2>&1; then echo "$T FAIL: model control '$n' not detected"; exit 1; fi
  for p in "$@"; do grep -Eq "$p" "$O/t_$n.out" || { echo "$T FAIL: model control '$n': no line matching '$p'"; exit 1; }; done
  echo "$T model control '$n': detected ($(grep -m1 -o 'combined verdict=[A-Z_]*' "$O/t_$n.out"))"
}
ctl boundaryover CTL_BOUNDARY_OVER 'mode 2wc: .* sw=[0-9]+/[1-9][0-9]*/0' 'mode 2wc: .* sc=[0-9]+/0/0' 'mode 2wc: .* cw=[0-9]+/[1-9][0-9]*/0' \
    'mode 2n: .* null n=[1-9][0-9]* nz=[1-9]' 'mode 1n: .* verdict=LEAK' 'combined verdict=LEAK'
ctl wholeunder CTL_WHOLE_UNDER 'mode 2wc: .* sc=[0-9]+/0/0' 'mode 2wc: .*verdict=AMBIGUOUS_NEED_NATIVE' 'mode 2n: .* nz=0 .*verdict=PASS' \
    'combined verdict=AMBIGUOUS_NEED_NATIVE' 'combined verdict 1n=AMBIGUOUS_NEED_NATIVE'
# vkd3d's lazy Begin: an over-count entering the next segment (and its twin) where the null probe cannot see it; must give the same reading as
# wholeunder: the clean null run does not separate a wrong whole witness from a segment over-count
ctl lazyover CTL_LAZY_OVER 'mode 2wc: .* sw=[0-9]+/[1-9][0-9]*/0' 'mode 2wc: .* sc=[0-9]+/0/0' 'mode 2wc: .* cw=[0-9]+/[1-9][0-9]*/0' \
    'mode 2n: .* nz=0 ' 'mode 1n: .* nz=0 ' 'combined verdict=AMBIGUOUS_NEED_NATIVE' 'combined verdict 1n=AMBIGUOUS_NEED_NATIVE'
# the runtime source must drive the header the way the model does
F="$V/rsx_live_draw.c"
cat > "$O/src.py" <<'PY'
import re, sys
src = open(sys.argv[1]).read()
L = src.split('\n')
def func(name):
    a = next((i for i, l in enumerate(L) if re.match(r'static [^;]*\b' + re.escape(name) + r'\(', l) and not l.split('/*')[0].rstrip().endswith(';')), None)
    if a is None: return None
    b = next((i for i in range(a + 1, len(L)) if L[i].startswith('}')), len(L))
    return '\n'.join(l.split('/*')[0] for l in L[a:b])
errs = []
def need(text, s, n, where):
    c = text.count(s) if text is not None else 0
    if c < n: errs.append('%s: %r found %d, need %d' % (where, s, c, n))
need(src, 'ld_oq_open_seg(', 3, 'file')                       # the definition, ld_oq_before_draw, ld_oq_prepare_draw
need(func('ld_oq_before_draw'), 'ld_oq_open_seg(NULL)', 1, 'ld_oq_before_draw')
need(func('ld_oq_prepare_draw'), 'ld_oq_open_seg(pk)', 1, 'ld_oq_prepare_draw')
for fn in ('ld_oq_before_draw', 'ld_oq_prepare_draw'):
    need(func(fn), 'if (st == OQ_PENDING_MULTI) { st = OQ_RESOLVED;', 1, fn)
    t = func(fn) or ''
    if re.search(r'BeginQuery|LDP_OP_OQ_BEGIN|g_oq\.sg\.serial\+\+', t): errs.append('%s begins a query itself (not through ld_oq_open_seg)' % fn)
need(func('ld_oq_open_seg'), 'rsx_oqs_open(&g_oq.sg,', 1, 'ld_oq_open_seg')
b = func('ld_submit_nowait_body') or ''
need(b, 'const int d = ld_oqs_split_decide();', 1, 'ld_submit_nowait_body')
need(b, 'g_oqs.reopen_pending = 1;', 1, 'ld_submit_nowait_body')
p = [b.find('ld_oqs_split_decide()'), b.find('g_oqs.reopen_pending = 1;'), b.find('ld_submit_core('), b.find('g_ld_chunk++'), b.find('ld_gt_begin();')]
if min(p) < 0 or not (p[0] < p[1] < p[2] < p[3] < p[4]): errs.append('ld_submit_nowait_body: split decision, reopen_pending, submit, chunk++, ld_gt_begin not in that order %s' % p)
g = func('ld_gt_begin') or ''
q = [g.find('ld_oqs_list_start();'), g.find('return')]
if min(q) < 0 or q[0] > q[1]: errs.append('ld_gt_begin: ld_oqs_list_start() must run first (before its early return): the mode-1 reopen')
need(func('ld_oqs_list_start'), 'if (g_oqs.reopen_pending) { g_oqs.reopen_pending = 0; ld_oqs_reopen(); }', 1, 'ld_oqs_list_start')
if re.search(r'g_oq\.(sg\.)?open\)\s*return', b): errs.append('ld_submit_nowait_body still refuses on an open query by itself')
k = b.find('ld_submit_core(')
if 'g_ld_unsubmitted = 0' in b[:k if k >= 0 else len(b)]: errs.append('ld_submit_nowait_body zeroes g_ld_unsubmitted before it submits (the in-list split leaves draws behind)')
dd = func('ld_oqs_split_decide') or ''
need(dd, 'rsx_oqs_split(&g_oq.sg,', 1, 'ld_oqs_split_decide')
need(dd, 'rsx_oqs_inlist_due(&g_oq.sg, g_ld_unsubmitted,', 1, 'ld_oqs_split_decide')
need(dd, 'if (d == RSX_OQS_S_INLIST) g_oq.sg.inlist_mark = g_ld_unsubmitted;', 1, 'ld_oqs_split_decide')
if not (0 <= dd.find('rsx_oqs_inlist_due(') < dd.find('rsx_oqs_split(')): errs.append('ld_oqs_split_decide: the mode 2 cadence must be decided before the split')
need(func('ld_oqs_list_start'), 'rsx_oqs_list_reset(&g_oq.sg);', 1, 'ld_oqs_list_start')
cr = func('ld_oqs_create') or ''
need(cr, 'mode = 0; g_oqs.mode = 0; g_oq.sg.mode = 0;', 1, 'ld_oqs_create (sum pipeline failed: mode 0)')
for fn in ('ldq_wbegin', 'ldq_wend'):
    t = next((l for l in L if l.startswith('static void %s(' % fn)), '')
    if not (0 <= t.find('if (!g_oqs.wheap) return;') < t.find('g_oqs.wheap,')): errs.append('%s: no guard for a missing witness heap' % fn)
need(func('ld_oqs_reopen'), 'rsx_oqs_reopen(&g_oq.sg,', 1, 'ld_oqs_reopen')
r = func('sink_report') or ''
need(r, 'rsx_oqs_report(&g_oq.sg, ld_oqbe(NULL), arg >> 24, LD_OQ_N, &first, &nseg)', 1, 'sink_report')
need(r, 'ld_oq_clear()', 1, 'sink_report')
need(r, 'ld_oqs_multi(i, first, nseg,', 1, 'sink_report')
need(func('ld_oqs_multi'), 'g_oq.slot[i].state = OQ_PENDING_MULTI;', 1, 'ld_oqs_multi')
need(func('ld_oq_clear'), 'rsx_oqs_clear(&g_oq.sg,', 1, 'ld_oq_clear')
need(func('ld_oq_close_c'), 'rsx_oqs_close(&g_oq.sg,', 1, 'ld_oq_close_c')
c = func('ld_submit_core') or ''
need(c, 'ld_oqs_submit_hook(0, 0);', 1, 'ld_submit_core'); need(c, 'ld_oqs_submit_hook(1, v);', 1, 'ld_submit_core')
if c.find('ld_oqs_submit_hook(0, 0);') > c.find('->Close('): errs.append('ld_submit_core: the witness must end before Close')
# verify witnesses: the chained twin strictly inside the segment's Begin / End on every path (direct and packet), the null probe
for fn in ('ldq_begin', 'ldb_oq_begin'):
    t = func(fn) or ''
    a, b = t.find('BeginQuery(g.list, g_oq.heap,'), t.find('if (g_oqs.cheap) g.list->lpVtbl->BeginQuery(g.list, g_oqs.cheap,')
    if a < 0 or b < 0 or b < a: errs.append('%s: the chained twin must begin right after the segment BeginQuery %s' % (fn, (a, b)))
for fn in ('ldq_end', 'ldb_oq_end'):
    t = func(fn) or ''
    a, b = t.find('if (g_oqs.cheap) g.list->lpVtbl->EndQuery(g.list, g_oqs.cheap,'), t.find('EndQuery(g.list, g_oq.heap,')
    if a < 0 or b < 0 or a > b: errs.append('%s: the chained twin must end before the segment EndQuery %s' % (fn, (a, b)))
np_ = next((l for l in L if l.startswith('static void ldq_nprobe(')), None)
npb = func('ldq_nprobe') or ''
if np_ is None or not (0 <= npb.find('if (!g_oqs.nheap) return;') < npb.find('BeginQuery(g.list, g_oqs.nheap,') < npb.find('EndQuery(g.list, g_oqs.nheap,')):
    errs.append('ldq_nprobe: guard, Begin, End on g_oqs.nheap not in that order')
if not re.search(r'static rsx_oqs_be b = \{ NULL, ldq_begin, ldq_end, ldq_wbegin, ldq_wend, ldq_nprobe \};', src): errs.append('ld_oqbe: ldq_nprobe not in the backend')
h = func('ld_oqs_submit_hook') or ''
q = [h.find('if (phase == 0) {'), h.find('ld_oqs_null_resolve();'), h.find('if (!g_oqs.probe) return;')]
if min(q) < 0 or not (q[0] < q[1] < q[2]): errs.append('ld_oqs_submit_hook: the null probes must be resolved in phase 0 before the probe-only early return %s' % q)
need(func('ld_oqs_null_resolve'), 'ResolveQueryData(g.list, g_oqs.nheap,', 2, 'ld_oqs_null_resolve')
vd = func('ld_oqs_vdrain') or ''
need(vd, 'const int m = g_oqs.vq[k].n > 1u;', 1, 'ld_oqs_vdrain')
need(vd, 'rsx_oqs_vfeed(g_oqs.t_sw, g_oqs.t_sc, g_oqs.t_cw, m, hw, hc, cpu, ch, w);', 1, 'ld_oqs_vdrain (the tested feed, argument order)')
need(vd, 'const int hw = g_oqs.vq[k].has_w, hc = g_oqs.vq[k].has_c;', 1, 'ld_oqs_vdrain')
need(vd, 'const u64 x = g_oqs.vmap[LD_OQS_V_NULL + (g_oqs.nl[k].first + j) % LD_OQS_NN];', 1, 'ld_oqs_vdrain (null read)')
need(vd, 'rsx_oqs_null_add(&g_oqs.null, x);', 1, 'ld_oqs_vdrain (the tested null count)')
if re.search(r'rsx_oqs_tally_add\(|null\.(n|nz|sum|max)\b\s*(\+\+|\+=|=)', vd): errs.append('ld_oqs_vdrain counts by itself (not through rsx_oqs_vfeed / rsx_oqs_null_add)')
we = func('ld_oqs_wit_env') or ''
need(we, 'const char* e = getenv("KZ3_OQ_SPLIT");', 1, 'ld_oqs_wit_env')
need(we, 'const int wt = rsx_oqs_wit_parse(mode, e, &note);', 1, 'ld_oqs_wit_env (the tested parser)')
need(we, 'return wt;', 1, 'ld_oqs_wit_env')
if re.search(r'\bwt\s*(\|=|&=|=[^=])', we.replace('const int wt = rsx_oqs_wit_parse(mode, e, &note);', '')): errs.append('ld_oqs_wit_env changes the letters by itself')
need(func('ld_oqs_print_verify'), 'rsx_oqs_verdict(&g_oqs.t_sw[2], &g_oqs.t_sc[2], &g_oqs.t_cw[2], g_oqs.null.n, g_oqs.null.nz)', 1, 'the [oq-verify] verdict')
need(func('ld_oqs_vpush'), 'ResolveQueryData(g.list, g_oqs.cheap,', 2, 'ld_oqs_vpush')
need(func('ld_oqs_create'), 'ld_oqs_wit_env(mode)', 1, 'ld_oqs_create')
for e in errs: print('  ' + e)
sys.exit(1 if errs else 0)
PY
python3 "$O/src.py" "$F" || { echo "$T FAIL: source check"; exit 1; }
grep -vF 'ld_oqs_list_start();' "$F" > "$O/mut/rsx_live_draw.c"
if python3 "$O/src.py" "$O/mut/rsx_live_draw.c" > /dev/null; then echo "$T FAIL: source-check control (reopen hook removed) not detected"; exit 1; fi
sed 's#if (st == OQ_PENDING_MULTI) { st = OQ_RESOLVED;#if (0) { st = OQ_RESOLVED;#' "$F" > "$O/mut/rsx_live_draw.c"
if python3 "$O/src.py" "$O/mut/rsx_live_draw.c" > /dev/null; then echo "$T FAIL: source-check control (PENDING_MULTI unresolved) not detected"; exit 1; fi
sed 's#if (d == RSX_OQS_S_INLIST) g_oq.sg.inlist_mark = g_ld_unsubmitted;#if (d == RSX_OQS_S_INLIST) g_ld_unsubmitted = 0;#' "$F" > "$O/mut/rsx_live_draw.c"
if python3 "$O/src.py" "$O/mut/rsx_live_draw.c" > /dev/null; then echo "$T FAIL: source-check control (in-list split zeroes the count) not detected"; exit 1; fi
sed 's#mode = 0; g_oqs.mode = 0; g_oq.sg.mode = 0;#(void)0;#' "$F" > "$O/mut/rsx_live_draw.c"
if python3 "$O/src.py" "$O/mut/rsx_live_draw.c" > /dev/null; then echo "$T FAIL: source-check control (no mode-0 fallback) not detected"; exit 1; fi
grep -vF 'if (g_oqs.cheap) g.list->lpVtbl->EndQuery(g.list, g_oqs.cheap, D3D12_QUERY_TYPE_OCCLUSION, (UINT)(serial % LD_OQ_N));   /* patch 2233: W_CHAIN twin first */' "$F" > "$O/mut/rsx_live_draw.c"
if python3 "$O/src.py" "$O/mut/rsx_live_draw.c" > /dev/null; then echo "$T FAIL: source-check control (twin dropped from ldb_oq_end) not detected"; exit 1; fi
python3 - "$F" "$O/mut/rsx_live_draw.c" <<'PY'
import sys
s = open(sys.argv[1]).read()
tw = '    if (g_oqs.cheap) g.list->lpVtbl->EndQuery(g.list, g_oqs.cheap, D3D12_QUERY_TYPE_OCCLUSION, (UINT)(serial % LD_OQ_N));   /* W_CHAIN twin first */\n'
seg = '        g.list->lpVtbl->EndQuery(g.list, g_oq.heap, D3D12_QUERY_TYPE_OCCLUSION,\n                                 (UINT)(serial % LD_OQ_N));\n'
assert s.count('    ' + tw) == 1 and s.count(seg) == 1, 'ldq_end twin / segment End text changed'
s = s.replace('    ' + tw, '').replace(seg, seg + '    ' + tw)   # ldq_end: the twin ends after the segment
open(sys.argv[2], 'w').write(s)
PY
if python3 "$O/src.py" "$O/mut/rsx_live_draw.c" > /dev/null; then echo "$T FAIL: source-check control (twin End after the segment End in ldq_end) not detected"; exit 1; fi
sed 's#rsx_oqs_vfeed(g_oqs.t_sw, g_oqs.t_sc, g_oqs.t_cw, m, hw, hc, cpu, ch, w);#rsx_oqs_vfeed(g_oqs.t_sw, g_oqs.t_sc, g_oqs.t_cw, m, hw, hc, ch, cpu, w);#' "$F" > "$O/mut/rsx_live_draw.c"
if python3 "$O/src.py" "$O/mut/rsx_live_draw.c" > /dev/null; then echo "$T FAIL: source-check control (drain feeds the chained sum as the segment sum) not detected"; exit 1; fi
sed 's#rsx_oqs_null_add(&g_oqs.null, x);#if (x) rsx_oqs_null_add(\&g_oqs.null, 0);#' "$F" > "$O/mut/rsx_live_draw.c"
if python3 "$O/src.py" "$O/mut/rsx_live_draw.c" > /dev/null; then echo "$T FAIL: source-check control (null probe value not counted) not detected"; exit 1; fi
sed 's#const int wt = rsx_oqs_wit_parse(mode, e, &note);#int wt = rsx_oqs_wit_parse(mode, e, \&note); if (mode == 2) wt = RSX_OQS_W_WHOLE;#' "$F" > "$O/mut/rsx_live_draw.c"
if python3 "$O/src.py" "$O/mut/rsx_live_draw.c" > /dev/null; then echo "$T FAIL: source-check control (letters overridden outside the parser) not detected"; exit 1; fi
echo "$T source check + 9 negative controls: PASS"
echo "$T PASS"
