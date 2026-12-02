/* Host test for KZ3 patch 2217 (code motion): rsx_ring_reset.h against a golden table of what each of the eight
 * ring-reset sites of rsx_live_draw.c reset in the 2213 source, and rsx_tex_arena.h (the decode mip-level arena) against its
 * lifetime rule. No D3D12, no game data. Built by tools/smoke/test_o5_motion.sh (also with mutated headers: negative controls).
 *
 * Golden table: transcribed from rsx_live_draw.c as generated with patches up to 2213 (line numbers of that tree):
 *   PRESENT 3597-3600   upload, s7p, vb, ib, cb + cbr, ps_cb, srv + gen, smp
 *   FLUSH   3657        upload
 *   PSCB    11312       ps_cb
 *   MOVIE   13098-13104 s7p, vb, ib, cb + cbr, ps_cb, srv + gen, smp
 *   VTX     15434-15440 s7p, vb, ib, cb + cbr, ps_cb, srv + gen, smp
 *   VCB     15542       cb + cbr
 *   DESC    16263-16264 smp_only=0: srv + gen, smp; smp_only=1 (2213): smp only
 *   FRAME   21313-21315 s7p, vb, ib, cb + cbr, ps_cb, srv + gen, smp
 * Patch 2216 (KZ3_CONST_DELTA, below 2217 in the stack) adds two side effects at exactly these sites: every cb reset also
 * invalidates the const-delta record (cd) and every ps_cb reset bumps the pixel ring generation (pcb): the cd and pcb columns.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "rsx_ring_reset.h"
#include "rsx_tex_arena.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("[test_o5_motion] FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

enum { C_UPLOAD, C_VB, C_IB, C_CB, C_PSCB, C_SRV, C_SMP, C_N };
typedef struct { const char* name; int site; int smp_only; int zero[C_N]; int cbr_inval; int gen_delta; int s7p_calls; int cd_inval; int pcb_delta; } golden;
static const golden G[] = {
    /*                                       upl vb ib cb ps srv smp   cbr gen s7p  cd pcb */
    { "present",       RR_SITE_PRESENT, 0, { 1, 1, 1, 1, 1, 1, 1 },  1, 1, 1,   1, 1 },
    { "flush",         RR_SITE_FLUSH,   0, { 1, 0, 0, 0, 0, 0, 0 },  0, 0, 0,   0, 0 },
    { "pscb",          RR_SITE_PSCB,    0, { 0, 0, 0, 0, 1, 0, 0 },  0, 0, 0,   0, 1 },
    { "movie",         RR_SITE_MOVIE,   0, { 0, 1, 1, 1, 1, 1, 1 },  1, 1, 1,   1, 1 },
    { "vtx",           RR_SITE_VTX,     0, { 0, 1, 1, 1, 1, 1, 1 },  1, 1, 1,   1, 1 },
    { "vcb",           RR_SITE_VCB,     0, { 0, 0, 0, 1, 0, 0, 0 },  1, 0, 0,   1, 0 },
    { "desc",          RR_SITE_DESC,    0, { 0, 0, 0, 0, 0, 1, 1 },  0, 1, 0,   0, 0 },
    { "desc-smp-only", RR_SITE_DESC,    1, { 0, 0, 0, 0, 0, 0, 1 },  0, 0, 0,   0, 0 },
    { "frame",         RR_SITE_FRAME,   0, { 0, 1, 1, 1, 1, 1, 1 },  1, 1, 1,   1, 1 },
};

static uint32_t sentinel(int i) { return 0x1000u + 17u * (uint32_t)i; }

/* The s7p hook records how many cursors were already zero when it ran: rsx_rr_apply calls it first. */
static uint32_t* g_cur;
static int g_hook_calls, g_zero_at_hook;
static void s7p_hook(void* ctx)
{
    (void)ctx;
    g_hook_calls++;
    for (int i = 0; i < C_N; i++) if (g_cur[i] == 0) g_zero_at_hook++;
}

