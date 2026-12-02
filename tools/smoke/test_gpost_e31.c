/* Host test for KZ3 patch 2237 (KZ3_GPOST_E31): the S36 Upsample-over on the GPU.
 *
 * 1. Model: rsx_gpost_e31.h's per-pixel model (rsx_e31_pixel, the C twin of RSX_E31_HLSL, global coordinates, clamped source
 *    reads) against a per-tile SPU reference (spu_ref below; it shares the G9 edge and odd-th origin ASSUMPTIONs): for each S36 tile, fill an LS-style source tile
 *    with a one-pixel border (image edge replicated, interior borders from the neighbours), run K-U3 (pairs of output rows
 *    through K-U1, (3*h0+h1)>>4, odd Ho copies row Ho-2 into Ho-1; spu-native-specs.md s.10.2/10.3), then K-U4 0x4DD0 with
 *    A = the upsampled tile and B = the destination tile (s.10.4). Random images, an alpha sweep (every up.byte0 0..255
 *    against destination bytes 0 and 255), partitions 160x60 / 80x120 / 320x30 / 640x15 (odd th) at 1280x720 and small
 *    images 64x48, 16x6, 24x5 with several tilings. Pass = 0 differing bytes. rsx_e31_apply_cpu (the mode-1 CPU fallback)
 *    must equal the per-pixel model.
 * 2. Frame association (rsx_e31_note_flip / rsx_e31_note_copy / rsx_e31_take): claim F is taken at bind F whether the copy
 *    comes before or after it (GPU); a claim of an earlier frame is not (NONE, counted as missed); a claim without a copy is
 *    NOSNAP while guest idx0 is current and CHAIN after a GPU over; a bind without a claim after a GPU over is HOLD; a second
 *    copy to another destination keeps idx0's snapshot; a second bind is DONE; a lapped ring is LOST. The output's views:
 *    one slot per remap and frame.
 * 3. Claim words and reject reasons: RSX_E31_W_* (runtime) == KZ3_E31_W_* (port/spu/kz3_gpost.h).
 * 4. Verify counters: rsx_e31_compare_row counts and classifies injected mismatches.
 * 5. The HLSL string carries the model's key expressions.
 * Negative controls (tools/smoke/test_gpost_e31.sh): mutated copies of rsx_gpost_e31.h must make this program fail. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rsx_gpost_e31.h"
#include "kz3_gpost.h"

static int fails;
#define CHECK(c, ...)                                                                                                  \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            fails++;                                                                                                   \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

static uint32_t rs = 0x2237u;
static uint32_t rnd(void)
{
    rs = rs * 1664525u + 1013904223u;
    return rs >> 8;
}

/* ---- the per-tile SPU reference ----
 * Independent of the model in its structure (LS tiles with a border, K-U1 row pairs, K-U3 odd tail, K-U4), NOT in two
 * ASSUMPTIONs it shares with the model: the image border is replicated (G9) and an odd-th tile's source origin is y0>>1.
 * re/spu_post/check_ovl227.py covers the kernels and the 0x4B88 driver only, not the framework that fills the border, so
 * these two are checked only by a mode-2 run (cls{img_edge,seam_row}); the noedge and oddrow controls below prove the
 * model equals this reference, not that it equals the SPU. */
