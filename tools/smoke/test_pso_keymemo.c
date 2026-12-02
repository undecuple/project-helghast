/* Host test for KZ3 patch 2215 (KZ3_PSO_KEYMEMO, rsx_pso_keymemo.h + the pso_gen counter in rsx_dispatch.c): built by
 * test_pso_keymemo.sh against the patched toolkit's rsx_dispatch.c, with pkm_keyregs.h generated from the sources
 * (every register get_pso's key region reads, the accessors included). No game data, no GPU.
 *   1. counter semantics: nothing moves before rsx_dispatch_pkm_enable; a changed key register, a first write, a changed
 *      transform program word, a seed and a re-init bump; a same-value store and a quiet register do not;
 *   2. coverage: no key register is quiet, and a changed store to each one bumps;
 *   3. replay: a random stream of key, quiet, other and transform-program stores with draws in between; whenever pso_gen
 *      is unchanged since the remembered draw, a model key over every key register (value + written-once flag) and the
 *      whole transform program must be unchanged too (memo hit => same key), and the memo must actually hit;
 *   4. rsx_pkm_classify: hit only for equal inputs with the fragment-program proof; each changed field misses.
 * Exit 0 = PASS. The .sh builds negative controls that must FAIL. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rsx_dispatch.h"
#include "rsx_pso_keymemo.h"
#include "pkm_keyregs.h"

static int fails;
#define CHECK(c) do { if (!(c)) { if (fails < 20) printf("[FAIL] line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static uint64_t fnv(const void* p, size_t n, uint64_t h)
{
    const uint8_t* b = (const uint8_t*)p;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; }
    return h;
}
static uint64_t model_key(const rsx_dispatch* d)
{
    uint64_t h = 1469598103934665603ull;
    for (size_t k = 0; k < sizeof pkm_keyregs / sizeof pkm_keyregs[0]; k++) {
        const uint32_t idx = pkm_keyregs[k] >> 2;
        const uint32_t v[2] = { d->regs[idx], d->seen[idx] != 0 };
        h = fnv(v, sizeof v, h);
    }
    return fnv(d->vp, sizeof d->vp, h);
}

static void semantics(void)
{
    static rsx_dispatch d; rsx_dispatch_init(&d, NULL);
    u32 g0 = d.pso_gen;
    rsx_dispatch_method(&d, 0x0314, 0x0302);                       /* before enable: no counting */
    rsx_dispatch_method(&d, 0x0B80, 0x1234);
    CHECK(d.pso_gen == g0);
    rsx_dispatch_pkm_enable(&d);
    CHECK(d.pso_gen != g0);
    g0 = d.pso_gen;
    rsx_dispatch_method(&d, 0x0314, 0x0302);                       /* same value as before: no bump */
    CHECK(d.pso_gen == g0);
    rsx_dispatch_method(&d, 0x0314, 0x0303);                       /* BLEND_SFACTOR changes */
    CHECK(d.pso_gen != g0 && d.pso_gen_m == 0x0314);
    g0 = d.pso_gen;
    rsx_dispatch_method(&d, 0x034C, 0);                            /* BACK_STENCIL_MASK first write, value 0 = old value */
    CHECK(d.pso_gen != g0);
    g0 = d.pso_gen;
    rsx_dispatch_method(&d, 0x034C, 0);                            /* second write, same value */
    CHECK(d.pso_gen == g0);
    rsx_dispatch_method(&d, 0x1680, 0xABCD);                       /* vertex array offset: quiet */
    rsx_dispatch_method(&d, 0x1A00, 0x1000);                       /* texture unit 0 offset: quiet (per draw in get_pso) */
    rsx_dispatch_method(&d, 0x1F00, 0x3F800000);                   /* transform constant: quiet */
    rsx_dispatch_method(&d, 0x1808, 5);                            /* BEGIN_END */
    rsx_dispatch_method(&d, 0x1808, 0);
    CHECK(d.pso_gen == g0);
    rsx_dispatch_method(&d, 0x1E9C, 4);                            /* upload slot 4 (quiet) */
    CHECK(d.pso_gen == g0);
    rsx_dispatch_method(&d, 0x0B80, 0x11);                         /* vp[16] changes */
    CHECK(d.pso_gen != g0 && d.vp[16] == 0x11);
    g0 = d.pso_gen;
    rsx_dispatch_method(&d, 0x1E9C, 4);
    rsx_dispatch_method(&d, 0x0B80, 0x11);                         /* vp[16] same word */
    CHECK(d.pso_gen == g0);
    const u32 w[4] = { 1, 2, 3, 4 };
    rsx_dispatch_seed_transform_program(&d, w, 4);
    CHECK(d.pso_gen != g0);
    g0 = d.pso_gen;
    static u32 regs[RSX_DSP_NUM_REGS];
    rsx_dispatch_seed_registers(&d, regs, 16);
    CHECK(d.pso_gen != g0);
    static rsx_dispatch d2; rsx_dispatch_init(&d2, NULL);
    CHECK(d2.pso_gen != d.pso_gen);
}