static void test_ring_reset(void)
{
    int sites_seen[RR_SITE_N] = {0};
    for (size_t gi = 0; gi < sizeof G / sizeof G[0]; gi++) {
        const golden* e = &G[gi];
        uint32_t cur[C_N];
        for (int i = 0; i < C_N; i++) cur[i] = sentinel(i);
        ld_cbr cbr; memset(&cbr, 0, sizeof cbr); cbr.valid = 1; cbr.off = 77;
        uint32_t gen = 100;
        ld_cd cd; memset(&cd, 0, sizeof cd); cd.valid = 1;   /* patch 2216 */
        uint32_t pcb_gen = 500;
        g_cur = cur; g_hook_calls = 0; g_zero_at_hook = 0;
        rsx_rr_cursors c = { &cur[C_UPLOAD], &cur[C_VB], &cur[C_IB], &cur[C_CB], &cur[C_PSCB], &cur[C_SRV], &cur[C_SMP],
                             &cbr, &gen, s7p_hook, NULL, &cd, &pcb_gen };
        const uint32_t mask = e->site == RR_SITE_DESC ? rsx_rr_desc_mask(e->smp_only) : rsx_rr_site_mask(e->site);
        rsx_rr_apply(&c, mask);
        for (int i = 0; i < C_N; i++) {
            const uint32_t want = e->zero[i] ? 0u : sentinel(i);
            CHECK(cur[i] == want, "site %s cursor %d = 0x%X, want 0x%X", e->name, i, cur[i], want);
        }
        CHECK(cbr.valid == !e->cbr_inval, "site %s cbr valid=%d, want %d", e->name, cbr.valid, !e->cbr_inval);
        CHECK(cbr.off == 77, "site %s touched the cbr slot offset", e->name);
        CHECK(gen - 100u == (uint32_t)e->gen_delta, "site %s srv gen delta %u, want %d", e->name, gen - 100u, e->gen_delta);
        CHECK(cd.valid == !e->cd_inval, "site %s cd valid=%d, want %d", e->name, cd.valid, !e->cd_inval);
        CHECK(pcb_gen - 500u == (uint32_t)e->pcb_delta, "site %s pcb gen delta %u, want %d", e->name, pcb_gen - 500u, e->pcb_delta);
        CHECK(g_hook_calls == e->s7p_calls, "site %s s7p calls %d, want %d", e->name, g_hook_calls, e->s7p_calls);
        CHECK(g_zero_at_hook == 0, "site %s: the s7p hook ran after a cursor store", e->name);
        sites_seen[e->site] = 1;
        /* no s7p hook (NULL): same cursors, no crash */
        for (int i = 0; i < C_N; i++) cur[i] = sentinel(i);
        c.s7p_reset = NULL; g_hook_calls = 0;
        rsx_rr_apply(&c, mask);
        for (int i = 0; i < C_N; i++) CHECK(cur[i] == (e->zero[i] ? 0u : sentinel(i)), "site %s (no hook) cursor %d", e->name, i);
        CHECK(g_hook_calls == 0, "site %s: NULL hook called", e->name);
        g_cur = NULL;   /* cur goes out of scope (gcc -Wdangling-pointer) */
    }
    for (int s = 0; s < RR_SITE_N; s++) CHECK(sites_seen[s], "site %d has no golden row", s);
}

/* ---- decode mip-level arena ---- */
typedef struct { uint8_t* p; size_t n; uint8_t tag; } blk;

/* One "decode": n levels of a w x h x bpp chain (faces times), each filled with a tag, then "consumed" (checked, as the copy into
 * the upload ring reads them) before the next decode. */
static int decode_chain(rsx_tex_arena* a, uint32_t w, uint32_t h, uint32_t bpp, uint32_t faces, uint32_t mips, uint8_t tag0,
                        blk* out, int cap)
{
    rsx_ta_reset(a);
    int n = 0;
    for (uint32_t f = 0; f < faces; f++) {
        uint32_t mw = w, mh = h;
        for (uint32_t m = 0; m < mips && n < cap; m++) {
            const size_t bytes = (size_t)mw * mh * bpp;
            uint8_t* p = (uint8_t*)rsx_ta_alloc(a, bytes);
            if (!p) return -1;
            memset(p, (uint8_t)(tag0 + n), bytes);
            out[n].p = p; out[n].n = bytes; out[n].tag = (uint8_t)(tag0 + n);
            n++;
            mw = mw > 1 ? mw >> 1 : 1; mh = mh > 1 ? mh >> 1 : 1;
        }
    }
    return n;
}

