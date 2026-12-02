/* Host test for KZ3 patch 2218 (W0 probes, RSX_W0_PROBES): the pure core in libs/video/rsx_w0.h over a synthetic walker stream,
 * the off-equality of the core (every hook with the switch off leaves the whole state untouched, the formatter writes nothing) and
 * of the dispatcher (the toolkit's real rsx_dispatch.c with the W0 dirty bitmap armed and disarmed: identical register file,
 * program, constants, const_gen and texture epochs, and the right dirty bits).
 * Stream (one flip each, frame counter = flip number):
 *   1  200 distinct sampler tables through a 128-table ring, the first 28 bound twice: 1 wrap at 128, 100 singletons, distinct 200
 *   2  replays flip 1's group keys: rep_full = rep_shape = 100 %
 *   3  the same shapes with shifted offsets: rep_full = 0 %, rep_shape = 100 %
 *   4  10 tables, a vertex-ring reset, 5 of them taken again: retake[vring] = 5, no segment duplicate
 *   5  10 groups with seals in groups 2, 5 (drains) and 7 (chunk) and one drain between groups, a PSO miss in 3, a texture
 *      upload in 4, a 2185 drain in 8: the sealed / serial shares and the per-site split exact
 *   then the constant counters (dirty slots {3, 4, 100}: 48 changed bytes, span 98 rows; cleared after) and the formatter line
 *   (and no [top] block for a period in which no site sealed).
 * test_flipdelta: presents without a draw group count as flips, and a flip after one that drew nothing repeats no key.
 * RSX_W0_TEST_FAULT=1..7 builds (tools/smoke/test_w0_probe.sh) must FAIL. Prints "LINE: <[w0] line>" for the .sh's regex check. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rsx_dispatch.h"
#include "rsx_w0.h"

rsx_w0 g_rsx_w0;   /* cellGcmSys.c in the game */

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define D(f) (cur.f - prev.f)

/* ---- a 128-table sampler ring as rsx_live_draw.c's sampler_table() drives the hooks ---- */
typedef struct { uint32_t tab[RSX_W0_SMP_TABLES][16]; uint32_t used; } ring;
static void mk(uint32_t id, uint32_t* s) { for (uint32_t u = 0; u < 16; u++) s[u] = u < 1u + id % 4u ? id * 16u + u + 1u : 0u; }
static void bind_table(rsx_w0* w, ring* r, uint32_t id)
{
    uint32_t s[16]; mk(id, s);
    for (uint32_t i = 0; i < r->used; i++) if (!memcmp(r->tab[i], s, sizeof s)) { rsx_w0_smp_hit(w, i); return; }
    if (r->used >= RSX_W0_SMP_TABLES) { rsx_w0_smp_wrap(w, 0, r->used); r->used = 0; }
    rsx_w0_smp_take(w, r->used, s, 16, 0);
    memcpy(r->tab[r->used++], s, sizeof s);
}
static void reset_ring(rsx_w0* w, ring* r, int cause) { rsx_w0_smp_reset(w, cause); r->used = 0; }

/* one draw group: begin, an optional body, the latched PSO, end, the key of a group that drew */
static uint64_t clk = 1000;
static void group(rsx_w0* w, uint32_t frame, uint64_t pso, uint64_t kf, uint64_t ks, uint64_t dt)
{
    rsx_w0_grp_begin(w, frame, clk);
    rsx_w0_pso_latch(w, pso);
    clk += dt;
    rsx_w0_grp_end(w, clk);
    rsx_w0_key(w, kf, ks);
}
static uint64_t key_full(uint32_t g, uint32_t shift) { return rsx_w0_mix(rsx_w0_mix(RSX_W0_FNV0, g), 0x1000u + g * 64u + shift); }
static uint64_t key_shape(uint32_t g) { return rsx_w0_mix(RSX_W0_FNV0, g); }

