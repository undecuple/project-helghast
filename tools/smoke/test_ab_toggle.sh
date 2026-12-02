#!/usr/bin/env bash
# Host test for KZ3 patch 2238 (KZ3_AB_TOGGLE, same-run A/B of one walker switch): the parser, the phase schedule, the [perf]
# tag, the arm check, and random write streams with random mode switches against the shipped decision code (rsx_ab_toggle.h
# plan and schedule, rsx_tex_clean.h rule and getter, rsx_tex_block.h skip and recount, rsx_const_delta.h, the real
# rsx_dispatch.c); negative controls that must FAIL, each a mutation of a shipped header (TBP_NOINVAL, TBP_NORECOUNT,
# PKM_NOENABLE, PKM_KEEPVALID with a dispatcher whose enable does not bump, CD_NODIRTY, TC_STATIC, APPLY_SKIPPED,
# LATE_ONEBOUND); and a source check of rsx_live_draw.c / cellGcmSys.c (no switchable getter read after the hook in
# ld_present_body, the getter cell, the plan executor, the tag) with its own negative controls. rsx_live_draw.c is Windows-only
# and is NOT compiled here. No game data, no GPU; SKIP without patch 2238.
#   nix develop .#re --command tools/sandbox.sh -- tools/smoke/test_ab_toggle.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PT="${KZ3_PATCHED_DIR:-$ROOT/work/ps3recomp-patched}"
V="${KZ3_VTX_DIR:-$PT/libs/video}"
INC="${KZ3_INC_DIR:-$PT/include}"
if [[ ! -f "$V/rsx_ab_toggle.h" ]]; then echo "[test_ab_toggle] SKIP: toolkit without patch 2238 ($V; run tools/ps3recomp-patched.sh)"; exit 0; fi
O="$ROOT/build/smoke-host/ab_toggle"; mkdir -p "$O/mut"
source "$ROOT/tools/pyresolve.sh"
CCW="${CC:-cc} -std=gnu11 -Wall -Wextra -Werror -Wno-unused-function -O2"
$CCW -I"$V" -I"$INC" "$ROOT/tools/smoke/test_ab_toggle.c" "$V/rsx_dispatch.c" -o "$O/t" -lm
"$O/t"

# A dispatcher whose rsx_dispatch_pkm_enable does not bump pso_gen: the plan's memo invalidation alone must keep it exact.
mkdir -p "$O/mut/nobump"
sed '/^void rsx_dispatch_pkm_enable/,/^}/ s#^    pkm_bump(rsx, 0);#    (void)rsx;#' "$V/rsx_dispatch.c" > "$O/mut/nobump/rsx_dispatch.c"
if cmp -s "$V/rsx_dispatch.c" "$O/mut/nobump/rsx_dispatch.c"; then echo "[test_ab_toggle] FAIL: nobump mutation did not change rsx_dispatch.c"; exit 1; fi
$CCW -I"$V" -I"$INC" "$ROOT/tools/smoke/test_ab_toggle.c" "$O/mut/nobump/rsx_dispatch.c" -o "$O/t_nobump" -lm
"$O/t_nobump" > "$O/nobump.out" || { cat "$O/nobump.out"; echo "[test_ab_toggle] FAIL: the plan is not exact with a dispatcher whose enable does not bump"; exit 1; }
echo "[test_ab_toggle] dispatcher without the enable bump: PASS (the memo invalidation carries it)"

