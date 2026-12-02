/* Host test for KZ3 patch 2232 (KZ3_TEX_BLOCK_POOL, rsx_tex_block.h). No game data, no GPU.
 *
 * A model of the live-draw texture cache (rsx_live_draw.c texture_srv_slot / _entry / _new with LD_TEX_RECYCLE on): N slots,
 * an exact LRU, a full cache recycles the victim's resource when the new key's resource description (format, size) matches,
 * every new entry writes the slot's SRV. The model runs a random bind stream three ways:
 *   serial  : today's path (single LRU, every write done),
 *   mode 1  : single LRU, writes whose inputs equal the slot's record skipped (rsx_tbp_view_same),
 *   mode 2  : block partition (rsx_tbp_victim / rsx_tbp_commit) plus the skip.
 * Checks:
 *   1. mode 1: the victim sequence equals serial, and after every step each slot's effective descriptor (the inputs of the
 *      last write actually done) equals serial's (the inputs of the last write).
 *   2. mode 2: each slot's effective descriptor equals the inputs of the key the slot holds (what serial would have written).
 *   3. mode 2 with no block binds: the victim sequence equals serial.
 *   4. mode 2: every victim equals a brute-force scan (least recent of the list the policy names), list counts match the kinds.
 *   5. mode 2 on a mixed stream: once the block list reached its quota, no block miss evicts a general entry
 *      (gen_by_block == 0), and general entries bound every frame are never evicted.
 * The "field-flip" run varies every input of the view predicate on its own: blocks in odd ring laps change one of remap, guest
 * format (a flag bit with the same resource format), raw_argb, cubemap or dimension (picked by ring slot), and every frame two of
 * the every-frame general textures are refreshed into a new resource with the same key (the 2035 refresh / keycap paths), so a
 * predicate that drops any one term skips a write serial does and check 1 fails. The model's resource reuse compares only the
 * resource format, width and height (more permissive than create_texture_mipped, which also wants a 2D, non-array resource) so
 * that a reused resource can meet a changed cubemap or dimension too.
 * Negative controls (tools/smoke/test_tex_block_pool.sh): -DTBP_BROKEN_REMAP (the predicate ignores remap: check 1 fails),
 * -DTBP_BROKEN_PART (blocks evict general entries: check 5 fails), and one header mutation per predicate term (tex, format,
 * remap, cubemap, dimension, raw_argb), each replaced by 1: check 1 fails. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rsx_tex_block.h"

#define N 96u
#define QUOTA 24u
static int fails;
#define CHECK(c, ...) do { if (!(c)) { if (fails++ < 12) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } } while (0)

typedef struct { uint32_t off, fmt, w, h, remap, raw, cube, dim, rfmt; int blk; } key_t_;   /* rfmt: the resource (DXGI) format */
static int key_eq(const key_t_* a, const key_t_* b) { return a->off == b->off && a->fmt == b->fmt && a->w == b->w && a->h == b->h && a->remap == b->remap && a->raw == b->raw &&
                                                       a->cube == b->cube && a->dim == b->dim; }

typedef struct {
    int mode;                       /* 0 serial, 1, 2 */
    key_t_ key[N]; int valid[N];
    uintptr_t res[N]; uint32_t res_fmt[N], res_w[N], res_h[N];
    uint64_t serial[N], clock;
    rsx_tex_lru lru; rsx_tex_lru_link link[N];
    rsx_tbp p; uint8_t kind[N];
    rsx_tbp_view view[N];           /* what the slot's descriptor was last written from */
    uint32_t n;
    uintptr_t next_res;
    unsigned long long writes, skips, misses;
    uint32_t victims[200000]; uint32_t nv;
} cache_t;