/* K-U1 0x52C0: two output rows from LS source rows -1, 0, +1 (border columns -1 and Wn/2 present in LS) */
static void ku1(uint8_t* d, uint32_t dp, const uint8_t* s, uint32_t sp, uint32_t wn)
{
    for (int oy = 0; oy < 2; oy++)
        for (uint32_t o = 0; o < wn; o++) {
            const int q = (int)(o >> 1), nb = (o & 1u) ? q + 1 : q - 1;
            const uint8_t* r0 = s;
            const uint8_t* rv = oy ? s + sp : s - sp;
            for (int c = 0; c < 4; c++) {
                const uint32_t h0 = 3u * r0[q * 4 + c] + r0[nb * 4 + c];
                const uint32_t hv = 3u * rv[q * 4 + c] + rv[nb * 4 + c];
                d[(size_t)oy * dp + o * 4u + (uint32_t)c] = (uint8_t)((3u * h0 + hv) >> 4);
            }
        }
}
/* K-U4 0x4DD0: A in place over B */
static void ku4(uint8_t* a, const uint8_t* b, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t k = 256u - a[i * 4u];
        for (int c = 0; c < 4; c++) {
            uint32_t v = a[i * 4u + (uint32_t)c] + ((b[i * 4u + (uint32_t)c] * k) >> 8);
            a[i * 4u + (uint32_t)c] = (uint8_t)(v > 255u ? 255u : v);
        }
    }
}
/* the whole S36 pass, tile by tile, into out (W*4 per row) */
static void spu_ref(const uint8_t* up, uint32_t upp, uint32_t SW, uint32_t SH, const uint8_t* dst, uint32_t dstp,
                    uint32_t W, uint32_t H, uint32_t tw, uint32_t th, uint8_t* out)
{
    const uint32_t cols = W / tw, rows = H / th;
    const uint32_t lw = tw / 2u + 2u, lh = th / 2u + 2u, lsp = lw * 4u; /* LS source tile with the border */
    uint8_t* ls = (uint8_t*)malloc((size_t)lsp * lh);
    uint8_t* a = (uint8_t*)malloc((size_t)tw * 4u * th);
    for (uint32_t row = 0; row < rows; row++)
        for (uint32_t col = 0; col < cols; col++) {
            const int x0 = (int)(col * tw), y0 = (int)(row * th), sx0 = x0 / 2, sy0 = y0 >> 1;
            for (uint32_t ly = 0; ly < lh; ly++)
                for (uint32_t lx = 0; lx < lw; lx++) {
                    int gx = sx0 - 1 + (int)lx, gy = sy0 - 1 + (int)ly;
                    if (gx < 0) gx = 0;
                    if (gy < 0) gy = 0;
                    if (gx >= (int)SW) gx = (int)SW - 1;
                    if (gy >= (int)SH) gy = (int)SH - 1;
                    memcpy(ls + (size_t)ly * lsp + lx * 4u, up + (size_t)gy * upp + (size_t)gx * 4u, 4);
                }
            /* K-U3 0x4B88 */
            const uint32_t dp = tw * 4u;
            for (uint32_t i = 0; i < th / 2u; i++)
                ku1(a + (size_t)i * 2u * dp, dp, ls + (size_t)(i + 1u) * lsp + 4u, lsp, tw);
            if (th & 1u) memcpy(a + (size_t)(th - 1u) * dp, a + (size_t)(th - 2u) * dp, dp);
            /* K-U4 per row against the destination tile, then the tile is stored */
            for (uint32_t y = 0; y < th; y++) {
                ku4(a + (size_t)y * dp, dst + (size_t)(y0 + (int)y) * dstp + (size_t)x0 * 4u, tw);
                memcpy(out + (size_t)(y0 + (int)y) * W * 4u + (size_t)x0 * 4u, a + (size_t)y * dp, dp);
            }
        }
    free(ls);
    free(a);
}

