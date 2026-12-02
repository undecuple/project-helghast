/* Host test for KZ3 patch 2217 part D (switches read once): runs the real ld_cfg_init, extracted from rsx_live_draw.c by
 * test_o5_motion.sh into o5_cfg_extract.h, under several environments and compares every g_ld_cfg field with an oracle that
 * re-implements the pre-2217 lazy parse of each switch (the "static x = -1" guards at the old read sites, copied by hand from
 * the 2216 tree). Defaults matter most: a zero where the old code gave 1 (LD_DEPTH_CLIP, LD_SRGB_OUT, RSX_NO_TEX_REFRESH) or -1
 * (LD_SKIP_SAMPLING) changes what is drawn. "--fields" prints the field names this table checks, so the shell can require that
 * it covers every field ld_cfg_init assigns. No game data, no GPU. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint32_t u32;
typedef uint64_t u64;
typedef long LONG;
#define InterlockedCompareExchange(p, x, c) __sync_val_compare_and_swap((p), (c), (x))
#define YieldProcessor() ((void)0)
#define MemoryBarrier() __sync_synchronize()
#define _strtoui64 strtoull
#include "o5_cfg_extract.h"

enum kind { PRESENT, ABSENT, ZERO_OFF, ONE_ON, NONZERO, HEXKEY, HEX64, SKIPSMP, ATOL, HEX32, STR };
enum type { T_INT, T_U64, T_I64, T_LONG, T_U32, T_STR };
struct row { const char* field; const char* env; enum kind k; enum type t; size_t off; };
#define R(f, e, k, t) { #f, e, k, t, offsetof(struct ld_cfg, f) }
static const struct row rows[] = {
    R(no_depth, "LD_NO_DEPTH", PRESENT, T_INT),            /* decode_render_state: getenv ? 1 : 0 */
    R(depth_clip, "LD_DEPTH_CLIP", ZERO_OFF, T_INT),       /* (e && e[0]=='0') ? 0 : 1 */
    R(no_zalias, "LD_NO_ZALIAS", PRESENT, T_INT),
    R(no_zeta_argb_prefer, "LD_NO_ZETA_ARGB_PREFER", PRESENT, T_INT),
    R(tex_refresh, "RSX_NO_TEX_REFRESH", ABSENT, T_INT),  /* getenv ? 0 : 1 */
    R(tex_race, "LD_TEX_RACE", PRESENT, T_INT),
    R(fbdbg, "LD_FBDBG", PRESENT, T_INT),
    R(sf_log, "RSX_TEX_SAMEF_LOG", NONZERO, T_INT),        /* e && *e && *e != '0' */
    R(pso_all_units, "LD_PSO_ALL_UNITS", ONE_ON, T_INT),   /* (e && e[0]=='1') ? 1 : 0 */
    R(ctrl_auto, "RSX_FP_CTRL_AUTO", PRESENT, T_INT),
    R(no_gamma, "LD_NO_GAMMA", PRESENT, T_INT),
    R(gamma_no_surf, "LD_GAMMA_NO_SURF", PRESENT, T_INT),
    R(gamma_log, "LD_GAMMA_LOG", PRESENT, T_INT),
    R(srgb_out, "LD_SRGB_OUT", ZERO_OFF, T_INT),
    R(force_green, "LD_FORCE_GREEN", PRESENT, T_INT),
    R(force_green_key, "LD_FORCE_GREEN", HEXKEY, T_U64),   /* e ? strtoull(e,0,16) : 0; 1 -> 0 */
    R(force_col0, "LD_FORCE_COL0", PRESENT, T_INT),
    R(force_col0_key, "LD_FORCE_COL0", HEXKEY, T_U64),
    R(hlsl_dump, "LD_HLSL_DUMP", STR, T_STR),
    R(skip_sampling, "LD_SKIP_SAMPLING", SKIPSMP, T_I64), /* e ? (int64_t)strtoul(e,0,16) : -1 */
    R(trace_pso, "LD_TRACE_PSO", HEX64, T_U64),
    R(trace_pso_from, "LD_TRACE_PSO_FROM", ATOL, T_LONG),
    R(force_va, "LD_FORCE_VA", PRESENT, T_INT),
    R(skip_pso, "LD_SKIP_PSO", HEX64, T_U64),
    R(no_zself_snap, "LD_NO_ZSELF_SNAP", PRESENT, T_INT),
    R(units, "LD_UNITS", PRESENT, T_INT),
    R(ps1_buf0, "LD_PS1_BUF0", PRESENT, T_INT),
    R(no_zeta_prefer, "LD_NO_ZETA_PREFER", PRESENT, T_INT),
    R(no_self_exact, "LD_NO_SELF_EXACT", PRESENT, T_INT),
    R(uvdbg, "LD_UVDBG", PRESENT, T_INT),
    R(alias_dbg, "LD_ALIAS_DBG", PRESENT, T_INT),         /* getenv != NULL */
    R(rs_log, "LD_RS_LOG", PRESENT, T_INT),
    R(rs_log_want, "LD_RS_LOG", HEX32, T_U32),            /* e ? (u32)strtoul(e,NULL,16) : 0 */
    R(h169_skip256, "KZ3_H169_SKIP256", ONE_ON, T_INT),
    R(zprobe, "LD_ZPROBE", PRESENT, T_INT),               /* draw-site zp_on: getenv != NULL */
    R(vertex_state_trace, "RSX_VERTEX_STATE_TRACE", PRESENT, T_INT),
};
#define NROWS (sizeof rows / sizeof rows[0])