static void cache_init(cache_t* c, int mode)
{
    memset(c, 0, sizeof *c);
    c->mode = mode;
    rsx_tex_lru_init(&c->lru);
    rsx_tbp_init(&c->p, QUOTA);
    c->next_res = 0x1000;
}
static void srv_write(cache_t* c, uint32_t i)
{
    const key_t_* k = &c->key[i];
    if (c->mode && rsx_tbp_view_same(&c->view[i], (const void*)c->res[i], k->fmt, k->remap, k->cube, k->dim, k->raw)) { c->skips++; return; }
    rsx_tbp_view_set(&c->view[i], (const void*)c->res[i], k->fmt, k->remap, k->cube, k->dim, k->raw);
    c->writes++;
}
/* returns the slot */
static uint32_t bind(cache_t* c, const key_t_* k)
{
    for (uint32_t i = 0; i < c->n; i++)
        if (c->valid[i] && key_eq(&c->key[i], k)) {
            c->serial[i] = ++c->clock;
            if (c->mode == 2) rsx_tbp_touch(&c->p, c->link, c->kind, i); else rsx_tex_lru_touch(&c->lru, c->link, i);
            return i;
        }
    c->misses++;
    const int kd = k->blk ? RSX_TBP_BLK : RSX_TBP_GEN;
    uint32_t i; int full = c->n >= N;
    if (!full) {
        i = c->n++;
        if (c->mode == 2) rsx_tbp_add(&c->p, c->link, c->kind, i, kd); else rsx_tex_lru_push_front(&c->lru, c->link, i);
        c->res[i] = c->next_res++; c->res_fmt[i] = k->rfmt; c->res_w[i] = k->w; c->res_h[i] = k->h;
    } else {
        i = c->mode == 2 ? rsx_tbp_victim(&c->p, kd) : rsx_tex_lru_victim(&c->lru);
        if (c->mode == 2) {   /* check 4: brute force */
            uint32_t best[2] = { N, N };
            for (uint32_t j = 0; j < N; j++) { const int q = c->kind[j]; if (best[q] == N || c->serial[j] < c->serial[best[q]]) best[q] = j; }
            uint32_t want;
            if (kd == RSX_TBP_BLK) {
#ifdef TBP_BROKEN_PART
                want = best[0] != N ? best[0] : best[1];
#else
                want = (c->p.n[1] < QUOTA && best[0] != N) ? best[0] : (best[1] != N ? best[1] : best[0]);
#endif
            } else want = ((c->p.n[1] > QUOTA || best[0] == N) && best[1] != N) ? best[1] : best[0];
            CHECK(i == want, "victim %u != brute force %u (kind %d)", i, want, kd);
            CHECK(c->p.n[0] + c->p.n[1] == N, "list counts %u + %u != %u", c->p.n[0], c->p.n[1], N);
        }
        if (c->nv < 200000u) c->victims[c->nv++] = i;
        /* recycle: the victim's resource when the description matches, else a new one */
        if (!(c->res_fmt[i] == k->rfmt && c->res_w[i] == k->w && c->res_h[i] == k->h)) {
            c->res[i] = c->next_res++; c->res_fmt[i] = k->rfmt; c->res_w[i] = k->w; c->res_h[i] = k->h;
        }
        if (c->mode == 2) rsx_tbp_commit(&c->p, c->link, c->kind, i, kd); else rsx_tex_lru_touch(&c->lru, c->link, i);
    }
    c->key[i] = *k; c->valid[i] = 1; c->serial[i] = ++c->clock;
    srv_write(c, i);
    return i;
}

/* the 2035 refresh (not in place) / keycap path: the cached key gets a new resource, then write_texture_srv */
static void refresh(cache_t* c, const key_t_* k)
{
    for (uint32_t i = 0; i < c->n; i++)
        if (c->valid[i] && key_eq(&c->key[i], k)) { c->res[i] = c->next_res++; srv_write(c, i); return; }
}

static uint64_t rng = 0x243F6A8885A308D3ull;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)rng; }

static key_t_ gen_key(uint32_t g) { return (key_t_){ 0x100000u + g * 0x1000u, 0x85, 64, 64, 0xAAE4, 0, 0, 2, 0x85, 0 }; }
/* one frame of a K4-like stream: G general textures bound every frame, a few random general ones, B new blocks from a ring;
 * flip 1: every block in odd ring laps carries another remap; flip 2: every block in odd laps changes one predicate input,
 * picked by ring slot (0 remap, 1 guest format flag, 2 raw_argb, 3 cubemap, 4 dimension) */