static uint64_t run_case(const char* tag, uint32_t W, uint32_t H, uint32_t tw, uint32_t th, int pattern)
{
    const uint32_t SW = W / 2u, SH = (H + 1u) / 2u, upp = SW * 4u + 16u, dstp = W * 4u + 32u; /* padded pitches */
    uint8_t* up = (uint8_t*)malloc((size_t)upp * SH);
    uint8_t* dst = (uint8_t*)malloc((size_t)dstp * H);
    uint8_t* ref = (uint8_t*)malloc((size_t)W * 4u * H);
    for (size_t i = 0; i < (size_t)upp * SH; i++) up[i] = (uint8_t)rnd();
    for (size_t i = 0; i < (size_t)dstp * H; i++) dst[i] = (uint8_t)rnd();
    if (pattern == 1) { /* alpha sweep: up.byte0 = every value, dst 0 or 255 */
        for (uint32_t y = 0; y < SH; y++)
            for (uint32_t x = 0; x < SW; x++) {
                uint8_t* p = up + (size_t)y * upp + x * 4u;
                const uint8_t v = (uint8_t)((x + y * SW) & 255u);
                p[0] = p[1] = p[2] = p[3] = v; /* flat-ish: the upsample of a flat area keeps the value */
            }
        for (uint32_t y = 0; y < H; y++)
            for (uint32_t x = 0; x < W; x++) memset(dst + (size_t)y * dstp + x * 4u, ((x / 2u + y) & 1u) ? 255 : 0, 4);
    }
    spu_ref(up, upp, SW, SH, dst, dstp, W, H, tw, th, ref);
    uint64_t diff = 0;
    int shown = 0;
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++) {
            uint8_t o[4];
            rsx_e31_pixel(up, upp, SW, SH, th, x, y, dst + (size_t)y * dstp + x * 4u, o);
            for (int c = 0; c < 4; c++)
                if (o[c] != ref[(size_t)y * W * 4u + x * 4u + (uint32_t)c]) {
                    diff++;
                    if (shown++ < 3)
                        printf("  %s: (%u,%u) byte %d model %u spu %u\n", tag, x, y, c, o[c],
                               ref[(size_t)y * W * 4u + x * 4u + (uint32_t)c]);
                }
        }
    /* the in-place CPU fallback equals the per-pixel model (= the SPU reference when the line above passed) */
    uint8_t* inpl = (uint8_t*)malloc((size_t)dstp * H);
    memcpy(inpl, dst, (size_t)dstp * H);
    rsx_e31_apply_cpu(inpl, dstp, W, H, up, upp, SW, SH, th);
    uint64_t dcpu = 0;
    for (uint32_t y = 0; y < H; y++)
        if (memcmp(inpl + (size_t)y * dstp, ref + (size_t)y * W * 4u, (size_t)W * 4u)) dcpu++;
    CHECK(dcpu == 0, "%s: CPU fallback differs from the SPU reference on %llu rows", tag, (unsigned long long)dcpu);
    CHECK(diff == 0, "%s: model differs from the SPU reference in %llu bytes", tag, (unsigned long long)diff);
    printf("  %s %ux%u tile %ux%u%s: %llu differing bytes\n", tag, W, H, tw, th, pattern ? " (alpha sweep)" : "",
           (unsigned long long)diff);
    free(up);
    free(dst);
    free(ref);
    free(inpl);
    return diff + dcpu;
}

static void test_model(void)
{
    printf("model vs per-tile SPU reference\n");
    static const uint32_t part[][2] = {{160, 60}, {80, 120}, {320, 30}, {640, 15}};
    for (unsigned i = 0; i < 4; i++) run_case("720p", 1280, 720, part[i][0], part[i][1], 0);
    run_case("720p", 1280, 720, 160, 60, 1);
    run_case("720p", 1280, 720, 640, 15, 1);
    static const uint32_t sm[][4] = {{64, 48, 8, 6}, {64, 48, 16, 8}, {64, 48, 32, 3}, {64, 48, 64, 48}, {16, 6, 8, 2},
                                     {16, 6, 16, 3}, {16, 6, 8, 6},   {24, 5, 8, 5},   {24, 5, 24, 5}};
    for (unsigned i = 0; i < sizeof sm / sizeof sm[0]; i++) {
        run_case("small", sm[i][0], sm[i][1], sm[i][2], sm[i][3], 0);
        run_case("small", sm[i][0], sm[i][1], sm[i][2], sm[i][3], 1);
    }
    /* the over itself on every alpha against 0 and 255 (a=0: sum clamp; a=255: out = up + (b>>8) = up) */
    uint64_t bad = 0;
    for (uint32_t a0 = 0; a0 < 256; a0++)
        for (uint32_t bv = 0; bv < 2; bv++) {
            uint8_t a[4] = {(uint8_t)a0, (uint8_t)(255u - a0), 200, (uint8_t)a0}, b[4], o[4], r[4];
            memset(b, bv ? 255 : 0, 4);
            rsx_e31_over(a, b, o);
            memcpy(r, a, 4);
            ku4(r, b, 1);
            if (memcmp(o, r, 4)) bad++;
        }
    CHECK(bad == 0, "over: %llu of 512 alpha cases differ from K-U4", (unsigned long long)bad);
}