static void test_stream(void)
{
    static rsx_w0 w0;
    rsx_w0* w = &w0;
    rsx_w0_init(w, 2, 1.0);   /* 1 tick = 1 us */
    ring r; memset(&r, 0, sizeof r);
    rsx_w0_ctr cur, prev;

    /* flip 1: 200 distinct tables, the first 28 bound twice (hit) before the wrap; 50 groups with keys */
    rsx_w0_snap(w, &prev);
    for (uint32_t i = 0; i < 200; i++) {
        rsx_w0_grp_begin(w, 1, clk); bind_table(w, &r, i); if (i < 28) bind_table(w, &r, i); clk += 5; rsx_w0_grp_end(w, clk);
    }
    for (uint32_t g = 0; g < 50; g++) group(w, 1, 0xA000u + g % 7u, key_full(g, 0), key_shape(g), 15);
    rsx_w0_snap(w, &cur);
    CHECK(D(flips) == 1);
    CHECK(D(smp_wraps) == 1 && D(srv_wraps) == 0);
    CHECK(D(seg_at_wrap) == 128);
    CHECK(D(single_at_wrap) == 100);
    CHECK(D(smp_distinct) == 200 && D(smp_retake) == 0 && D(smp_segdup) == 0);
    CHECK(D(smp_take) == 200 && D(smp_hit) == 28);
    CHECK(D(grp) == 250 && D(hist[0]) == 200 && D(hist[1]) == 50);
    CHECK(D(key_n) == 50 && D(rep_full) == 0);

    /* flip 2: the same group keys again */
    prev = cur;
    for (uint32_t g = 0; g < 50; g++) group(w, 2, 0xA000u + g % 7u, key_full(g, 0), key_shape(g), 15);
    rsx_w0_snap(w, &cur);
    CHECK(D(flips) == 1);
    CHECK(D(key_n) == 50 && D(rep_full) == 50 && D(rep_shape) == 50);

    /* flip 3: same shapes, every offset moved */
    prev = cur;
    for (uint32_t g = 0; g < 50; g++) group(w, 3, 0xA000u + g % 7u, key_full(g, 4096), key_shape(g), 15);
    rsx_w0_snap(w, &cur);
    CHECK(D(key_n) == 50 && D(rep_full) == 0 && D(rep_shape) == 50);
    /* the PSO is part of both keys: flip 4's first group with another PSO repeats nothing */

    /* flip 4: 10 tables, a vertex-ring reset, 5 taken again */
    prev = cur;
    reset_ring(w, &r, RSX_W0_RC_PRESENT);
    rsx_w0_grp_begin(w, 4, clk); clk += 1; rsx_w0_grp_end(w, clk);
    rsx_w0_key(w, key_full(0, 4096), key_shape(0));   /* PSO latch 0 now: no repeat */
    for (uint32_t i = 1000; i < 1010; i++) { rsx_w0_grp_begin(w, 4, clk); bind_table(w, &r, i); clk += 1; rsx_w0_grp_end(w, clk); }
    reset_ring(w, &r, RSX_W0_RC_VRING);
    for (uint32_t i = 1000; i < 1005; i++) { rsx_w0_grp_begin(w, 4, clk); bind_table(w, &r, i); clk += 1; rsx_w0_grp_end(w, clk); }
    rsx_w0_snap(w, &cur);
    CHECK(D(rep_full) == 0 && D(rep_shape) == 0);
    CHECK(D(smp_distinct) == 10);
    CHECK(D(smp_retake) == 5 && D(retake_by[RSX_W0_RC_VRING]) == 5 && D(retake_by[RSX_W0_RC_PRESENT]) == 0);
    CHECK(D(smp_segdup) == 0);
    CHECK(D(smp_units) == 23 + 11);   /* 1 + id % 4 units: ids 1000..1009 (23), then 1000..1004 again (11) */

    /* flip 5: seals and serial steps at known groups */
    prev = cur;
    const char* fn = "sink_end_impl";
    for (uint32_t g = 0; g < 10; g++) {
        rsx_w0_grp_begin(w, 5, clk);
        if (g == 2 || g == 5) rsx_w0_seal(w, RSX_W0_K_DRAIN, fn, 100, 7);
        if (g == 7) rsx_w0_seal(w, RSX_W0_K_CHUNK, fn, 200, 3);
        if (g == 3) rsx_w0_pso(w, 40, 1, 0); else rsx_w0_pso(w, 4, 0, g == 9);
        if (g == 4) rsx_w0_tex_up(w);
        if (g == 8) rsx_w0_wbd(w, 5, 2, 9);
        clk += 30;
        rsx_w0_grp_end(w, clk);
    }
    rsx_w0_seal(w, RSX_W0_K_DRAIN, fn, 100, 11);   /* between groups: the same line, outside */
    rsx_w0_seal(w, RSX_W0_K_NOSUB, "ld_wbd_chunk", 300, 1);
    rsx_w0_tex_up(w);                               /* outside a group: no flag */
    rsx_w0_wbd(w, 3, 3, 2);                          /* a touch that drained nothing */
    rsx_w0_pso_drain(w, 6, 321);
    rsx_w0_gp(w); rsx_w0_gp(w); rsx_w0_wbd_skip(w);
    rsx_w0_snap(w, &cur);
    CHECK(D(grp) == 10);
    CHECK(D(grp_drain) == 2 && D(grp_chunk) == 1 && D(grp_pso) == 1 && D(grp_tex) == 1 && D(grp_wbd) == 1 && D(grp_serial) == 3);
    CHECK(D(seal_n[RSX_W0_K_DRAIN]) == 3 && D(drain_in_grp) == 2 && D(seal_t[RSX_W0_K_DRAIN]) == 25);
    CHECK(D(seal_n[RSX_W0_K_CHUNK]) == 1 && D(chunk_in_grp) == 1 && D(seal_n[RSX_W0_K_NOSUB]) == 1);
    CHECK(D(pso_lk) == 10 && D(pso_probes) == 76 && D(pso_miss) == 1 && D(pso_await) == 1 && cur.pso_n == 321 && D(pso_drain_t) == 6);
    CHECK(D(wbd_touch) == 2 && D(wbd_drains) == 1 && D(wbd_ent) == 3 && D(wbd_t) == 11 && D(gp) == 2 && D(wbd_skip) == 1);
    CHECK(D(hist[2]) == 10);   /* 30 us: the 20..40 bin */
    /* sites: drain line 100 inside (2) and outside (1) are two sites, the chunk and the no-submit attempt one each */
    {
        uint32_t in = 0, out = 0;
        for (uint32_t i = 0; i < w->n_site; i++) if (w->site[i].line == 100) { if (w->site[i].ing) in += (uint32_t)w->site[i].n; else out += (uint32_t)w->site[i].n; }
        CHECK(in == 2 && out == 1 && w->n_site == 4);
    }

    /* constants: dirty slots {3, 4, 100} */
    uint64_t cd[8] = { 0 };
    cd[0] |= 1ull << 3; cd[0] |= 1ull << 4; cd[100 >> 6] |= 1ull << (100 & 63);
    rsx_w0_ctr c0; rsx_w0_snap(w, &c0);
    rsx_w0_vc(w, cd, 0, 8448);
    rsx_w0_ctr c1; rsx_w0_snap(w, &c1);
    CHECK(c1.vc_chg - c0.vc_chg == 48 && c1.vc_span - c0.vc_span == 98 * 16 && c1.vc_up - c0.vc_up == 8448);
    rsx_w0_vc(w, cd, 1, 8448);   /* nothing changed since; a reused slot copies nothing */
    rsx_w0_ctr c2; rsx_w0_snap(w, &c2);
    CHECK(c2.vc_chg - c1.vc_chg == 0 && c2.vc_span - c1.vc_span == 0 && c2.vc_up - c1.vc_up == 0 && c2.vc_n - c1.vc_n == 1);
    /* pixel constants: first upload all rows + alpha, then one row changed, then the alpha only */
    uint32_t pv[3][4] = { { 1, 2, 3, 4 }, { 5, 6, 7, 8 }, { 9, 10, 11, 12 } }; float alpha = 0.5f;
    rsx_w0_pc(w, (const uint32_t (*)[4])pv, 3, &alpha, sizeof alpha, 64);
    pv[1][2] = 99; rsx_w0_pc(w, (const uint32_t (*)[4])pv, 3, &alpha, sizeof alpha, 64);
    alpha = 0.25f; rsx_w0_pc(w, (const uint32_t (*)[4])pv, 3, &alpha, sizeof alpha, 64);
    rsx_w0_ctr c3; rsx_w0_snap(w, &c3);
    CHECK(c3.pc_chg - c2.pc_chg == (4 + 1 + 1) * 16 && c3.pc_up - c2.pc_up == 192 && c3.pc_n - c2.pc_n == 3);

    /* the formatter: flip 5's period; nothing for a period without a flip */
    char ln[4096];
    CHECK(rsx_w0_fmt(ln, sizeof ln, 175.0, 0.001, w, &prev, &prev) == 0 && ln[0] == 0);
    int n = rsx_w0_fmt(ln, sizeof ln, 175.0, 0.001, w, &cur, &prev);
    CHECK(n > 0 && (size_t)n == strlen(ln));
    uint64_t sp[RSX_W0_SITES] = { 0 };
    n = rsx_w0_fmt_sites(ln, sizeof ln, n, w, sp, 1.0, 4);
    CHECK((size_t)n == strlen(ln) && strstr(ln, " [top sink_end_impl:100 D 2.00|") && strstr(ln, "|sink_end_impl:100 d 1.00") && strstr(ln, "ld_wbd_chunk:300 n 1.00]"));
    printf("LINE: %s\n", ln);
    /* the next period with no seal at any site: the site block adds nothing (no empty " [top]") */
    {
        char l2[4096]; int m = rsx_w0_fmt(l2, sizeof l2, 176.0, 0.001, w, &cur, &prev);
        CHECK(m > 0 && rsx_w0_fmt_sites(l2, sizeof l2, m, w, sp, 1.0, 4) == m && (size_t)m == strlen(l2) && !strstr(l2, "[top"));
    }
    /* a short buffer truncates and stays terminated */
    char sh[40]; n = rsx_w0_fmt(sh, sizeof sh, 175.0, 0.001, w, &cur, &prev);
    CHECK(n == (int)sizeof sh - 1 && strlen(sh) == sizeof sh - 1);
    n = rsx_w0_fmt_sites(sh, sizeof sh, n, w, sp, 1.0, 4);
    CHECK(strlen(sh) == sizeof sh - 1);
}

