/* Host test for KZ3 patch 2238 (KZ3_AB_TOGGLE, rsx_ab_toggle.h): built by test_ab_toggle.sh against the patched toolkit's
 * rsx_ab_toggle.h, rsx_tex_clean.h, rsx_tex_block.h, rsx_const_delta.h, rsx_pso_keymemo.h and the real rsx_dispatch.c.
 * No game data, no GPU.
 *   1. parser: accepted forms and every refusal (VAL=2, the run's own value, period out of range, unknown or refused VAR,
 *      KZ3_TEX_GEN_SKIP / LD_TEX_HASH_CHECK / LD_TEX_HASH_BIG=0 for LD_TEX_CLEAN, own mode 2, a YZ_PERF_PROFILE build);
 *   2. schedule: grid phases, arm parity, ':B', late = a skipped boundary or an overrun of the settle part or more (a stall
 *      across one boundary), the settle part; a random-clock replay;
 *   3. the [perf] tag, the arm check and the frame-time list format;
 *   4. random write streams with random mode switches, each switch executing rsx_ab_plan as rsx_live_draw.c ld_ab_apply does:
 *      TBP  the descriptor a slot holds always equals the inputs of the last write requested for it; with mode 1 the kind
 *           bookkeeping (rsx_tbp_recount at 0->1, then texture_srv_slot_new's counters-only updates, modelled) equals the
 *           slots' true kinds and never wraps;
 *      PKM  every memo hit's key equals the full key (real rsx_dispatch.c pso_gen counting);
 *      CD   the slot a draw points at holds the current constants over the used set and the current tail, with random ring
 *           resets, with dirty marking always on and with dirty marking gated by the mode (a later patch might do that);
 *      TC   the shipped getter (rsx_tc_mode on a file-scope cell) returns the arm the toggle set; a tracked write is never
 *           skipped; no texture stays stale longer than max(P, N) frames; every decision equals rsx_tc_decide under that
 *           arm; the clean rule skips only where the mode allows it;
 *      NOOP toggling the no-op row leaves the TC decision stream bit-identical.
 * Exit 0 = PASS. Negative controls (test_ab_toggle.sh) mutate the shipped headers and must FAIL:
 *   TBP_NOINVAL, TBP_NORECOUNT, PKM_NOENABLE, PKM_KEEPVALID (with a dispatcher whose enable does not bump), CD_NODIRTY
 *   (detected by the gated-dirty model only, see the .sh), TC_STATIC (rsx_tex_clean.h getter), APPLY_SKIPPED,
 *   LATE_ONEBOUND (the old late rule). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rsx_ab_toggle.h"
#include "rsx_tex_clean.h"
#include "rsx_tex_block.h"
#include "rsx_const_delta.h"
#include "rsx_dispatch.h"
#include "rsx_pso_keymemo.h"

static int fails;
static const char* g_where = "";
#define CHECK(c) do { if (!(c)) { if (fails < 20) printf("[FAIL] %s line %d: %s\n", g_where, __LINE__, #c); fails++; } } while (0)

static uint64_t g_rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return (uint32_t)(g_rng >> 11); }
static uint32_t rn(uint32_t n) { return rnd() % n; }

#ifndef STREAMS
#define STREAMS 10000
#endif

/* ---- 1. parser ---------------------------------------------------------------------------------------------------- */
static rsx_ab_env env_default(void)
{
    rsx_ab_env e;
    memset(&e, 0, sizeof e);
    e.own[RSX_AB_ROW_TEX_CLEAN] = 1;
    e.hash_big = 65536u;
    return e;
}
static int parse(const char* s, const rsx_ab_env* e, rsx_ab_cfg* c, char* why)
{
    return rsx_ab_parse(s, e, c, why, 256);
}
static void t_parser(void)
{
    g_where = "parser";
    rsx_ab_env e = env_default();
    rsx_ab_cfg c;
    char why[256];
    CHECK(parse("KZ3_PSO_KEYMEMO=1:6", &e, &c, why) && c.row == RSX_AB_ROW_PKM && c.val == 1 && c.own == 0 && c.period_s == 6.0 && !c.start_b);
    CHECK(parse("KZ3_PSO_KEYMEMO=1:6:B", &e, &c, why) && c.start_b == 1);
    CHECK(parse("LD_TEX_CLEAN=0:10", &e, &c, why) && c.row == RSX_AB_ROW_TEX_CLEAN && c.val == 0 && c.own == 1);
    CHECK(parse("LD_TEX_CLEAN=2:12.5", &e, &c, why) && c.val == 2 && c.period_s == 12.5);
    CHECK(parse("KZ3_TEX_BLOCK_POOL=1:3", &e, &c, why) && c.row == RSX_AB_ROW_TBP);
    CHECK(parse("KZ3_CONST_DELTA=1:600", &e, &c, why) && c.row == RSX_AB_ROW_CD);
    CHECK(parse("KZ3_AB_NOOP=1:6", &e, &c, why) && c.row == RSX_AB_ROW_NOOP);
    static const char* const bad[] = {
        "", "KZ3_PSO_KEYMEMO", "=1:6", "KZ3_PSO_KEYMEMO=2:6", "KZ3_CONST_DELTA=2:6", "KZ3_TEX_BLOCK_POOL=2:6", "LD_TEX_CLEAN=1:6",
        "KZ3_AB_NOOP=0:6", "KZ3_AB_NOOP=1:2.9", "KZ3_AB_NOOP=1:0", "KZ3_AB_NOOP=1:-6", "KZ3_AB_NOOP=1:600.5", "KZ3_AB_NOOP=1:x",
        "KZ3_AB_NOOP=1", "KZ3_AB_NOOP=1:", "KZ3_AB_NOOP=10:6", "KZ3_AB_NOOP=1:6:C", "KZ3_AB_NOOP=1:6:B:B", "KZ3_AB_NOOP=1:6x",
        "FOO=1:6", "KZ3_PSO_KEYMEMOX=1:6", "LD_WB_DEFER=1:6", "LD_WB_DEFER_4097=1:6", "LD_SMP_RING_NODRAIN=1:6", "KZ3_SMP_KEYED=1:6",
        "KZ3_OQ_SPLIT=1:6", "KZ3_FRAME_CLOCK=1:6",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        const int ok = parse(bad[i], &e, &c, why);
        if (ok) printf("[FAIL] parser accepted '%s'\n", bad[i]);
        CHECK(!ok && why[0] && c.row == -1);
    }
    CHECK(!parse("LD_TEX_CLEAN=1:6", &e, &c, why) && strstr(why, "KZ3_AB_NOOP"));
    CHECK(!parse("LD_WB_DEFER_4097=1:6", &e, &c, why) && strstr(why, "cannot be switched"));
    rsx_ab_env t = e; t.tgs = 1;
    CHECK(!parse("LD_TEX_CLEAN=0:6", &t, &c, why) && strstr(why, "KZ3_TEX_GEN_SKIP"));
    CHECK(parse("KZ3_PSO_KEYMEMO=1:6", &t, &c, why));   /* TGS refuses only the LD_TEX_CLEAN row */
    t = e; t.hash_check = 1;
    CHECK(!parse("LD_TEX_CLEAN=2:6", &t, &c, why) && strstr(why, "LD_TEX_HASH_CHECK"));
    t = e; t.hash_big = 0;
    CHECK(!parse("LD_TEX_CLEAN=0:6", &t, &c, why) && strstr(why, "LD_TEX_HASH_BIG"));
    t = e; t.own[RSX_AB_ROW_TBP] = 2;
    CHECK(!parse("KZ3_TEX_BLOCK_POOL=1:6", &t, &c, why));
    t = e; t.own[RSX_AB_ROW_CD] = 2;
    CHECK(!parse("KZ3_CONST_DELTA=1:6", &t, &c, why));
    t = e; t.own[RSX_AB_ROW_PKM] = 2;
    CHECK(!parse("KZ3_PSO_KEYMEMO=1:6", &t, &c, why));
    t = e; t.perf_profile = 1;
    CHECK(!parse("KZ3_PSO_KEYMEMO=1:6", &t, &c, why) && strstr(why, "YZ_PERF_PROFILE"));
    t = e; t.own[RSX_AB_ROW_PKM] = 1;   /* a run with the memo on: B = off is not allowed (VAL 1 only), A = on */
    CHECK(!parse("KZ3_PSO_KEYMEMO=1:6", &t, &c, why));
    t = e; t.own[RSX_AB_ROW_TEX_CLEAN] = 0;
    CHECK(parse("LD_TEX_CLEAN=2:6", &t, &c, why) && c.own == 0);
}