static void test_assoc(void)
{
    printf("frame association\n");
    static rsx_e31_ring r;
    rsx_e31_assoc a;
    memset(&r, 0, sizeof r);
    memset(&a, 0, sizeof a);
    uint32_t w[RSX_E31_W_N], out[RSX_E31_W_N];
    uint32_t seq = 0;
    const uint32_t IDX0 = 0x01310400u, OTHER = 0x02000000u;
#define CLAIM()                                                                                                        \
    do {                                                                                                               \
        memset(w, 0, sizeof w);                                                                                        \
        w[RSX_E31_W_SEQ] = ++seq;                                                                                      \
        w[RSX_E31_W_DST_EA] = IDX0;                                                                                    \
        rsx_e31_publish(&r, w);                                                                                        \
    } while (0)
#define FLIP() rsx_e31_note_flip(&a, &r)
    /* frame 10: copy, then the runner claims, then the bind: GPU */
    CHECK(rsx_e31_note_copy(&a, 10, IDX0) == 1, "first copy of a frame is snapshot");
    CLAIM();
    CHECK(rsx_e31_take(&a, &r, 10, out) == RSX_E31_T_GPU && out[RSX_E31_W_SEQ] == 1,
          "claim after copy F is taken at bind F");
    CHECK(rsx_e31_take(&a, &r, 10, out) == RSX_E31_T_DONE, "second bind of frame F: DONE");
    FLIP();
    /* frame 11: the claim of frame 11 comes, no idx0 bind happens in frame 11 (it stays unhandled) */
    rsx_e31_note_copy(&a, 11, IDX0);
    CLAIM();
    FLIP();
    /* frame 12: copy, no claim (S36 ran on the SPU): the old claim of frame 11 must NOT be taken */
    rsx_e31_note_copy(&a, 12, IDX0);
    CHECK(rsx_e31_take(&a, &r, 12, out) == RSX_E31_T_NONE, "a claim of an earlier frame is not frame F's");
    FLIP();
    /* frame 13: the claim comes BEFORE the copy in the stream: still frame 13's (no copy-order assumption) */
    CLAIM();
    rsx_e31_note_copy(&a, 13, IDX0);
    CHECK(rsx_e31_take(&a, &r, 13, out) == RSX_E31_T_GPU && out[RSX_E31_W_SEQ] == seq,
          "claim before the copy of F: GPU");
    CHECK(a.missed == 1, "the never-taken claim of frame 11 is counted as missed (%llu)", (unsigned long long)a.missed);
    FLIP();
    /* frame 14: claim, the only copy went elsewhere, guest idx0 current: NOSNAP (CPU fallback) */
    rsx_e31_note_copy(&a, 14, OTHER);
    CLAIM();
    CHECK(rsx_e31_take(&a, &r, 14, out) == RSX_E31_T_NOSNAP, "claim F, snapshot of another destination: NOSNAP");
    FLIP();
    /* frame 15: claim without any copy this frame, guest idx0 current: NOSNAP */
    CLAIM();
    CHECK(rsx_e31_take(&a, &r, 15, out) == RSX_E31_T_NOSNAP, "claim F, no copy in F: NOSNAP");
    FLIP();
    /* frame 16: idx0 copy, a claim, then a SECOND whole-surface copy to another destination before the bind: the idx0
     * snapshot stays and the claim is taken (regression case: the second copy used to drop the over) */
    CHECK(rsx_e31_note_copy(&a, 16, IDX0) == 1, "idx0 copy snapshot");
    CLAIM();
    CHECK(rsx_e31_note_copy(&a, 16, OTHER) == 0, "a later copy to another destination keeps idx0's snapshot");
    CHECK(rsx_e31_take(&a, &r, 16, out) == RSX_E31_T_GPU, "claim F after a second copy: GPU");
    CHECK(a.recopy == 1 && a.kept == 1, "recopy %llu kept %llu", (unsigned long long)a.recopy,
          (unsigned long long)a.kept);
    FLIP();
    /* frame 17: a re-copy to idx0 after the claim replaces the snapshot (newer bytes of the same destination) */
    rsx_e31_note_copy(&a, 17, IDX0);
    CLAIM();
    CHECK(rsx_e31_note_copy(&a, 17, IDX0) == 1, "a re-copy to idx0 is snapshot again");
    CHECK(rsx_e31_take(&a, &r, 17, out) == RSX_E31_T_GPU, "claim F after a re-copy to idx0: GPU");
    FLIP();
    /* frame 18: copy then a claim, but the ring lapped (5 more claims) before the read: newest is still taken */
    rsx_e31_note_copy(&a, 18, IDX0);
    for (int i = 0; i < 5; i++) CLAIM();
    CHECK(rsx_e31_take(&a, &r, 18, out) == RSX_E31_T_GPU && out[RSX_E31_W_SEQ] == seq, "newest claim after a lap");
    FLIP();
    /* a torn slot reads as LOST */
    rsx_e31_note_copy(&a, 19, IDX0);
    CLAIM();
    r.slot_seq[seq % RSX_E31_SLOTS] = 0; /* the writer is mid-copy */
    CHECK(rsx_e31_take(&a, &r, 19, out) == RSX_E31_T_LOST, "slot being written: LOST");
    FLIP();
    /* no claim ever: NONE */
    static rsx_e31_ring r0;
    rsx_e31_assoc a0;
    memset(&a0, 0, sizeof a0);
    rsx_e31_note_copy(&a0, 1, IDX0);
    CHECK(rsx_e31_take(&a0, &r0, 1, out) == RSX_E31_T_NONE, "no claim: NONE");

    printf("idx0 state after a GPU over (mode 1)\n");
    /* frame 20: GPU over; the caller notes the output: guest idx0 is stale from now on */
    rsx_e31_note_copy(&a, 20, IDX0);
    CLAIM();
    CHECK(rsx_e31_take(&a, &r, 20, out) == RSX_E31_T_GPU, "frame 20 GPU");
    rsx_e31_note_out(&a, IDX0);
    FLIP();
    /* frame 21: no copy, the post chain still runs and claims: the base is the previous output (CHAIN), not guest idx0 */
    CLAIM();
    CHECK(rsx_e31_take(&a, &r, 21, out) == RSX_E31_T_CHAIN, "claim without a copy after a GPU over: CHAIN");
    rsx_e31_note_out(&a, IDX0);
    FLIP();
    /* frame 22: no copy, no claim: the idx0 bind gets the held output (guest idx0 lacks the over) */
    CHECK(rsx_e31_take(&a, &r, 22, out) == RSX_E31_T_HOLD, "no claim, no copy after a GPU over: HOLD");
    CHECK(rsx_e31_take(&a, &r, 22, out) == RSX_E31_T_DONE, "second bind after HOLD: DONE");
    FLIP();
    /* frame 23: a copy to another destination does not make guest idx0 current */
    rsx_e31_note_copy(&a, 23, OTHER);
    CHECK(rsx_e31_take(&a, &r, 23, out) == RSX_E31_T_HOLD, "copy elsewhere keeps HOLD");
    FLIP();
    /* frame 24: the copy rewrites guest idx0 whole: current again, a frame without a claim binds guest idx0 */
    rsx_e31_note_copy(&a, 24, IDX0);
    CHECK(!a.out_valid, "a copy to idx0 makes guest idx0 current");
    CHECK(rsx_e31_take(&a, &r, 24, out) == RSX_E31_T_NONE, "after the copy: NONE");
    FLIP();
    /* frame 25: claim without a copy while guest idx0 is current: NOSNAP (CPU in place is right then) */
    CLAIM();
    CHECK(rsx_e31_take(&a, &r, 25, out) == RSX_E31_T_NOSNAP, "guest current, no copy: NOSNAP");
#undef FLIP
#undef CLAIM
}