/* flips = presents (g_ld_frames moves), not epoch rolls: frames 1, 2, then 4 (frame 3 drew no group) */
static void test_flipdelta(void)
{
    static rsx_w0 w0;
    rsx_w0* w = &w0;
    rsx_w0_init(w, 2, 1.0);
    rsx_w0_ctr cur, prev;
    rsx_w0_snap(w, &prev);
    for (uint32_t g = 0; g < 20; g++) group(w, 1, 0xB000u, key_full(g, 0), key_shape(g), 3);
    for (uint32_t g = 0; g < 20; g++) group(w, 2, 0xB000u, key_full(g, 0), key_shape(g), 3);
    rsx_w0_snap(w, &cur);
    CHECK(D(flips) == 2 && D(rep_full) == 20);
    prev = cur;
    for (uint32_t g = 0; g < 20; g++) group(w, 4, 0xB000u, key_full(g, 0), key_shape(g), 3);
    rsx_w0_snap(w, &cur);
    CHECK(D(flips) == 2);                              /* frames 3 and 4 */
    CHECK(D(key_n) == 20 && D(rep_full) == 0 && D(rep_shape) == 0);   /* the previous flip (3) drew nothing */
}

/* the epoch-tagged set: a roll empties it, probe chains survive, a full epoch stops inserting */
static void test_set(void)
{
    static rsx_w0_set s; memset(&s, 0, sizeof s); s.cur = 1;
    for (uint64_t k = 1; k <= 1000; k++) CHECK(rsx_w0_set_put(&s, k * 0x10000u) == 0);
    for (uint64_t k = 1; k <= 1000; k++) CHECK(rsx_w0_set_has(&s, k * 0x10000u) && rsx_w0_set_put(&s, k * 0x10000u) == 1);
    rsx_w0_set_roll(&s);
    CHECK(!rsx_w0_set_has(&s, 0x10000u) && s.n == 0);
    for (uint64_t k = 1; k <= RSX_W0_SET_MAX; k++) CHECK(rsx_w0_set_put(&s, k * 7919u + 3u) == 0);
    CHECK(rsx_w0_set_put(&s, 5u) == 2 && !rsx_w0_set_has(&s, 5u));
    for (uint64_t k = 1; k <= RSX_W0_SET_MAX; k++) if (!rsx_w0_set_has(&s, k * 7919u + 3u)) { CHECK(0); break; }
}