/* ---- 2. schedule -------------------------------------------------------------------------------------------------- */
static void t_sched(void)
{
    g_where = "sched";
    rsx_ab_sched s;
    rsx_ab_step_out o;
    rsx_ab_sched_init(&s, 1000, 6.0, 0);
    CHECK(rsx_ab_step(&s, 100, &o) && o.first && o.new_phase == 0 && o.new_arm == 0);
    CHECK(!rsx_ab_settled(&s, 2099) && rsx_ab_settled(&s, 2100));
    CHECK(!rsx_ab_step(&s, 6099, &o));
    CHECK(rsx_ab_step(&s, 6100, &o) && !o.first && o.old_phase == 0 && o.new_phase == 1 && o.old_arm == 0 && o.new_arm == 1 && !o.late);
    CHECK(!rsx_ab_settled(&s, 8099) && rsx_ab_settled(&s, 8100));
    CHECK(rsx_ab_step(&s, 12200, &o) && o.new_phase == 2 && o.new_arm == 0 && !o.late && o.over_t == 100);
    /* a stall across one boundary only (boundary 18100, settle 2000): 2900 past it, still phase 3 -> late */
    CHECK(rsx_ab_step(&s, 21000, &o) && o.old_phase == 2 && o.new_phase == 3 && o.late && o.over_t == 2900);
    rsx_ab_sched t1 = s; rsx_ab_step_out o1;
    CHECK(rsx_ab_step(&t1, 24100 + 1999, &o1) && o1.new_phase == 4 && !o1.late);   /* overrun just under the settle part */
    t1 = s;
    CHECK(rsx_ab_step(&t1, 24100 + 2000, &o1) && o1.new_phase == 4 && o1.late);    /* exactly the settle part */
    CHECK(rsx_ab_step(&s, 30500, &o) && o.old_phase == 3 && o.new_phase == 5 && o.new_arm == 1 && o.late);   /* a load */
    CHECK(!rsx_ab_step(&s, 36099, &o));
    CHECK(rsx_ab_step(&s, 36100, &o) && o.new_phase == 6 && o.new_arm == 0 && !o.late);   /* back on the grid */
    rsx_ab_sched_init(&s, 1000, 3.0, 1);
    CHECK(rsx_ab_step(&s, 0, &o) && o.first && o.new_arm == 1);
    CHECK(rsx_ab_step(&s, 3000, &o) && o.new_arm == 0);
    /* random clock: after every step the phase is the grid phase, the arm its parity, late iff a phase was skipped or the
     * present overran its boundary by the settle part or more */
    unsigned long long lates = 0, onebound_lates = 0;
    for (int run = 0; run < 2000; run++) {
        const double per = 3.0 + rn(20);
        const int sb = (int)rn(2);
        rsx_ab_sched_init(&s, 10000, per, sb);
        long long now = rn(100000), t0 = now;
        rsx_ab_step(&s, now, &o);
        uint32_t phase = 0;
        for (int k = 0; k < 400; k++) {
            now += (rn(50) == 0) ? rn(400000) : 1 + rn(1000);
            const uint32_t grid = (uint32_t)((now - t0) / s.period_t);
            const int st = rsx_ab_step(&s, now, &o);
            CHECK(st == (grid != phase));
            if (st) {
                const long long over = now - (t0 + (long long)(phase + 1u) * s.period_t);
                CHECK(o.old_phase == phase && o.new_phase == grid && o.over_t == over &&
                      o.late == (grid > phase + 1 || over >= s.settle_t));
                lates += o.late; onebound_lates += o.late && grid == phase + 1;
                phase = grid;
            }
            CHECK(s.phase == grid && s.arm == ((int)(grid & 1u) ^ sb));
        }
    }
    CHECK(lates > 0 && onebound_lates > 0);
}