neg() {   # name, sed expression on the shipped header $5 (default rsx_ab_toggle.h), extra cc flags, dispatcher source: the build must FAIL the test
  local name="$1" how="$2" defs="$3" ds="$4" hdr="${5:-rsx_ab_toggle.h}" inc="$V"
  mkdir -p "$O/mut/$name"
  sed "$how" "$V/$hdr" > "$O/mut/$name/$hdr"
  if cmp -s "$V/$hdr" "$O/mut/$name/$hdr"; then echo "[test_ab_toggle] FAIL: mutation '$name' did not change $hdr"; exit 1; fi
  inc="$O/mut/$name"
  # shellcheck disable=SC2086
  $CCW $defs -DSTREAMS=2000 -I"$inc" -I"$V" -I"$INC" "$ROOT/tools/smoke/test_ab_toggle.c" "$ds" -o "$O/t_$name" -lm
  if "$O/t_$name" > "$O/t_$name.out" 2>&1; then echo "[test_ab_toggle] FAIL: negative control '$name' not detected"; exit 1; fi
  echo "[test_ab_toggle] negative control '$name': detected (PASS) - $(grep -m1 '^\[FAIL\]' "$O/t_$name.out" || true)"
}
neg TBP_NOINVAL 's#if (from <= 0 \&\& to > 0) a |= RSX_AB_ACT_TBP_INVAL;   /\*TBP_INVAL\*/#(void)0;#' "" "$V/rsx_dispatch.c"
neg TBP_NORECOUNT 's#if (from <= 0 \&\& to > 0) a |= RSX_AB_ACT_TBP_RECOUNT;   /\*TBP_RECOUNT\*/#(void)0;#' "" "$V/rsx_dispatch.c"
neg PKM_NOENABLE 's#a |= RSX_AB_ACT_PKM_ENABLE;   /\*PKM_ENABLE\*/#(void)0;#' "" "$V/rsx_dispatch.c"
neg PKM_KEEPVALID 's#a |= RSX_AB_ACT_PKM_INVAL;   /\*PKM_INVAL\*/#(void)0;#' "" "$O/mut/nobump/rsx_dispatch.c"
neg CD_NODIRTY 's#a |= RSX_AB_ACT_CD_INVAL;   /\*CD_INVAL\*/#(void)0;#; s#if (to > 0) a |= RSX_AB_ACT_CD_DIRTY;   /\*CD_DIRTY\*/#(void)0;#' "" "$V/rsx_dispatch.c"
# TC_STATIC: the shipped getter body (rsx_tex_clean.h rsx_tc_mode) as the pre-2238 function static, which ignores the toggle
neg TC_STATIC 's#if (\*cell < 0) \*cell = rsx_tc_parse(getenv("LD_TEX_CLEAN"));   /\*TC_CELL\*/#static int on = -1; if (on < 0) on = *cell < 0 ? rsx_tc_parse(getenv("LD_TEX_CLEAN")) : *cell; return on;#' "" "$V/rsx_dispatch.c" rsx_tex_clean.h
neg APPLY_SKIPPED 's#if (from == to) return a;#return a;#' "" "$V/rsx_dispatch.c"
# LATE_ONEBOUND: the first version's late rule (only a skipped boundary), which kept a phase whose end present stalled past one boundary
neg LATE_ONEBOUND 's#out->late = k > s->phase + 1u || out->over_t >= s->settle_t;   /\*LATE_RULE\*/#out->late = k > s->phase + 1u;#' "" "$V/rsx_dispatch.c"
# Informational: with the real dispatcher (enable bumps pso_gen) PKM_KEEPVALID alone is NOT detected; the invalidation is the
# second guard, needed only by a dispatcher like the nobump one above.
$CCW -DSTREAMS=2000 -I"$O/mut/PKM_KEEPVALID" -I"$V" -I"$INC" "$ROOT/tools/smoke/test_ab_toggle.c" "$V/rsx_dispatch.c" -o "$O/t_keep_real" -lm
if "$O/t_keep_real" > /dev/null 2>&1; then echo "[test_ab_toggle] note: PKM_KEEPVALID with the real dispatcher passes (enable bumps pso_gen; the invalidation is defence in depth)"; fi
# Informational, the same for CD: today's dispatcher marks constants dirty whatever the mode (rsx_dsp_const_dirty is not gated) and
# every cb ring reset goes through RR_CB, so the model that matches shipped code (ungated dirty marking) passes CD_NODIRTY;
# the control is detected only by the gated-dirty model (a later patch that gates dirty marking by mode). The pixel record
# (g_ld_cd_pcb.valid = 0) and ld_cbr_invalidate parts of CD_INVAL have no dynamic test: the source check pins the executor line.
$CCW -DSTREAMS=2000 -DCD_UNGATED_ONLY -I"$O/mut/CD_NODIRTY" -I"$V" -I"$INC" "$ROOT/tools/smoke/test_ab_toggle.c" "$V/rsx_dispatch.c" -o "$O/t_cd_ungated" -lm
if "$O/t_cd_ungated" > /dev/null 2>&1; then echo "[test_ab_toggle] note: CD_NODIRTY with the shipped (ungated) dirty marking passes (the CD plan actions are defence in depth today)"; fi