/* the output's views: one per remap and frame (regression case: a second bind with another remap got the first one's view) */
static void test_views(void)
{
    printf("output views per remap\n");
    rsx_e31_views v;
    memset(&v, 0, sizeof v);
    int b = 0;
    const uint32_t s0 = rsx_e31_view_slot(&v, 5, 0xAAE4u, &b);
    CHECK(b == 1, "first remap builds its view");
    const uint32_t s1 = rsx_e31_view_slot(&v, 5, 0xAA00u, &b);
    CHECK(b == 1 && s1 != s0, "a second remap in the frame gets its own slot (%u vs %u)", s1, s0);
    CHECK(rsx_e31_view_slot(&v, 5, 0xAAE4u, &b) == s0 && b == 0, "the first remap again: same slot, no rebuild");
    CHECK(rsx_e31_view_slot(&v, 6, 0xAA00u, &b) == 0 && b == 1, "a new frame starts the slots over");
    /* 16 distinct remaps in one frame: 16 distinct slots, no overflow */
    memset(&v, 0, sizeof v);
    uint32_t seen = 0;
    for (uint32_t i = 0; i < RSX_E31_VIEWS; i++) seen |= 1u << rsx_e31_view_slot(&v, 7, 0x1000u + i, &b);
    CHECK(seen == 0xFFFFu && v.overflow == 0, "16 remaps, 16 slots (mask 0x%X, overflow %llu)", seen,
          (unsigned long long)v.overflow);
    rsx_e31_view_slot(&v, 7, 0x2000u, &b);
    CHECK(v.overflow == 1 && b == 1, "a 17th remap is counted as overflow");
}