/* ---- 3. tag, arm check, frame times -------------------------------------------------------------------------------- */
static void t_tag(void)
{
    g_where = "tag";
    char b[48];
    CHECK(!strcmp(rsx_ab_tag_fmt(0, 0, b, sizeof b), ""));   /* toggle off: [perf] unchanged */
    const uint64_t a3 = rsx_ab_word(3, 1, 0), b4 = rsx_ab_word(4, 1, 1), b4u = rsx_ab_word(4, 0, 1);
    CHECK(!strcmp(rsx_ab_tag_fmt(a3, a3, b, sizeof b), " ab=A abp=3"));
    CHECK(!strcmp(rsx_ab_tag_fmt(b4, b4, b, sizeof b), " ab=B abp=4"));
    CHECK(!strcmp(rsx_ab_tag_fmt(a3, b4u, b, sizeof b), " ab=X"));   /* the second straddles a switch */
    CHECK(!strcmp(rsx_ab_tag_fmt(b4u, b4u, b, sizeof b), " ab=X"));  /* inside the settle part */
    CHECK(!strcmp(rsx_ab_tag_fmt(b4u, b4, b, sizeof b), " ab=X"));   /* the settle part ended inside the second */
    CHECK(!strcmp(rsx_ab_tag_fmt(0, a3, b, sizeof b), " ab=X"));     /* the first second */

    g_where = "armok";
    double u[RSX_AB_U_N];
    memset(u, 0, sizeof u);
    CHECK(!rsx_ab_arm_ok(RSX_AB_ROW_NOOP, 0, u, 0));   /* no draws: not checkable */
    CHECK(rsx_ab_arm_ok(RSX_AB_ROW_NOOP, 0, u, 10) && !rsx_ab_arm_ok(RSX_AB_ROW_NOOP, 1, u, 10));
    u[RSX_AB_U_NOOP_ON] = 5; CHECK(rsx_ab_arm_ok(RSX_AB_ROW_NOOP, 1, u, 10) && !rsx_ab_arm_ok(RSX_AB_ROW_NOOP, 0, u, 10));
    memset(u, 0, sizeof u); u[RSX_AB_U_TBP_SKIP] = 254;
    CHECK(rsx_ab_arm_ok(RSX_AB_ROW_TBP, 1, u, 10) && !rsx_ab_arm_ok(RSX_AB_ROW_TBP, 0, u, 10));
    memset(u, 0, sizeof u); u[RSX_AB_U_PKM_CALLS] = 100;
    CHECK(rsx_ab_arm_ok(RSX_AB_ROW_PKM, 1, u, 10) && !rsx_ab_arm_ok(RSX_AB_ROW_PKM, 0, u, 10));
    memset(u, 0, sizeof u); u[RSX_AB_U_CD_DRAWS] = 100;
    CHECK(rsx_ab_arm_ok(RSX_AB_ROW_CD, 1, u, 10) && !rsx_ab_arm_ok(RSX_AB_ROW_CD, 0, u, 10));
    memset(u, 0, sizeof u); u[RSX_AB_U_TC_SKIP] = 50;
    CHECK(rsx_ab_arm_ok(RSX_AB_ROW_TEX_CLEAN, 1, u, 10) && !rsx_ab_arm_ok(RSX_AB_ROW_TEX_CLEAN, 0, u, 10) &&
          !rsx_ab_arm_ok(RSX_AB_ROW_TEX_CLEAN, 2, u, 10));
    u[RSX_AB_U_TC_SKIP0] = 5;
    CHECK(rsx_ab_arm_ok(RSX_AB_ROW_TEX_CLEAN, 2, u, 10) && !rsx_ab_arm_ok(RSX_AB_ROW_TEX_CLEAN, 1, u, 10));
    memset(u, 0, sizeof u);
    CHECK(rsx_ab_arm_ok(RSX_AB_ROW_TEX_CLEAN, 0, u, 10));

    g_where = "ft";
    static rsx_ab_ft f;
    char line[256];
    rsx_ab_ft_reset(&f);
    rsx_ab_ft_fmt(&f, line, sizeof line); CHECK(!strcmp(line, ";"));
    rsx_ab_ft_add(&f, 41.66, 0); rsx_ab_ft_add(&f, 40.0, 0); rsx_ab_ft_add(&f, 33.35, 1); rsx_ab_ft_add(&f, 50.0, 1);
    rsx_ab_ft_fmt(&f, line, sizeof line); CHECK(!strcmp(line, "417,400;334,500"));
    rsx_ab_ft_reset(&f); rsx_ab_ft_add(&f, 20.0, 1); rsx_ab_ft_add(&f, 21.0, 1);
    rsx_ab_ft_fmt(&f, line, sizeof line); CHECK(!strcmp(line, ";200,210"));
    rsx_ab_ft_reset(&f); rsx_ab_ft_add(&f, 20.0, 0);
    rsx_ab_ft_fmt(&f, line, sizeof line); CHECK(!strcmp(line, "200;"));
    rsx_ab_ft_reset(&f);
    for (uint32_t i = 0; i < RSX_AB_FT_CAP + 5; i++) rsx_ab_ft_add(&f, 16.0, 1);
    CHECK(f.n == RSX_AB_FT_CAP && f.dropped == 5);
}