/* off: every hook with the switch off leaves the whole state as it was and the formatter writes nothing */
static void test_off(void)
{
    static rsx_w0 w0, ref;
    rsx_w0_init(&w0, 0, 1.0);
    memcpy(&ref, &w0, sizeof ref);
    rsx_w0* w = &w0;
    uint32_t s[16] = { 1, 2 }; uint64_t cd[8] = { 0, 1 }; uint32_t pv[1][4] = { { 1, 2, 3, 4 } }; float a = 1.0f;
    rsx_w0_epoch(w, 7); rsx_w0_grp_begin(w, 8, 10); rsx_w0_seal(w, RSX_W0_K_DRAIN, "f", 1, 2); rsx_w0_seal(w, RSX_W0_K_CHUNK, "f", 2, 2);
    rsx_w0_smp_reset(w, RSX_W0_RC_VRING); rsx_w0_smp_wrap(w, 1, 128); rsx_w0_smp_hit(w, 3); rsx_w0_smp_take(w, 4, s, 16, 0); rsx_w0_smp_nf(w, 128);
    rsx_w0_pso_drain(w, 5, 6); rsx_w0_pso(w, 3, 1, 1); rsx_w0_pso_latch(w, 77); rsx_w0_gp(w); rsx_w0_wbd_skip(w); rsx_w0_wbd(w, 4, 1, 3);
    rsx_w0_vc(w, cd, 0, 8448); rsx_w0_pc(w, (const uint32_t (*)[4])pv, 1, &a, sizeof a, 32); rsx_w0_tex_up(w);
    rsx_w0_key(w, 1, 2); rsx_w0_pkt(w, 10, 20); rsx_w0_grp_end(w, 50);
    CHECK(memcmp(&w0, &ref, sizeof ref) == 0);
    CHECK(cd[1] == 1);   /* the bitmap is not cleared either */
    rsx_w0_ctr cur, prev; memset(&prev, 0, sizeof prev); memset(&cur, 0, sizeof cur); cur.flips = 3; cur.grp = 9;
    char ln[512]; memset(ln, 'x', sizeof ln);
    CHECK(rsx_w0_fmt(ln, sizeof ln, 1.0, 1.0, w, &cur, &prev) == 0 && ln[0] == 0);
    uint64_t sp[RSX_W0_SITES] = { 0 };
    CHECK(rsx_w0_fmt_sites(ln, sizeof ln, 0, w, sp, 1.0, 4) == 0 && ln[0] == 0);
}