static void coverage(void)
{
    static rsx_dispatch d; rsx_dispatch_init(&d, NULL);
    rsx_dispatch_pkm_enable(&d);
    for (size_t k = 0; k < sizeof pkm_keyregs / sizeof pkm_keyregs[0]; k++) {
        const u32 m = pkm_keyregs[k];
        if (rsx_pkm_is_quiet(m)) { printf("[FAIL] key register 0x%04X is in the quiet list\n", m); fails++; continue; }
        const u32 g0 = d.pso_gen;
        rsx_dispatch_method(&d, m, d.regs[m >> 2] ^ 0x5A5A0001u);
        if (d.pso_gen == g0) { printf("[FAIL] a changed store to key register 0x%04X did not bump pso_gen\n", m); fails++; }
    }
}

static u32 pick_quiet(void)
{
    const size_t n = sizeof rsx_pkm_quiet / sizeof rsx_pkm_quiet[0];
    const rsx_pkm_range r = rsx_pkm_quiet[(size_t)rand() % n];
    const u32 words = (r.hi - r.lo) / 4u;
    u32 m = r.lo + ((u32)rand() % words) * 4u;
    if (m >= 0x0B80u && m < 0x0C00u) m = 0x1680u;               /* the upload window has its own case below */
    return m;
}

static void replay(void)
{
    static rsx_dispatch d; rsx_dispatch_init(&d, NULL);
    rsx_dispatch_pkm_enable(&d);
    const size_t nk = sizeof pkm_keyregs / sizeof pkm_keyregs[0];
    srand(2215);
    int valid = 0; u32 mgen = 0; uint64_t mkey = 0;
    unsigned long long draws = 0, hits = 0, bad = 0;
    for (int i = 0; i < 400000; i++) {
        const int c = rand() % 100;
        if (c < 30) rsx_dispatch_method(&d, pkm_keyregs[(size_t)rand() % nk], (u32)(rand() % 3));
        else if (c < 80) rsx_dispatch_method(&d, pick_quiet(), (u32)rand());
        else if (c < 88) rsx_dispatch_method(&d, 0x1FF0, (u32)(rand() % 3));            /* loud, not a key register */
        else if (c < 92) rsx_dispatch_method(&d, 0x1E9C, (u32)(rand() % 8));            /* upload slot */
        else if (c < 98) rsx_dispatch_method(&d, 0x0B80 + (u32)(rand() % 4) * 4u, (u32)(rand() % 2));
        else if (c < 99) { const u32 w[8] = { (u32)(rand() % 2) }; rsx_dispatch_seed_transform_program(&d, w, 8); }
        if (rand() % 3) continue;
        /* a draw: get_pso's memo lookup */
        draws++;
        const uint64_t k = model_key(&d);
        if (valid && d.pso_gen == mgen) {
            hits++;
            if (k != mkey) { if (bad < 5) printf("[FAIL] step %d: memo hit but the key changed (last bump 0x%04X)\n", i, d.pso_gen_m); bad++; }
        }
        valid = 1; mgen = d.pso_gen; mkey = k;
    }
    printf("[test_pso_keymemo] replay: draws=%llu memo_hits=%llu stale_keys=%llu\n", draws, hits, bad);
    CHECK(bad == 0);
    CHECK(hits > draws / 20);   /* the memo must be useful at all: quiet stores between draws keep it */
}