/* The plan executor of every model: the actions a row may need, nothing else (an action of another row = a plan bug). */
static unsigned plan_of(int row, int from, int to, unsigned allowed)
{
    const unsigned a = rsx_ab_plan(row, from, to);
    CHECK((a & ~allowed) == 0);
    return a;
}

/* ---- 4a. KZ3_TEX_BLOCK_POOL ------------------------------------------------------------------------------------------ */
typedef struct { const void* tex; uint32_t f, r, c, d, a; } tbp_in;
static void t_tbp(void)
{
    g_where = "tbp";
    static const char texes[3] = { 0 };
    enum { NS = 6 };
    unsigned long long skips = 0, switches = 0, recycles = 0;
    for (int st = 0; st < STREAMS; st++) {
        rsx_tbp_view view[NS];
        tbp_in actual[NS], want[NS];
        memset(view, 0, sizeof view); memset(actual, 0, sizeof actual); memset(want, 0, sizeof want);
        /* the cache slots (g.textures: kind of the entry each holds) and mode 1's bookkeeping (g_ld_tbp_kind, g_ld_tbp.n) */
        uint8_t truth[NS], kind[NS];
        rsx_tbp pool;
        memset(truth, 0, sizeof truth); memset(kind, 0, sizeof kind); memset(&pool, 0, sizeof pool);
        uint32_t n_slots = 0;
        int mode = 0;   /* the run's own value (default off) */
        for (int op = 0; op < 120; op++) {
            if (rn(8) == 0) {   /* a switch between walker passes */
                const int to = mode ? 0 : 1;
                const unsigned a = plan_of(RSX_AB_ROW_TBP, mode, to, RSX_AB_ACT_SET_MODE | RSX_AB_ACT_TBP_INVAL | RSX_AB_ACT_TBP_RECOUNT);
                if (a & RSX_AB_ACT_TBP_INVAL) memset(view, 0, sizeof view);
                if (a & RSX_AB_ACT_TBP_RECOUNT) rsx_tbp_recount(&pool, kind, truth, n_slots);   /* as ld_ab_tbp_recount */
                if (a & RSX_AB_ACT_SET_MODE) mode = to;
                switches++;
                continue;
            }
            if (rn(4) == 0) {   /* texture_srv_slot_new: a new entry in a free slot or a recycled one (kind bookkeeping, mode 1) */
                const uint8_t k = (uint8_t)(rn(2) ? RSX_TBP_BLK : RSX_TBP_GEN);
                if (n_slots < NS) {
                    const uint32_t i = n_slots++;
                    if (mode) { kind[i] = k; pool.n[k]++; }
                    truth[i] = k;
                } else {
                    const uint32_t i = rn(NS);
                    if (mode) {
                        const int old = kind[i];
                        CHECK(pool.n[old] > 0);   /* uint32_t: 0 - 1 wraps ([tex-block] general=4294967295) */
                        pool.n[old]--; pool.n[k]++; kind[i] = k;
                        recycles++;
                    }
                    truth[i] = k;
                }
                if (mode) {
                    uint32_t cnt[2] = { 0, 0 };
                    for (uint32_t i = 0; i < n_slots; i++) { CHECK(kind[i] == truth[i]); cnt[truth[i]]++; }
                    CHECK(pool.n[0] == cnt[0] && pool.n[1] == cnt[1]);
                }
                continue;
            }
            const uint32_t s = rn(NS);
            tbp_in in = { &texes[rn(3)], rn(2), rn(2), 0, 2, rn(2) };
            const int skip = rsx_tbp_write_skip(mode, &view[s], in.tex, in.f, in.r, in.c, in.d, in.a);
            if (!skip) actual[s] = in;   /* CreateShaderResourceView */
            else skips++;
            want[s] = in;
            CHECK(!memcmp(&actual[s], &want[s], sizeof want[s]));
            if (mode == 0) CHECK(!skip);
        }
    }
    CHECK(skips > 0 && switches > 0 && recycles > 0);
    printf("[test_ab_toggle] TBP: %d streams, %llu switches, %llu skipped writes, descriptors exact; %llu mode-1 recycles, kind counts"
           " exact\n", STREAMS, switches, skips, recycles);
}