static void test_words(void)
{
    printf("claim words\n");
#define EQ(x) {#x, (int)RSX_E31_##x, (int)KZ3_E31_##x}
    static const struct {
        const char* n;
        int rsx, kz3;
    } tab[] = {
        EQ(W_SEQ),     EQ(W_MODE),   EQ(W_DST_EA),  EQ(W_DST_PITCH),  EQ(W_UP_EA),    EQ(W_UP_PITCH),
        EQ(W_W),       EQ(W_H),      EQ(W_SW),      EQ(W_SH),         EQ(W_TW),       EQ(W_TH),
        EQ(W_COLS),    EQ(W_ROWS),   EQ(W_BATCH),   EQ(W_N),          EQ(REJ_NOLIST), EQ(REJ_NO100),
        EQ(REJ_PARSE), EQ(REJ_SIZE), EQ(REJ_AAOFF), EQ(REJ_NOTREADY), EQ(REJ_N),
    };
#undef EQ
    for (unsigned i = 0; i < sizeof tab / sizeof tab[0]; i++)
        CHECK(tab[i].rsx == tab[i].kz3, "%s: rsx_gpost_e31.h %d vs kz3_gpost.h %d", tab[i].n, tab[i].rsx, tab[i].kz3);
}

static void test_verify_counters(void)
{
    printf("verify counters\n");
    rsx_e31_stats st;
    memset(&st, 0, sizeof st);
    const uint32_t W = 64, H = 48, tw = 16, th = 6;
    uint8_t g[64 * 4], s[64 * 4];
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t i = 0; i < W * 4u; i++) g[i] = s[i] = (uint8_t)(i * 7u + y);
        if (y == 0) {
            g[5 * 4 + 1] ^= 3;
        } /* image edge (row 0) */
        if (y == 6) {
            g[20 * 4 + 2] ^= 0x10;
        } /* seam row (ty == 0) at an interior column */
        if (y == 9) {
            g[16 * 4 + 0] ^= 1;
            g[16 * 4 + 3] ^= 1;
        } /* seam column (tx == 0), one pixel, two bytes */
        if (y == 20) {
            g[21 * 4 + 2] ^= 0x80;
        } /* interior */
        rsx_e31_compare_row(&st, g, s, y, W, H, tw, th);
    }
    CHECK(st.compared_bytes == (uint64_t)W * 4u * H, "compared %llu", (unsigned long long)st.compared_bytes);
    CHECK(st.mismatched_bytes == 5 && st.mm_px == 4, "mismatched bytes %llu px %llu",
          (unsigned long long)st.mismatched_bytes, (unsigned long long)st.mm_px);
    CHECK(st.cls[RSX_E31_CLS_IMG_EDGE] == 1 && st.cls[RSX_E31_CLS_SEAM_ROW] == 1 && st.cls[RSX_E31_CLS_SEAM_COL] == 1 &&
              st.cls[RSX_E31_CLS_INTERIOR] == 1,
          "classes %llu/%llu/%llu/%llu", (unsigned long long)st.cls[0], (unsigned long long)st.cls[1],
          (unsigned long long)st.cls[2], (unsigned long long)st.cls[3]);
    CHECK(st.max_diff == 0x80 && st.have_first && st.first_x == 5 && st.first_y == 0 && st.first_byte == 1,
          "max_diff %u first (%u,%u,%u)", st.max_diff, st.first_x, st.first_y, st.first_byte);
    char line[1024];
    uint32_t c[RSX_E31_W_N] = {0};
    c[RSX_E31_W_TW] = 160;
    c[RSX_E31_W_TH] = 60;
    c[RSX_E31_W_COLS] = 8;
    c[RSX_E31_W_ROWS] = 12;
    rsx_e31_format(&st, 2, c, line, (int)sizeof line);
    CHECK(strstr(line, "[gpost-e31] mode=2 ") && strstr(line, "mismatched_bytes=5 ") &&
              strstr(line, "cls{interior=1,img_edge=1,seam_row=1,seam_col=1}") &&
              strstr(line, "tw=160 th=60 cols=8 rows=12"),
          "line '%s'", line);
}

