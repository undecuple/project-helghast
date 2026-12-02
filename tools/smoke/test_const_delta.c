/* Host test for KZ3 patch 2216 (KZ3_CONST_DELTA): vertex constant-buffer slots that hold only the constants the vertex
 * program reads, reuse of the last slot when none of them changed, and reuse of equal pixel-constant blocks.
 *
 * Part A: rsx_vp_const_use (rsx_vp_decompiler.c) against an independent scan of the decompiler's own HLSL output:
 *   every vp_c[N] the shader names is in the mask, any vp_c[(N + aX.c) & 511u] sets `indexed` (mask = all 512);
 *   synthetic programs (small constant set, one indexed source, no end bit, flow control) and 4000 random programs.
 * Part B: >= 30000 simulated draws through the real rsx_dispatch.c (constant uploads via rsx_dispatch_method, seeds,
 *   the a010-style direct store rsx_dsp_const_store), the real rsx_pso_memo.h (the used set comes from the memo, as in
 *   get_pso) and rsx_const_delta.h. Two frame-slot rings start with random (stale) bytes. At every draw the bytes at the
 *   draw's CBV offset, over the program's TRUE read set (the HLSL scan, not the mask under test; indexed = all 512) and
 *   the 32-byte tail, equal a full copy of the current constants; the pixel block at its offset equals the block a full
 *   upload writes (rows, zero padding, alpha_ref). Slots outside the read set differ from a full copy by design.
 * The shell script builds this file again against mutated sources (negative controls); each must FAIL.
 * No game data, no GPU. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "rsx_dispatch.h"
#include "rsx_vp_decompiler.h"
#include "rsx_fp_decompiler.h"
#include "rsx_pso_memo.h"
#include "rsx_const_delta.h"

#define M_VP_UPLOAD_CONST_ID 0x1EFCu
#define M_VP_UPLOAD_CONST    0x1F00u
#define BLOCK   8448u                      /* CB_BLOCK_ALIGNED: (512 + 2) * 16 rounded up to 256 */
#define SLOTS   24u
#define RING    (BLOCK * SLOTS)
#define PRING   (4096u)
#define NDRAWS  40000

static int fails;
#define CHECK(c, ...) do { if (!(c)) { if (fails++ < 12) { fprintf(stderr, "[FAIL] "); fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } } while (0)

static uint32_t rng = 2216u;
static uint32_t rnd(void) { rng = rng * 1664525u + 1013904223u; return rng >> 8; }