/* ---- 4b. KZ3_PSO_KEYMEMO (real rsx_dispatch.c) ----------------------------------------------------------------------- */
static uint32_t g_keyregs[8], g_quietregs[2] = { 0x1680u, 0x1A00u };
static uint64_t fnv(const void* p, size_t n, uint64_t h)
{
    const uint8_t* b = (const uint8_t*)p;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; }
    return h;
}
static uint64_t pkm_key(const rsx_dispatch* d)
{
    uint64_t h = 1469598103934665603ull;
    for (int k = 0; k < 8; k++) {
        const uint32_t idx = g_keyregs[k] >> 2, v[2] = { d->regs[idx], d->seen[idx] != 0 };
        h = fnv(v, sizeof v, h);
    }
    return fnv(d->vp, sizeof d->vp, h);
}
static void t_pkm(void)
{
    g_where = "pkm";
    int nk = 0;
    for (uint32_t m = 0x0300u; m < 0x0400u && nk < 8; m += 4) if (!rsx_pkm_is_quiet(m)) g_keyregs[nk++] = m;
    CHECK(nk == 8);
    for (int q = 0; q < 2; q++) CHECK(rsx_pkm_is_quiet(g_quietregs[q]));
    static rsx_dispatch d;
    unsigned long long hits = 0, switches = 0;
    for (int st = 0; st < STREAMS; st++) {
        rsx_dispatch_init(&d, NULL);
        rsx_dispatch_pkm_disable();   /* the run's own value: off */
        int mode = 0;
        struct { int valid; uint32_t gen; uint64_t key; } memo = { 0, 0, 0 };
        for (int op = 0; op < 160; op++) {
            const uint32_t r = rn(16);
            if (r == 0) {
                const int to = mode ? 0 : 1;
                const unsigned a = plan_of(RSX_AB_ROW_PKM, mode, to, RSX_AB_ACT_SET_MODE | RSX_AB_ACT_PKM_INVAL |
                                           RSX_AB_ACT_PKM_ENABLE | RSX_AB_ACT_PKM_DISABLE);
                if (a & RSX_AB_ACT_PKM_INVAL) memo.valid = 0;
                if (a & RSX_AB_ACT_PKM_ENABLE) rsx_dispatch_pkm_enable(&d);
                if (a & RSX_AB_ACT_PKM_DISABLE) rsx_dispatch_pkm_disable();
                if (a & RSX_AB_ACT_SET_MODE) mode = to;
                switches++;
            } else if (r < 6) rsx_dispatch_method(&d, g_keyregs[rn(8)], rn(3));          /* key register (same value often) */
            else if (r < 8) rsx_dispatch_method(&d, g_quietregs[rn(2)], rnd());       /* quiet register */
            else if (r < 9) rsx_dispatch_method(&d, 0x0B80u + 4u * rn(4), rn(2));     /* transform program word */
            else if (mode > 0) {   /* a draw with the memo on (get_pso) */
                const uint64_t k = pkm_key(&d);
                if (memo.valid && memo.gen == d.pso_gen) { hits++; CHECK(memo.key == k); }
                else { memo.valid = 1; memo.gen = d.pso_gen; memo.key = k; }
            }
        }
    }
    CHECK(hits > 0 && switches > 0);
    printf("[test_ab_toggle] PKM: %d streams, %llu switches, %llu memo hits, every hit's key exact\n", STREAMS, switches, hits);
}