static void check_decode(const char* what, const blk* b, int n)
{
    for (int i = 0; i < n; i++) {
        CHECK(((uintptr_t)b[i].p & 15u) == 0, "%s: level %d not 16-byte aligned", what, i);
        for (int j = 0; j < i; j++) {
            const int disjoint = b[i].p + b[i].n <= b[j].p || b[j].p + b[j].n <= b[i].p;
            CHECK(disjoint, "%s: levels %d and %d overlap", what, i, j);
        }
        size_t bad = 0;
        for (size_t k = 0; k < b[i].n; k++) bad += b[i].p[k] != b[i].tag;
        CHECK(bad == 0, "%s: level %d lost %zu byte(s) (overwritten by a later level)", what, i, bad);
    }
}

static void test_arena(void)
{
    rsx_tex_arena a; memset(&a, 0, sizeof a);
    blk b[6 * 14];
    /* first decode: 256x256 RGBA8, 9 levels -> one chunk per level (grow), all live together */
    int n = decode_chain(&a, 256, 256, 4, 1, 9, 1, b, 6 * 14);
    CHECK(n == 9, "first decode made %d levels", n);
    check_decode("first", b, n);
    CHECK(a.grow == 9 && a.reuse == 0, "first decode grow=%llu reuse=%llu (want 9/0)", a.grow, a.reuse);
    size_t chain = 0; for (int i = 0; i < n; i++) chain += (b[i].n + 15u) & ~(size_t)15u;
    CHECK(a.hw == chain, "high-water %zu, want %zu", a.hw, chain);
    /* second decode of the same shape: folded into one chunk of the high-water size -> no further allocation */
    const unsigned long long g1 = a.grow;
    n = decode_chain(&a, 256, 256, 4, 1, 9, 40, b, 6 * 14);
    check_decode("second", b, n);
    CHECK(a.grow == g1, "warm decode allocated (grow %llu -> %llu)", g1, a.grow);
    CHECK(a.reuse == 9, "warm decode reuse=%llu (want 9)", a.reuse);
    CHECK(a.head && !a.head->next, "after the fold the arena holds %s chunk(s)", a.head && a.head->next ? "several" : "no");
    /* a smaller texture and a cube (6 faces x 5 levels of 32x32) both fit, still no allocation */
    n = decode_chain(&a, 64, 64, 4, 1, 7, 80, b, 6 * 14); check_decode("smaller", b, n);
    n = decode_chain(&a, 32, 32, 4, 6, 5, 100, b, 6 * 14); CHECK(n == 30, "cube made %d levels", n); check_decode("cube", b, n);
    CHECK(a.grow == g1, "smaller decodes allocated (grow %llu -> %llu)", g1, a.grow);
    /* a bigger one grows once more, then is served from one chunk again */
    n = decode_chain(&a, 512, 512, 4, 1, 10, 7, b, 6 * 14); check_decode("bigger", b, n);
    const unsigned long long g2 = a.grow;
    CHECK(g2 > g1, "bigger decode did not grow");
    n = decode_chain(&a, 512, 512, 4, 1, 10, 9, b, 6 * 14); check_decode("bigger-warm", b, n);
    CHECK(a.grow == g2, "bigger warm decode allocated again");
#if defined(LD_SCR_POISON)
    /* a level pointer kept across the next reset reads poison: the guard that makes a lifetime bug visible in a host build */
    uint8_t* kept = b[0].p;
    rsx_ta_reset(&a);
    CHECK(kept[0] == 0xCD && kept[b[0].n - 1] == 0xCD, "poison: a block kept across a reset still reads its old bytes");
#endif
    rsx_ta_free_all(&a);
}

int main(void)
{
    test_ring_reset();
    test_arena();
    if (fails) { printf("[test_o5_motion] %d failure(s)\n", fails); return 1; }
    printf("[test_o5_motion] ring-reset golden table (9 rows, 8 sites) and decode arena: PASS\n");
    return 0;
}