static long long oracle(const struct row* r, const char* e)
{
    switch (r->k) {
    case PRESENT: return e ? 1 : 0;
    case ABSENT: return e ? 0 : 1;
    case ZERO_OFF: return (e && e[0] == '0') ? 0 : 1;
    case ONE_ON: return (e && e[0] == '1') ? 1 : 0;
    case NONZERO: return e && *e && *e != '0';
    case HEXKEY: { u64 k = e ? strtoull(e, 0, 16) : 0; return (long long)(k == 1 ? 0 : k); }
    case HEX64: return (long long)(e ? strtoull(e, 0, 16) : 0);
    case SKIPSMP: return e ? (int64_t)strtoul(e, 0, 16) : -1;
    case ATOL: return e ? atol(e) : 0;
    case HEX32: return e ? (u32)strtoul(e, NULL, 16) : 0;
    case STR: return 0;
    }
    return 0;
}
static long long got(const struct row* r)
{
    const char* p = (const char*)&g_ld_cfg + r->off;
    switch (r->t) {
    case T_INT: return *(const int*)p;
    case T_U64: return (long long)*(const u64*)p;
    case T_I64: return *(const int64_t*)p;
    case T_LONG: return *(const long*)p;
    case T_U32: return *(const u32*)p;
    case T_STR: return 0;
    }
    return 0;
}

int main(int argc, char** argv)
{
    if (argc > 1 && !strcmp(argv[1], "--fields")) {
        for (size_t i = 0; i < NROWS; i++) printf("%s\n", rows[i].field);
        return 0;
    }
    /* NULL = every switch unset; then the same value in all of them. */
    static const char* const vals[] = { NULL, "", "0", "1", "01", "2", "1f", "abc", "-1", "0x30" };
    int bad = 0;
    for (size_t vi = 0; vi < sizeof vals / sizeof vals[0]; vi++) {
        const char* v = vals[vi];
        for (size_t i = 0; i < NROWS; i++) {
            if (v) setenv(rows[i].env, v, 1); else unsetenv(rows[i].env);
        }
        memset((void*)&g_ld_cfg, 0, sizeof g_ld_cfg);
        g_ld_cfg_once = 0;
        ld_cfg_init();
        if (!g_ld_cfg.ready) { printf("FAIL: ready not set (env=%s)\n", v ? v : "<unset>"); bad++; }
        for (size_t i = 0; i < NROWS; i++) {
            const struct row* r = &rows[i];
            const char* e = getenv(r->env);
            if (r->k == STR) {
                const char* s = *(const char* const*)((const char*)&g_ld_cfg + r->off);
                if ((s == NULL) != (e == NULL) || (s && strcmp(s, e))) {
                    printf("FAIL: %s (%s=%s) string differs\n", r->field, r->env, v ? v : "<unset>");
                    bad++;
                }
                continue;
            }
            const long long want = oracle(r, e), have = got(r);
            if (want != have) {
                printf("FAIL: %s (%s=%s): got %lld, pre-2217 parse gives %lld\n", r->field, r->env, v ? v : "<unset>",
                       have, want);
                bad++;
            }
        }
        /* a second call is a no-op (once guard) and keeps the values */
        const struct ld_cfg snap = g_ld_cfg;
        for (size_t i = 0; i < NROWS; i++) setenv(rows[i].env, "7", 1);
        ld_cfg_init();
        if (memcmp((const void*)&snap, (const void*)&g_ld_cfg, sizeof snap)) {
            printf("FAIL: second ld_cfg_init call re-read the switches (env=%s)\n", v ? v : "<unset>");
            bad++;
        }
    }
    if (bad) { printf("[test_o5_motion_cfg] FAIL (%d)\n", bad); return 1; }
    printf("[test_o5_motion_cfg] %zu fields x %zu environments match the pre-2217 parse: PASS\n", NROWS,
           sizeof vals / sizeof vals[0]);
    return 0;
}