static void test_hlsl(void)
{
    printf("HLSL string\n");
    static const char src[] = RSX_E31_HLSL;
    static const char* const need[] = {
        "uint4 up = (3u * h0 + h1) >> 4;",
        "uint4 h0 = 3u * X(q, sy) + X(nb, sy);",
        "uint4 h1 = 3u * X(q, sy + ov) + X(nb, sy + ov);",
        "uint4 d0 = dsts.Load(int3(x, y, 0)); uint4 d = FL != 0u ? d0 : d0.wxyz;",
        "outp[int2(x, y)] = min(up + ((d * (256u - up.x)) >> 8), 255u);",
        "if ((TH & 1u) != 0u && TH > 1u && ty == TH - 1u) ty = ty - 1u;",
        "int sy = (int)(y0 >> 1) + (int)(ty >> 1); int ov = (ty & 1u) != 0u ? 1 : -1;",
        "int q = (int)(x >> 1); int nb = (x & 1u) != 0u ? q + 1 : q - 1;",
        "clamp(x, 0, (int)SW - 1), clamp(y, 0, (int)SH - 1)",
    };
    for (unsigned i = 0; i < sizeof need / sizeof need[0]; i++)
        CHECK(strstr(src, need[i]) != NULL, "HLSL lacks '%s'", need[i]);
    CHECK(strstr(src, "GetDimensions") == NULL, "HLSL must not use GetDimensions (Wine d3dcompiler)");
}

int main(void)
{
    test_words();
    test_model();
    test_assoc();
    test_views();
    test_verify_counters();
    test_hlsl();
    printf(fails ? "[test_gpost_e31] FAIL %d\n" : "[test_gpost_e31] model/assoc/counters PASS\n", fails);
    return fails != 0;
}