/* the dispatcher with the W0 dirty bitmap armed and disarmed: identical guest-visible state; the bits are the changed slots */
#define M_VP_UPLOAD_CONST_ID 0x1EFCu
#define M_VP_UPLOAD_CONST    0x1F00u
static uint32_t rng = 4242u;
static uint32_t rnd(void) { rng = rng * 1664525u + 1013904223u; return rng >> 8; }
static void feed(rsx_dispatch* d, int armed, uint64_t* want_bits, int* bit_bad)
{
    rng = 4242u;
    g_rsx_w0_cdirty_on = armed; memset(g_rsx_w0_cdirty, 0, sizeof g_rsx_w0_cdirty);
    rsx_dispatch_init(d, NULL);
    for (int i = 0; i < 40000; i++) {
        const uint32_t a = rnd() % 100;
        if (a < 50) {                        /* a burst of 1-8 words at a random constant */
            const uint32_t id = rnd() % 505, n = 1 + rnd() % 8;
            rsx_dispatch_method(d, M_VP_UPLOAD_CONST_ID, id);
            for (uint32_t k = 0; k < n; k++) {
                const uint32_t slot = id + (k >> 2), v = 0x3F800000u + rnd() % 5;
                const int changes = slot < 512 && d->constants[slot][k & 3] != v;
                rsx_dispatch_method(d, M_VP_UPLOAD_CONST + k * 4, v);
                if (changes) want_bits[slot >> 6] |= 1ull << (slot & 63);
            }
        } else if (a < 65) {                 /* the value already stored */
            const uint32_t id = rnd() % 512;
            rsx_dispatch_method(d, M_VP_UPLOAD_CONST_ID, id);
            rsx_dispatch_method(d, M_VP_UPLOAD_CONST, d->constants[id][0]);
        } else if (a < 85) {                 /* texture registers */
            rsx_dispatch_method(d, 0x1A00u + (rnd() % 16u) * 32u + (rnd() % 8u) * 4u, rnd() % 4u);
        } else if (a < 87) {                 /* a seed */
            uint32_t w[64]; for (int k = 0; k < 64; k++) w[k] = rnd();
            rsx_dispatch_seed_transform_constants(d, w, 64);
            for (int k = 0; k < 8; k++) want_bits[k] = ~0ull;
        } else if (a < 90) {                 /* the upload is consumed: compare and clear */
            if (armed && memcmp(g_rsx_w0_cdirty, want_bits, sizeof g_rsx_w0_cdirty)) (*bit_bad)++;
            memset(g_rsx_w0_cdirty, 0, sizeof g_rsx_w0_cdirty); memset(want_bits, 0, 8 * sizeof want_bits[0]);
        } else {
            rsx_dispatch_method(d, 0x0300u + (rnd() % 64u) * 4u, rnd());   /* other state */
        }
    }
    if (!armed) for (int k = 0; k < 8; k++) if (g_rsx_w0_cdirty[k]) (*bit_bad)++;   /* disarmed: never written */
    g_rsx_w0_cdirty_on = 0;
}
static void test_dispatch(void)
{
    static rsx_dispatch a, b;
    uint64_t wa[8] = { 0 }, wb[8] = { 0 }; int bad_a = 0, bad_b = 0;
    feed(&a, 0, wa, &bad_a);
    feed(&b, 1, wb, &bad_b);
    CHECK(memcmp(a.regs, b.regs, sizeof a.regs) == 0);
    CHECK(memcmp(a.vp, b.vp, sizeof a.vp) == 0);
    CHECK(memcmp(a.constants, b.constants, sizeof a.constants) == 0);
    CHECK(a.const_gen == b.const_gen && a.const_gen > 1000);
    /* tex_ep values come from one never-reset counter shared by every instance (patch 2159): the second run's epochs are the first
     * run's plus one constant (the same number of bumps in between), so compare them up to that offset */
    for (int u = 1; u < 16; u++) CHECK(b.tex_ep[u] - a.tex_ep[u] == b.tex_ep[0] - a.tex_ep[0]);
    CHECK(bad_a == 0 && bad_b == 0);
}

int main(void)
{
    test_set(); test_off(); test_stream(); test_flipdelta(); test_dispatch();
    printf("[test_w0_probe] %s\n", fails ? "FAIL" : "PASS");
    return fails != 0;
}