/* ---- 4c. KZ3_CONST_DELTA ------------------------------------------------------------------------------------------- */
#define CD_BLOCK (((512u * 16u + LD_CD_TAIL) + 255u) & ~255u)
#define CD_RING_BLOCKS 12u
static void t_cd_run(int gated)
{
    g_where = gated ? "cd(gated dirty)" : "cd";
    static uint8_t ring[CD_BLOCK * CD_RING_BLOCKS];
    static uint32_t C[512][4];
    uint64_t sets[4][LD_CD_WORDS];
    for (int k = 0; k < 4; k++) {   /* used sets: 1-3 runs of slots */
        ld_cd_clear(sets[k]);
        for (int r = 0; r < 1 + (int)rn(3); r++) {
            const uint32_t lo = rn(500), n = 1 + rn(12);
            for (uint32_t s = lo; s < lo + n && s < 512; s++) sets[k][s >> 6] |= 1ull << (s & 63);
        }
    }
    unsigned long long reuse = 0, draws = 0, switches = 0;
    for (int st = 0; st < STREAMS; st++) {
        ld_cd cd; ld_cd_invalidate(&cd);
        uint64_t dirty[LD_CD_WORDS]; ld_cd_set_all(dirty);   /* rsx_dispatch_init */
        memset(ring, 0xCD, sizeof ring); memset(C, 0, sizeof C);
        uint8_t xf[LD_CD_TAIL]; memset(xf, 0, sizeof xf);
        uint32_t cb_used = 0;
        int mode = 0;
        for (int op = 0; op < 100; op++) {
            const uint32_t r = rn(20);
            if (r == 0) {
                const int to = mode ? 0 : 1;
                const unsigned a = plan_of(RSX_AB_ROW_CD, mode, to, RSX_AB_ACT_SET_MODE | RSX_AB_ACT_CD_INVAL | RSX_AB_ACT_CD_DIRTY);
                if (a & RSX_AB_ACT_CD_INVAL) ld_cd_invalidate(&cd);
                if (a & RSX_AB_ACT_CD_DIRTY) ld_cd_set_all(dirty);
                if (a & RSX_AB_ACT_SET_MODE) mode = to;
                switches++;
            } else if (r < 8) {   /* a transform constant store */
                const uint32_t s = rn(4) ? rn(512) : 0;
                const uint32_t v = rn(3);
                if (C[s][0] != v) {
                    C[s][0] = v;
                    if (!gated || mode > 0) dirty[s >> 6] |= 1ull << (s & 63);
                }
            } else if (r < 9) {
                xf[rn(LD_CD_TAIL)] = (uint8_t)rn(2);
            } else {   /* a draw */
                if (cb_used + CD_BLOCK > sizeof ring) { cb_used = 0; ld_cd_invalidate(&cd); }   /* RR_CB */
                const int known = rn(5) != 0;
                static const uint64_t all[LD_CD_WORDS] = { ~0ull, ~0ull, ~0ull, ~0ull, ~0ull, ~0ull, ~0ull, ~0ull };
                const uint64_t* used = known ? sets[rn(4)] : all;
                uint32_t slot;
                draws++;
                if (mode > 0 && known && ld_cd_can_reuse(&cd, 1u, cb_used, CD_BLOCK, used, dirty, xf)) { slot = cd.off; reuse++; }
                else if (mode > 0) {
                    uint64_t written[LD_CD_WORDS];
                    if (known) ld_cd_fill(ring + cb_used, C, used, LD_CD_GAP, xf, written);
                    else { memcpy(ring + cb_used, C, sizeof C); memcpy(ring + cb_used + 512u * 16u, xf, LD_CD_TAIL); ld_cd_set_all(written); }
                    ld_cd_filled(&cd, 1u, cb_used, written, xf);
                    ld_cd_clear(dirty);
                    slot = cb_used; cb_used += CD_BLOCK;
                } else {   /* switch off: the full copy */
                    memcpy(ring + cb_used, C, sizeof C); memcpy(ring + cb_used + 512u * 16u, xf, LD_CD_TAIL);
                    slot = cb_used; cb_used += CD_BLOCK;
                }
                int bad = memcmp(ring + slot + 512u * 16u, xf, LD_CD_TAIL) != 0;
                for (uint32_t s = 0; s < 512 && !bad; s++)
                    if ((used[s >> 6] >> (s & 63)) & 1u) bad = memcmp(ring + slot + s * 16u, C[s], 16) != 0;
                CHECK(!bad);
                if (bad) return;
            }
        }
    }
    CHECK(reuse > 0 && switches > 0);
    printf("[test_ab_toggle] CD%s: %d streams, %llu switches, %llu draws, %llu reused slots, slot bytes exact\n",
           gated ? " (dirty marking gated by the mode)" : "", STREAMS, switches, draws, reuse);
}