static void wr_le(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

/* One MOV-like instruction whose src0 is constant `c` (src0 type bits 0-1 come from D2[23:24]); flags: 1 = end,
 * 2 = indexed, 4 = scalar flow op (BRA 0x08) with a target of 0. */
static void instr(uint8_t* p, uint32_t c, int flags)
{
    uint32_t d0 = 0, d1 = 0, d2 = 0, d3 = 0;
    d1 |= (c & 0x3FFu) << 12;          /* const_src */
    d1 |= 1u << 22;                    /* vec op MOV */
    d2 |= 3u << 23;                    /* src0 type = constant */
    d3 |= 0xFu << 13;                  /* vec write mask xyzw */
    d0 |= 1u << 15;                    /* dst temp r1 */
    if (flags & 2) d3 |= 2u;
    if (flags & 4) d1 |= 0x08u << 27;
    if (flags & 1) d3 |= 1u;
    wr_le(p, d0); wr_le(p + 4, d1); wr_le(p + 8, d2); wr_le(p + 12, d3);
}

/* The read set of a program per its decompiled HLSL: every vp_c[N]; vp_c[( = indexed. Returns 0 when it cannot
 * decompile. The cbuffer declaration `float4 vp_c[512];` is skipped. */
static char hlsl[512 * 1024];
static unsigned g_hcov_cut, g_hcov_idx;   /* ld_cd_hlsl_covered rejections exercised */
static int hlsl_reads(const uint8_t* uc, uint32_t bytes, uint64_t m[8], int* indexed)
{
    memset(m, 0, 64); *indexed = 0;
    if (rsx_vp_decompile(uc, bytes, hlsl, (u32)sizeof hlsl) < 0) return 0;
    for (const char* p = hlsl; (p = strstr(p, "vp_c[")) != NULL; p += 5) {
        if (p >= hlsl + 7 && !strncmp(p - 7, "float4 ", 7)) continue;
        if (p[5] == '(') { *indexed = 1; continue; }
        const unsigned n = (unsigned)strtoul(p + 5, NULL, 10);
        if (n < 512) m[n >> 6] |= 1ull << (n & 63);
        else *indexed = 1;   /* out of range: treat as unknown */
    }
    if (*indexed) ld_cd_set_all(m);
    return 1;
}

static void check_vp(const char* name, const uint8_t* uc, uint32_t bytes)
{
    uint64_t mask[8], truth[8]; int idx = 0, tidx = 0;
    const int rc = rsx_vp_const_use(uc, bytes, mask, &idx);
    if (!hlsl_reads(uc, bytes, truth, &tidx)) return;
    CHECK(ld_cd_subset(truth, mask), "%s: the shader reads a constant the mask lacks", name);
    CHECK(!tidx || idx, "%s: indexed constant read but indexed=0", name);
    CHECK(rc >= 0 || (idx && ld_cd_popcount(mask) == 512), "%s: rc<0 without the all-512 fallback", name);
    /* verify mode's used-set check (ld_cd_hlsl_covered) on the same HLSL: passes the real mask, and catches a mask with
     * one read slot dropped and, for an indexed program, any mask short of all 512 */
    CHECK(ld_cd_hlsl_covered(hlsl, mask), "%s: ld_cd_hlsl_covered rejects the scanned mask", name);
    if (!tidx && ld_cd_popcount(truth)) {
        uint64_t cut[8]; memcpy(cut, truth, sizeof cut);
        for (unsigned w = 0; w < 8; w++) if (cut[w]) { cut[w] &= cut[w] - 1; break; }
        CHECK(!ld_cd_hlsl_covered(hlsl, cut), "%s: ld_cd_hlsl_covered misses a dropped read slot", name);
        g_hcov_cut++;
    }
    if (tidx) {
        uint64_t most[8]; ld_cd_set_all(most); most[7] &= ~(1ull << 63);
        CHECK(!ld_cd_hlsl_covered(hlsl, most), "%s: ld_cd_hlsl_covered accepts an indexed read without all 512", name);
        g_hcov_idx++;
    }
}

static void part_a(void)
{
    uint8_t uc[64 * 16];
    uint64_t m[8]; int idx;
    /* (a) constant sources only, small set */
    instr(uc, 4, 0); instr(uc + 16, 108, 0); instr(uc + 32, 300, 1);
    CHECK(rsx_vp_const_use(uc, 48, m, &idx) == 3 && !idx && ld_cd_popcount(m) == 3 &&
          (m[0] >> 4 & 1) && (m[108 >> 6] >> (108 & 63) & 1) && (m[300 >> 6] >> (300 & 63) & 1), "(a) small set");
    check_vp("(a)", uc, 48);
    /* const_src above 511 is masked like emit_src */
    instr(uc, 0x200u + 7u, 1);
    CHECK(rsx_vp_const_use(uc, 16, m, &idx) == 1 && !idx && ld_cd_popcount(m) == 1 && (m[0] >> 7 & 1), "const_src & 511");
    check_vp("(a2)", uc, 16);
    /* (b) one indexed source */
    instr(uc, 4, 0); instr(uc + 16, 20, 2); instr(uc + 32, 30, 1);
    CHECK(rsx_vp_const_use(uc, 48, m, &idx) == 3 && idx && ld_cd_popcount(m) == 512, "(b) indexed -> all 512");
    check_vp("(b)", uc, 48);
    /* (c) no end bit */
    instr(uc, 4, 0); instr(uc + 16, 5, 0);
    CHECK(rsx_vp_const_use(uc, 32, m, &idx) == -1 && idx && ld_cd_popcount(m) == 512, "(c) no end bit -> all 512");
    /* flow control: a BRA in the middle, the scan runs to the end bit */
    instr(uc, 9, 0); instr(uc + 16, 10, 4); instr(uc + 32, 11, 0); instr(uc + 48, 12, 1);
    CHECK(rsx_vp_const_use(uc, 64, m, &idx) == 4 && !idx && ld_cd_popcount(m) == 4, "flow program");
    check_vp("(flow)", uc, 64);
    /* random programs: random words, end bit only on the last instruction */
    for (int k = 0; k < 4000; k++) {
        const uint32_t n = 1 + rnd() % 24;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t w[4]; for (int j = 0; j < 4; j++) w[j] = rnd() ^ (rnd() << 12);
            if (rnd() % 3 == 0) w[2] |= 3u << 23;                   /* bias towards constant sources */
            if (rnd() % 4 == 0) w[1] = (w[1] & ~0xFFu) | 0xC0u;     /* src0 high bits */
            if (rnd() % 5) w[3] &= ~2u;                             /* mostly not indexed */
            if (rnd() % 3) w[1] &= ~(0x1Fu << 27);                  /* mostly no scalar op (fewer flow programs) */
            w[3] &= ~1u; if (i == n - 1) w[3] |= 1u;
            for (int j = 0; j < 4; j++) wr_le(uc + i * 16 + j * 4, w[j]);
        }
        char name[32]; snprintf(name, sizeof name, "random#%d", k);
        check_vp(name, uc, n * 16);
    }
    /* ld_cd_runs: gap 1 gives the exact set; gap 4 a superset whose extra slots lie in gaps < 4 */
    for (int k = 0; k < 2000; k++) {
        uint64_t u[8]; for (int i = 0; i < 8; i++) u[i] = (rnd() % 4 == 0) ? 0 : ((uint64_t)rnd() << 40 ^ (uint64_t)rnd() << 20 ^ rnd()) & ((uint64_t)rnd() << 32 | rnd());
        ld_cd_run r[256]; uint64_t got[8] = {0};
        uint32_t n = ld_cd_runs(u, 1, r);
        for (uint32_t i = 0; i < n; i++) for (uint32_t s = r[i].lo; s < r[i].hi; s++) got[s >> 6] |= 1ull << (s & 63);
        CHECK(!memcmp(got, u, 64), "runs gap 1 exact (case %d)", k);
        memset(got, 0, 64);
        n = ld_cd_runs(u, LD_CD_GAP, r);
        for (uint32_t i = 0; i < n; i++) {
            if (i) CHECK((uint32_t)(r[i].lo - r[i - 1].hi) >= LD_CD_GAP, "runs gap 4 separation");
            for (uint32_t s = r[i].lo; s < r[i].hi; s++) got[s >> 6] |= 1ull << (s & 63);
        }
        CHECK(ld_cd_subset(u, got), "runs gap 4 cover");
    }
}