static void classify(void)
{
    rsx_pkm_in a, b; memset(&a, 0, sizeof a);
    a.gen = 7; a.vp_start = 3; a.vp_instrs = 20; a.fp_loc = 0; a.fp_off = 0x1000; a.fp_size = 0x80; a.fp_units = 5;
    a.fp_hmode = 1; a.lay_on = 1; a.lay_mask = 0xF; a.lay_stride = 32; a.packed = 1; a.unnorm_mask = 1;
    a.unnorm_dim[0][0] = 640; a.unnorm_dim[0][1] = 360; a.pf = 0x1234; a.pv = 0x5678;
    CHECK(rsx_pkm_classify(&a, 0, &a, 1) == RSX_PKM_MISS_EMPTY);
    b = a; CHECK(rsx_pkm_classify(&a, 1, &b, 1) == RSX_PKM_HIT);
    CHECK(rsx_pkm_classify(&a, 1, &b, 0) == RSX_PKM_MISS_FP);                 /* bytes not proven equal */
    b = a; b.gen++;                 CHECK(rsx_pkm_classify(&a, 1, &b, 1) == RSX_PKM_MISS_GEN);
    b = a; b.fp_off += 0x100;       CHECK(rsx_pkm_classify(&a, 1, &b, 1) == RSX_PKM_MISS_FP);
    b = a; b.pf = 0x9999;           CHECK(rsx_pkm_classify(&a, 1, &b, 1) == RSX_PKM_MISS_FP);
    b = a; b.fp_hmode = 2;          CHECK(rsx_pkm_classify(&a, 1, &b, 1) == RSX_PKM_MISS_FP);
    b = a; b.vp_start = 4;          CHECK(rsx_pkm_classify(&a, 1, &b, 1) == RSX_PKM_MISS_VP);
    b = a; b.lay_stride = 16;       CHECK(rsx_pkm_classify(&a, 1, &b, 1) == RSX_PKM_MISS_LAYOUT);
    b = a; b.packed = 2;            CHECK(rsx_pkm_classify(&a, 1, &b, 1) == RSX_PKM_MISS_LAYOUT);
    b = a; b.unnorm_dim[0][1] = 720; CHECK(rsx_pkm_classify(&a, 1, &b, 1) == RSX_PKM_MISS_TEX);
    b = a; b.argb_remap[3] = 0xE4;  CHECK(rsx_pkm_classify(&a, 1, &b, 1) == RSX_PKM_MISS_TEX);
    b = a; b.shadow_zfunc[1] = 3;   CHECK(rsx_pkm_classify(&a, 1, &b, 1) == RSX_PKM_MISS_TEX);
    b = a; b.gamma_mask = 7ull << 33; CHECK(rsx_pkm_classify(&a, 1, &b, 1) == RSX_PKM_MISS_TEX);
    b = a; b.cube_mask = 1u << 16;  CHECK(rsx_pkm_classify(&a, 1, &b, 1) == RSX_PKM_MISS_TEX);
}

int main(void)
{
    printf("[test_pso_keymemo] %zu key registers from the sources, %zu quiet ranges\n",
           sizeof pkm_keyregs / sizeof pkm_keyregs[0], sizeof rsx_pkm_quiet / sizeof rsx_pkm_quiet[0]);
    semantics();
    coverage();
    replay();
    classify();
    if (fails) { printf("[test_pso_keymemo] FAIL (%d)\n", fails); return 1; }
    printf("[test_pso_keymemo] PASS\n");
    return 0;
}