/* ---- 4d. LD_TEX_CLEAN + 4e. KZ3_AB_NOOP ------------------------------------------------------------------------------ */
/* The shipped getter: rsx_live_draw.c ld_tex_clean_on is `return rsx_tc_mode(&g_ld_tc_on);` (the source check pins it); the
 * toggle writes the cell. The TC_STATIC control mutates rsx_tc_mode in rsx_tex_clean.h (test_ab_toggle.sh). */
static int g_tc_on = -1;
static int tc_get(void) { return rsx_tc_mode(&g_tc_on); }
static int td_one(const uint32_t* td, uint32_t offset, uint32_t span) { (void)offset; (void)span; return td[0] != 0; }
typedef struct { uint32_t loc, off, span, written, dyn, quiet, last, td, content, hashed, stale_run; } tc_ent;
#define TC_P 8u
#define TC_N 4u
#define TC_BIG 65536u
/* One stream; returns a hash of every decision. noop_toggles: also toggle the no-op row (must not change anything). */
static uint64_t tc_stream(int with_switches, int noop_toggles, uint64_t seed, unsigned long long* stats)
{
    g_rng = seed;
    enum { NE = 10 };
    tc_ent e[NE];
    for (int i = 0; i < NE; i++) {
        memset(&e[i], 0, sizeof e[i]);
        e[i].loc = i & 1u; e[i].off = rnd() & ~63u; e[i].span = rn(2) ? 4096u : 262144u; e[i].quiet = 0;
    }
    g_tc_on = -1;
    const int own = tc_get();   /* forced at ld_ab_init: arm A = 2 (LD_TEX_CLEAN unset in the test; default 2 since stack 1125) */
    CHECK(own == 2);
    int mode = own, noop = 0;
    const int val = rn(2) ? 0 : 1;
    uint64_t h = 1469598103934665603ull;
    for (uint32_t frame = 1; frame < 200; frame++) {
        if (with_switches && rn(10) == 0) {   /* a switch at the present */
            const int to = mode == own ? val : own;
            const unsigned a = plan_of(RSX_AB_ROW_TEX_CLEAN, mode, to, RSX_AB_ACT_SET_MODE);
            if (a & RSX_AB_ACT_SET_MODE) g_tc_on = to;
            mode = to;
            stats[3]++;
        }
        if (noop_toggles && (frame * 2654435761u >> 28) == 3u) {   /* its own schedule: the stream's random numbers stay aligned */
            const unsigned a = plan_of(RSX_AB_ROW_NOOP, noop, !noop, RSX_AB_ACT_SET_MODE);
            if (a & RSX_AB_ACT_SET_MODE) noop = !noop;
            stats[3]++;
        }
        for (int i = 0; i < NE; i++) {   /* guest writes in this frame */
            const uint32_t w = rn(40);
            if (w == 0) { e[i].td = 1; e[i].content++; }        /* tracked writer (SPU DMA, file read, walker store) */
            else if (w == 1 && e[i].loc == 0) e[i].content++;    /* an unseen writer (location 0: PPU stores) */
        }
        for (int i = 0; i < NE; i++) {   /* binds: one hash decision per entry */
            tc_ent* x = &e[i];
            tc_ent copy = *x;
            const int m = tc_get();
            CHECK(m == mode);   /* the getter returns the arm the toggle set */
            const int d = rsx_tc_decide(m, 0, TC_P, TC_N, TC_BIG, x->loc, x->off, x->span, x->last, x->quiet, frame, td_one, &x->td,
                                        NULL, &x->written, &x->dyn);
            /* the decision is the pure rule of the arm the toggle set, on the same state */
            const int d2 = rsx_tc_decide(mode, 0, TC_P, TC_N, TC_BIG, copy.loc, copy.off, copy.span, copy.last, copy.quiet, frame,
                                         td_one, &copy.td, NULL, &copy.written, &copy.dyn);
            CHECK(d == d2);
            const int tracked = copy.written || copy.td;
            if (tracked) CHECK(rsx_tc_due(d));   /* a tracked write is never skipped */
            if (d == RSX_TC_D_SKIP_CLEAN) { CHECK(mode != 0); if (mode == 1) CHECK(x->loc == 1); stats[1]++; if (!x->loc) stats[2]++; }
            if (rsx_tc_due(d)) {   /* ld_tex_hash_note */
                const int changed = x->content != x->hashed;
                if (changed) { x->dyn |= 1u; if (!x->written) x->dyn |= 2u; x->quiet = 0; }
                else if (x->quiet < 0xFFFFu) x->quiet++;
                x->written = 0; x->hashed = x->content; x->last = frame; x->stale_run = 0;
            } else if (x->content != x->hashed) {
                x->stale_run++;
                CHECK(x->stale_run <= (TC_P > TC_N ? TC_P : TC_N));   /* never stale longer than the rule's period */
            }
            h = fnv(&d, sizeof d, h);
            stats[0]++;
        }
        for (int i = 0; i < NE; i++) if (e[i].td) { e[i].written = 1; e[i].td = 0; }   /* ld_td_flip */
    }
    return h;
}
static void t_tc(void)
{
    g_where = "tc";
    unsigned long long st[4] = { 0, 0, 0, 0 };
    for (int s = 0; s < STREAMS; s++) tc_stream(1, 0, 0x1234567ull + (uint64_t)s * 7919u, st);
    CHECK(st[1] > 0 && st[2] > 0 && st[3] > 0);
    printf("[test_ab_toggle] TC: %d streams, %llu switches, %llu decisions, %llu clean skips (%llu at location 0)\n",
           STREAMS, st[3], st[0], st[1], st[2]);
    g_where = "noop";
    unsigned long long st2[4] = { 0, 0, 0, 0 };
    int same = 0;
    for (int s = 0; s < STREAMS / 10; s++) {
        const uint64_t a = tc_stream(0, 0, 0xABCDEFull + (uint64_t)s, st2), b = tc_stream(0, 1, 0xABCDEFull + (uint64_t)s, st2);
        same += a == b;
    }
    CHECK(same == STREAMS / 10);
    printf("[test_ab_toggle] NOOP: %d streams, decision streams identical with and without the no-op toggle: %d\n", STREAMS / 10, same);
}

int main(void)
{
    unsetenv("LD_TEX_CLEAN");   /* rsx_tc_mode reads it: arm A of the TC model is the default, 1 */
    t_parser();
    t_sched();
    t_tag();
    t_tbp();
    t_pkm();
    t_cd_run(0);
#ifndef CD_UNGATED_ONLY
    t_cd_run(1);
#endif
    t_tc();
    if (fails) { printf("[test_ab_toggle] FAIL (%d)\n", fails); return 1; }
    printf("[test_ab_toggle] C part PASS\n");
    return 0;
}