static void frame(key_t_* out, uint32_t* n, uint32_t f, int blocks, int flip)
{
    *n = 0;
    for (uint32_t g = 0; g < 20; g++) out[(*n)++] = gen_key(g);
    for (uint32_t r = 0; r < 8; r++) {
        const uint32_t o = rnd() % 60u, fm = (o & 1) ? 0x86 : 0x85;
        out[(*n)++] = (key_t_){ 0x400000u + o * 0x1000u, fm, 32, 32, 0xAAE4, 0, 0, 2, fm, 0 };
    }
    if (blocks)
        for (uint32_t b = 0; b < 12; b++) {
            const uint32_t slot = (f * 12u + b) % 400u, lap = (f * 12u + b) / 400u;
            key_t_ k = { 0x5C180u + slot * 512u, 0x9A, 8, 8, 0xAAE4, 0, 0, 2, 0x9A, 1 };
            if (flip && (lap & 1)) switch (flip == 1 ? 0u : slot % 5u) {
                case 0: k.remap = 0x29E4; break;
                case 1: k.fmt = 0x9A | 0x20; break;   /* a guest flag bit; same resource format */
                case 2: k.raw = 1; break;
                case 3: k.cube = 1; break;
                default: k.dim = 1; break;
            }
            out[(*n)++] = k;
        }
    for (uint32_t i = *n; i > 1; i--) { const uint32_t j = rnd() % i; key_t_ t = out[i - 1]; out[i - 1] = out[j]; out[j] = t; }
}

static cache_t cs, c1, c2;
static void run(int blocks, int remap_flip, int refresh_n, uint32_t frames, uint32_t start, const char* name)
{
    cache_init(&cs, 0); cache_init(&c1, 1); cache_init(&c2, 2);
    rng = 0x243F6A8885A308D3ull ^ (uint64_t)(blocks * 2 + remap_flip);
    key_t_ fr[64]; uint32_t n;
    unsigned long long gen_by_block_at_quota = 0, every_frame_evicted = 0;
    for (uint32_t f = 0; f < frames; f++) {
        frame(fr, &n, f, blocks && f >= start, remap_flip);   /* start > 0: general entries fill the cache first, then the block slice fills by stealing */
        for (uint32_t j = 0; j < n; j++) {
            if (refresh_n && j < (uint32_t)refresh_n) {   /* two every-frame textures get a new resource with the same key */
                const key_t_ rk = gen_key((f * 7u + j * 3u) % 20u);
                refresh(&cs, &rk); refresh(&c1, &rk); refresh(&c2, &rk);
            }
            const int quota_reached = c2.p.n[1] >= QUOTA;
            const unsigned long long gbb = c2.p.gen_by_block;
            const uint32_t s0 = bind(&cs, &fr[j]), s1 = bind(&c1, &fr[j]);
            const uint32_t s2 = bind(&c2, &fr[j]);
            CHECK(s0 == s1, "%s f=%u: mode 1 slot %u != serial %u", name, f, s1, s0);
            /* check 1: effective descriptor of every slot equals serial's */
            for (uint32_t i = 0; i < c1.n; i++)
                CHECK(c1.view[i].tex == cs.view[i].tex && c1.view[i].format == cs.view[i].format && c1.view[i].remap == cs.view[i].remap &&
                      c1.view[i].raw_argb == cs.view[i].raw_argb && c1.view[i].cubemap == cs.view[i].cubemap &&
                      c1.view[i].dimension == cs.view[i].dimension,
                      "%s f=%u slot %u: mode-1 descriptor differs from serial (tex %s, fmt %X/%X, remap %04X/%04X, raw %u/%u, cube %u/%u, dim %u/%u)",
                      name, f, i, c1.view[i].tex == cs.view[i].tex ? "same" : "differs", c1.view[i].format, cs.view[i].format,
                      c1.view[i].remap, cs.view[i].remap, c1.view[i].raw_argb, cs.view[i].raw_argb, c1.view[i].cubemap, cs.view[i].cubemap,
                      c1.view[i].dimension, cs.view[i].dimension);
            /* check 2: mode 2's descriptor names the slot's own key */
            {
                const key_t_* k = &c2.key[s2];
                CHECK(c2.view[s2].tex == (const void*)c2.res[s2] && c2.view[s2].format == k->fmt && c2.view[s2].remap == k->remap &&
                      c2.view[s2].raw_argb == k->raw && c2.view[s2].cubemap == k->cube && c2.view[s2].dimension == k->dim,
                      "%s f=%u slot %u: mode-2 descriptor is not its key's", name, f, s2);
            }
            if (quota_reached && c2.p.gen_by_block != gbb) gen_by_block_at_quota++;
        }
        /* check 5b: the 20 every-frame textures stay cached in mode 2 */
        if (blocks && f > start + 8)
            for (uint32_t g = 0; g < 20; g++) {
                int found = 0;
                for (uint32_t i = 0; i < c2.n; i++) if (c2.valid[i] && c2.key[i].off == 0x100000u + g * 0x1000u) found = 1;
                if (!found) every_frame_evicted++;
            }
    }
    if (!blocks) {   /* check 3 */
        CHECK(cs.nv == c2.nv, "%s: victim counts %u vs %u", name, cs.nv, c2.nv);
        for (uint32_t v = 0; v < cs.nv && v < c2.nv; v++) CHECK(cs.victims[v] == c2.victims[v], "%s: victim %u differs (%u vs %u)", name, v, cs.victims[v], c2.victims[v]);
    } else {         /* check 5 */
        CHECK(c2.p.gen_by_block == 0 && gen_by_block_at_quota == 0, "%s: blocks evicted general entries at quota (%llu)", name, c2.p.gen_by_block);
        CHECK(c2.p.n[1] == QUOTA, "%s: block list holds %u, quota %u", name, c2.p.n[1], QUOTA);
        CHECK(every_frame_evicted == 0, "%s: every-frame textures missing %llu times", name, every_frame_evicted);
    }
    printf("[test_tex_block_pool] %s: misses serial %llu mode1 %llu mode2 %llu; srv writes serial %llu mode1 %llu (skipped %llu) mode2 %llu (skipped %llu); steal %llu gen_by_block %llu\n",
           name, cs.misses, c1.misses, c2.misses, cs.writes, c1.writes, c1.skips, c2.writes, c2.skips, c2.p.steal, c2.p.gen_by_block);
    if (blocks) CHECK(c1.skips > 0, "%s: no SRV write was skipped (the recycled blocks should hit)", name);
}