/* ---- Part B: the draw simulation ---- */
#define NVP 7
typedef struct { uint8_t uc[64 * 16]; uint32_t bytes; uint64_t truth[8]; } vprog;
static vprog vps[NVP];
static rsx_pm pm;
static uint64_t fnv(const void* p, uint32_t n, uint64_t h)
{
    const uint8_t* b = (const uint8_t*)p;
    for (uint32_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; }
    return h;
}
static void make_vp(vprog* v, const uint32_t* cs, uint32_t n, int indexed_at)
{
    for (uint32_t i = 0; i < n; i++) instr(v->uc + i * 16, cs[i], (i == n - 1 ? 1 : 0) | ((int)i == indexed_at ? 2 : 0));
    v->bytes = n * 16;
    int idx; CHECK(hlsl_reads(v->uc, v->bytes, v->truth, &idx), "pool program does not decompile");
}

static uint8_t vring[2][RING], pring[2][PRING];

static void part_b(void)
{
    static const uint32_t a[] = { 0, 1, 2, 3, 108, 109, 110, 111 };                     /* camera user */
    static const uint32_t b[] = { 200, 201, 300 };                                       /* narrow */
    uint32_t c[40]; for (uint32_t i = 0; i < 32; i++) c[i] = i; c[32] = 108; c[33] = 200; c[34] = 201; c[35] = 300;
    c[36] = 301; c[37] = 302; c[38] = 400; c[39] = 111;                                  /* wide superset */
    static const uint32_t d[] = { 0, 50, 1 };                                            /* indexed (index on #1) */
    static const uint32_t e[] = { 205, 210, 215, 220 };                                  /* gaps of 4 */
    static const uint32_t f[] = { 302, 303 };                                            /* inside c only */
    static const uint32_t g[] = { 109 };
    make_vp(&vps[0], a, 8, -1); make_vp(&vps[1], b, 3, -1); make_vp(&vps[2], c, 40, -1);
    make_vp(&vps[3], d, 3, 1); make_vp(&vps[4], e, 4, -1); make_vp(&vps[5], f, 2, -1); make_vp(&vps[6], g, 1, -1);
    for (int r = 0; r < 2; r++) { for (uint32_t i = 0; i < RING; i++) vring[r][i] = (uint8_t)rnd(); for (uint32_t i = 0; i < PRING; i++) pring[r][i] = (uint8_t)rnd(); }

    static rsx_dispatch dsp;
    rsx_dispatch_init(&dsp, NULL);
    rsx_pm_init(&pm, 16, 0);
    ld_cd cd; ld_cd_invalidate(&cd);
    static ld_cd_pcb pcb; pcb.valid = 0;
    uint32_t pgen = 0, cur = 0, used = 0, pused = 0, vpi = 0;
    int memo_on = 1;
    float tail[8] = {1, 1, 1, 0, 0, 0, 0, 0};
    static rsx_fp_constant_block fpc;   /* the pixel inline constants */
    fpc.count = 2; for (uint32_t i = 0; i < 8; i++) for (int j = 0; j < 4; j++) fpc.values[i][j] = rnd();
    float alpha = 0.5f;
    long vreuse = 0, vpart = 0, vfull = 0, preuse = 0, pcopy = 0, bad_v = 0, bad_p = 0;
    static const uint32_t hot[] = { 0, 1, 2, 3, 7, 31, 50, 108, 109, 110, 111, 200, 201, 205, 215, 300, 301, 302, 303, 400, 450 };
    for (int i = 0; i < NDRAWS; i++) {
        const uint32_t act = rnd() % 100;
        if (act < 14) {                                    /* a burst that changes values */
            const uint32_t id = hot[rnd() % (sizeof hot / sizeof hot[0])], n = 1 + rnd() % 8;
            rsx_dispatch_method(&dsp, M_VP_UPLOAD_CONST_ID, id);
            for (uint32_t w = 0; w < n; w++) rsx_dispatch_method(&dsp, M_VP_UPLOAD_CONST + w * 4, 0x3F800000u + (rnd() % 5));
        } else if (act < 20) {                             /* the value already stored: no dirty bit */
            const uint32_t id = hot[rnd() % (sizeof hot / sizeof hot[0])];
            rsx_dispatch_method(&dsp, M_VP_UPLOAD_CONST_ID, id);
            rsx_dispatch_method(&dsp, M_VP_UPLOAD_CONST + (rnd() % 4) * 4, dsp.constants[id][0]);
        } else if (act < 25) {                             /* a010 camera repair: direct store of 108..111 */
            const uint32_t base = rnd();
            for (uint32_t k = 0; k < 16; k++) rsx_dsp_const_store(&dsp, 108 + k / 4, k % 4, base + k);
            dsp.const_gen++;
        } else if (act < 30) {
            tail[rnd() % 8] = (float)(rnd() % 3);
        } else if (act < 31) {
            static uint32_t w[2048]; for (int k = 0; k < 2048; k++) w[k] = rnd();
            rsx_dispatch_seed_transform_constants(&dsp, w, (rnd() % 2) ? 64 : 2048);
        } else if (act < 45) {
            vpi = rnd() % NVP;                             /* VP switch */
        } else if (act < 47) {                             /* frame-slot swap + cursor reset */
            cur ^= 1; used = 0; ld_cd_invalidate(&cd); pused = 0; pgen++;
        } else if (act < 49) {
            used = 0; ld_cd_invalidate(&cd);               /* vertex-constant ring recycle */
        } else if (act < 55) {                             /* pixel constants change */
            fpc.count = rnd() % 6; for (uint32_t k = 0; k < fpc.count; k++) fpc.values[k][rnd() % 4] = rnd() % 3;
        } else if (act < 60) {
            alpha = (float)(rnd() % 3) * 0.25f;            /* alpha_ref change */
        } else if (act < 61) {
            memo_on = !memo_on;                            /* LD_PSO_MEMO_N=0: no used set */
        }
        /* --- the draw: get_pso's part --- */
        const vprog* vp = &vps[vpi];
        int known = 0; uint64_t cm[8];
        if (memo_on) {
            const rsx_pm_vp* pv = rsx_pm_vp_get(&pm, vp->uc, vpi * 64u, vp->bytes, fnv);
            if (pv && pv->instrs && !pv->cidx) { memcpy(cm, pv->cmask, sizeof cm); known = 1; }
        }
        static const uint64_t all[8] = { ~0ull, ~0ull, ~0ull, ~0ull, ~0ull, ~0ull, ~0ull, ~0ull };
        const uint64_t* use = known ? cm : all;
        /* --- the vertex ring plan and ld_cd_vertex --- */
        if (used + BLOCK > RING) { used = 0; ld_cd_invalidate(&cd); }
        const uintptr_t ring = (uintptr_t)vring[cur];
        uint32_t slot;
        if (known && ld_cd_can_reuse(&cd, ring, used, BLOCK, use, dsp.const_dirty, tail)) { slot = cd.off; vreuse++; }
        else {
            uint64_t written[8];
            uint8_t* dst = vring[cur] + used;
            if (known) { ld_cd_fill(dst, dsp.constants, use, LD_CD_GAP, tail, written); vpart++; }
            else { memcpy(dst, dsp.constants, 512 * 16); memcpy(dst + 512 * 16, tail, 32); ld_cd_set_all(written); vfull++; }
            ld_cd_filled(&cd, ring, used, written, tail);
            ld_cd_clear(dsp.const_dirty);
            slot = used; used += BLOCK;
        }
        int ok = !memcmp(vring[cur] + slot + 512 * 16, tail, 32);
        for (uint32_t s = 0; s < 512 && ok; s++)
            if ((vp->truth[s >> 6] >> (s & 63) & 1) && memcmp(vring[cur] + slot + s * 16, dsp.constants[s], 16)) ok = 0;
        if (!ok && bad_v++ < 4) fprintf(stderr, "[FAIL] draw %d vp %u: CBV bytes differ from a full copy over the read set\n", i, vpi);
        /* --- ld_upload_pixel_constants --- */
        const uint32_t vs = fpc.count ? fpc.count : 1u, db = (vs + 1u) * 16u;
        uint32_t poff;
        if (ld_cd_pcb_can_reuse(&pcb, (uintptr_t)pring[cur], pgen, db, fpc.count, fpc.values, alpha)) { poff = pcb.off; preuse++; }
        else {
            uint32_t off = 0, alloc = 0;
            int plan = rsx_fp_constant_ring_plan(pused, PRING, db, &off, &alloc);
            if (plan == 0) { pused = 0; pgen++; plan = rsx_fp_constant_ring_plan(pused, PRING, db, &off, &alloc); }
            CHECK(plan == 1, "pixel ring plan failed");
            uint8_t* p = pring[cur] + off;
            memset(p, 0, db);
            if (fpc.count) memcpy(p, fpc.values, fpc.count * 16u);
            memcpy(p + vs * 16u, &alpha, sizeof alpha);
            ld_cd_pcb_filled(&pcb, (uintptr_t)pring[cur], pgen, off, db, fpc.count, fpc.values, alpha);
            pused += alloc; poff = off; pcopy++;
        }
        uint8_t want[(8 + 1) * 16];
        memset(want, 0, db);
        if (fpc.count) memcpy(want, fpc.values, fpc.count * 16u);
        memcpy(want + vs * 16u, &alpha, sizeof alpha);
        if (memcmp(pring[cur] + poff, want, db) && bad_p++ < 4) fprintf(stderr, "[FAIL] draw %d: pixel block differs from a full upload\n", i);
    }
    printf("[test_const_delta] draws=%d vreuse=%ld vpart=%ld vfull=%ld pcb_reuse=%ld pcb_copy=%ld bad_vertex=%ld bad_pixel=%ld\n",
           NDRAWS, vreuse, vpart, vfull, preuse, pcopy, bad_v, bad_p);
    CHECK(bad_v == 0 && bad_p == 0, "simulated draws read stale constants (vertex %ld, pixel %ld)", bad_v, bad_p);
    CHECK(vreuse > 1000 && vpart > 1000 && vfull > 100 && preuse > 1000 && pcopy > 1000, "the run did not exercise every path");
}

int main(void)
{
    part_a();
    part_b();
    CHECK(g_hcov_cut > 0 && g_hcov_idx > 0, "ld_cd_hlsl_covered rejection paths not exercised (cut=%u idx=%u)", g_hcov_cut, g_hcov_idx);
    printf("[test_const_delta] hlsl_covered: dropped-slot rejections=%u indexed rejections=%u\n", g_hcov_cut, g_hcov_idx);
    if (fails) { printf("[test_const_delta] FAIL (%d checks)\n", fails); return 1; }
    printf("[test_const_delta] all checks passed\n");
    return 0;
}