# Source checks (the Windows-only files): the hook, the getters, the executor, the tag.
srccheck() {   # live_draw.c, cellGcmSys.c, rsx_dispatch.c -> exit 0 = all hold
  $PY - "$1" "$2" "$3" <<'PY'
import re, sys
ld, gcm, ds = (open(p).read() for p in sys.argv[1:4])
bad = []
def body(src, sig):
    i = src.find(sig)
    if i < 0: bad.append(f'{sig!r} not found'); return ''
    return src[i:src.index('\n}\n', i)]
def need(src, text, n, what):
    c = src.count(text)
    if c != n: bad.append(f'{what}: {text!r} found {c} times, need {n}')
HOOK = 'ld_ab_frame(g_ld_last_frame_draws);'
need(ld, HOOK, 1, 'hook')
pb = body(ld, 'static void ld_present_body(u32 buffer_id)\n{')
if HOOK not in pb: bad.append('the hook is not inside ld_present_body')
else:
    pre, tail = pb.split(HOOK, 1)
    if not pre.rstrip().endswith('g_ld_frames++;'): bad.append('the hook does not follow g_ld_frames++')
    for g in ['ld_tex_clean_on(', 'g_ld_tc_on', 'ld_tbp_mode(', 'g_ld_tbp_mode', 'ld_pkm_mode(', 'g_ld_pkm.mode', 'g_ld_cd_mode',
              'g_ld_ab_noop', 'ld_tex_hash_due', 'ld_tbp_print(', 'ld_pkm_print(', 'ld_cd_flip(', 'write_texture_srv(', 'get_pso(',
              'ld_cd_vertex(', 'ld_td_flip(']:
        if g in tail: bad.append(f'{g} read after the hook in ld_present_body')
tc = body(ld, 'static int ld_tex_clean_on(void)\n{')
if 'static' in tc.split('{', 1)[-1]: bad.append('ld_tex_clean_on caches its mode in a function static (TC_STATIC)')
if 'return rsx_tc_mode(&g_ld_tc_on);' not in tc: bad.append('ld_tex_clean_on is not rsx_tc_mode(&g_ld_tc_on) (the getter the host test runs)')
fpos = ld.find('rsx_tc_fast(ld_td_test')
dpos = ld.rfind('static int ld_tex_hash_due_body(', 0, fpos) if fpos >= 0 else -1
if dpos < 0 or ld.rfind('\n}\n', dpos, fpos) >= 0: bad.append('rsx_tc_fast is not called inside ld_tex_hash_due_body')
else:
    pre = ld[dpos:fpos]
    for g in ['ld_tex_clean_on(', 'ld_tex_hash_check(', 'ld_tex_clean_period(']:
        if g in pre: bad.append(f'{g} read before the fast paths in ld_tex_hash_due_body')
for env in ['KZ3_TEX_BLOCK_POOL', 'KZ3_CONST_DELTA', 'KZ3_AB_TOGGLE', 'KZ3_PSO_KEYMEMO']:
    need(ld, f'getenv("{env}")', 1, 'one read of each switch')
need(ld, 'getenv("LD_TEX_CLEAN")', 0, 'LD_TEX_CLEAN is read only by rsx_tc_mode (rsx_tex_clean.h)')
need(ld, 'rsx_tc_mode(', 1, 'the LD_TEX_CLEAN getter')
for t in ['ld_tex_clean_loc(', 'ld_tex_clean_limit(']:
    if t in ld: bad.append(f'{t} still used (moved to rsx_tex_clean.h)')
for t in ['if (rsx_tc_fast(ld_td_test, (const u32*)g_ld_td[location], offset, span, written) >= 0) return 1;',
          'const int d = rsx_tc_rule(ld_tex_clean_on(), ld_tex_hash_check(), ld_tex_clean_period(), (u32)n, big, location, offset,',
          'if (a & RSX_AB_ACT_TBP_RECOUNT) ld_ab_tbp_recount();',
          'rsx_tbp_recount(&g_ld_tbp, g_ld_tbp_kind, g_ld_tbp_kind, n);',
          'if (!o.first) ld_ab_end(now, o.old_phase, o.old_arm, o.late, o.over_t);',
          'if (index < MAX_TEXTURES && rsx_tbp_write_skip(ld_tbp_mode(), &g_ld_tbp_view[index], entry->tex, entry->format, entry->remap,',
          'const unsigned a = rsx_ab_plan(row, from, to);',
          'if (a & RSX_AB_ACT_TBP_INVAL) memset(g_ld_tbp_view, 0, sizeof g_ld_tbp_view);',
          'if (a & RSX_AB_ACT_PKM_INVAL) g_ld_pkm.valid = 0;',
          'if (a & RSX_AB_ACT_PKM_ENABLE) rsx_dispatch_pkm_enable(&g.rsx);',
          'if (a & RSX_AB_ACT_PKM_DISABLE) rsx_dispatch_pkm_disable();',
          'if (a & RSX_AB_ACT_CD_INVAL) { ld_cd_invalidate(&g_ld_cd); g_ld_cd_pcb.valid = 0; ld_cbr_invalidate(&g_ld_cbr); }',
          'if (a & RSX_AB_ACT_CD_DIRTY) rsx_dsp_const_dirty_all(&g.rsx);',
          'case RSX_AB_ROW_TEX_CLEAN: g_ld_tc_on = to; break;', 'case RSX_AB_ROW_TBP:       g_ld_tbp_mode = to; break;',
          'case RSX_AB_ROW_PKM:       g_ld_pkm.mode = to; break;',
          'case RSX_AB_ROW_CD:        __atomic_store_n(&g_ld_cd_mode, to, __ATOMIC_RELAXED); break;',
          'default:                   g_ld_ab_noop = to; break;',
          'ld_ab_init();   /* patch 2238',
          'if (__atomic_load_n(&g_ld_cd_mode, __ATOMIC_RELAXED) == 2) {',
          'if (__builtin_expect(g_ld_ab_noop, 0)) g_ld_ab_noop_n++;',
          '__atomic_store_n(&g_ld_ab_word, rsx_ab_word(s->phase, g_ld_ab.have0, s->arm), __ATOMIC_RELAXED);']:
    need(ld, t, 1, 'source')
fr = body(ld, 'static void ld_ab_frame(u32 frame_draws)\n{')
if not fr.split('\n')[2].strip() == 'if (!g_ld_ab.on) return;': bad.append('ld_ab_frame does not start with the off check')
need(ld, '&g_ld_ab_word', 2, 'the tag word: one store (ld_ab_frame), one load (rsx_ab_tag_next)')
if '__atomic_store_n(&g_ld_ab_word' not in fr: bad.append('the tag word is stored outside ld_ab_frame')
if 'ld_ab_init();' not in body(ld, 'int rsx_live_draw_init(void* hwnd, u32 width, u32 height,'): bad.append('ld_ab_init not in rsx_live_draw_init')
for t in ['const char* const abt = rsx_ab_tag_next ? rsx_ab_tag_next() : "";', 'other %.1fms%s\\n",', 'd[RSX_PERF_USLEEP_OTHER_T] * tk, abt);',
          'fprintf(stderr, "%s%s\\n", ln, abt);', 'void rsx_perf_snap(long long* out, long long* split_tot)']:
    need(gcm, t, 1, 'cellGcmSys.c')
need(ds, 'void rsx_dispatch_pkm_disable(void)', 1, 'rsx_dispatch.c')
if bad:
    print('\n'.join('[test_ab_toggle] source: ' + b for b in bad)); sys.exit(1)
PY
}
srccheck "$V/rsx_live_draw.c" "$V/cellGcmSys.c" "$V/rsx_dispatch.c" || { echo "[test_ab_toggle] FAIL: source check"; exit 1; }
srcneg() {   # name, old, new: the mutated rsx_live_draw.c must fail the source check
  local m="$O/mut/live_draw_$1.c"
  $PY - "$V/rsx_live_draw.c" "$m" "$2" "$3" <<'PY2'
import sys
src, dst, old, new = sys.argv[1:]
s = open(src).read()
if s.count(old) != 1: sys.exit(f"[test_ab_toggle] FAIL: source mutation anchor found {s.count(old)} times")
open(dst, 'w').write(s.replace(old, new))
PY2
  if srccheck "$m" "$V/cellGcmSys.c" "$V/rsx_dispatch.c" >/dev/null 2>&1; then echo "[test_ab_toggle] FAIL: source negative control '$1' not detected"; exit 1; fi
  echo "[test_ab_toggle] source negative control '$1': detected (PASS)"
}
srcneg getter_after_hook 'ld_ab_frame(g_ld_last_frame_draws);' 'ld_ab_frame(g_ld_last_frame_draws); if (ld_tbp_mode() > 1) (void)0;'
srcneg TC_STATIC '    return rsx_tc_mode(&g_ld_tc_on);' '    static int on = -1;
    if (on < 0) on = rsx_tc_parse(getenv("LD_TEX_CLEAN"));
    return on + 0 * g_ld_tc_on;'
srcneg getter_before_fast '    if (rsx_tc_fast(ld_td_test,' '    (void)ld_tex_hash_check();
    if (rsx_tc_fast(ld_td_test,'
srcneg no_tbp_recount 'if (a & RSX_AB_ACT_TBP_RECOUNT) ld_ab_tbp_recount();' '(void)a;'
srcneg no_tbp_inval 'if (a & RSX_AB_ACT_TBP_INVAL) memset(g_ld_tbp_view, 0, sizeof g_ld_tbp_view);' '(void)a;'
srcneg hook_before_frames '    g_ld_frames++;
    ld_ab_frame(g_ld_last_frame_draws);' '    ld_ab_frame(g_ld_last_frame_draws);
    g_ld_frames++;'
echo "[test_ab_toggle] source checks + source negative controls: PASS"
echo "[test_ab_toggle] PASS"