static void recent_test(void)
{
    static rsx_tbp_recent r;
    memset(&r, 0, sizeof r);
    const uint64_t a = rsx_tbp_key(1, 0x1000, 0x85, 64, 64, 0, 0xAAE4, 0, 2, 1), b = rsx_tbp_key(1, 0x2000, 0x85, 64, 64, 0, 0xAAE4, 0, 2, 1);
    CHECK(a != b && a && b, "keys");
    rsx_tbp_recent_evict(&r, a, 100);
    CHECK(rsx_tbp_recent_create(&r, b, 110) == 0, "other key counted");
    CHECK(rsx_tbp_recent_create(&r, a, 164) == 1, "recreate within 64 frames not counted");
    CHECK(rsx_tbp_recent_create(&r, a, 165) == 0, "consumed entry counted twice");
    rsx_tbp_recent_evict(&r, a, 100);
    CHECK(rsx_tbp_recent_create(&r, a, 165) == 0, "recreate after 65 frames counted");
    CHECK(r.recreate == 1, "recreate count %llu", r.recreate);
}

int main(void)
{
    recent_test();
    run(1, 2, 2, 600, 0, "field-flip");
    run(0, 0, 0, 400, 0, "general-only");
    run(1, 0, 0, 600, 0, "with-blocks");
    run(1, 1, 0, 600, 0, "blocks-remap-change");
    run(1, 0, 0, 600, 100, "late-blocks");
    /* 80 distinct general keys leave 16 free slots at frame 100: 16 blocks take them, the other 8 of the quota are stolen */
    CHECK(c2.p.steal == QUOTA - (N - 80u), "late-blocks: the block slice filled by %llu steals, want %u", c2.p.steal, QUOTA - (N - 80u));
    if (fails) { printf("[test_tex_block_pool] FAIL (%d)\n", fails); return 1; }
    printf("[test_tex_block_pool] core PASS\n");
    return 0;
}
