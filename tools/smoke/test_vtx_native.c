/*
 * Host test for KZ3 patch 2231 (KZ3_VTX_NATIVE / KZ3_VTX_CENSUS): native-width vertex slots. No D3D12, no game data.
 * Built by tools/smoke/test_vtx_native.sh (-O2, then ASan/UBSan, then thirteen negative controls that must FAIL).
 *
 * The float the vertex shader would see for a native slot = rsx_vn_ia_model (the input assembler: FLOAT formats
 * copy bits, half widens exactly, UINT formats give integers) + the RSX_VN_SHARED prologue compiled as C, reading
 * the patch 2076 table (rsx_vg_lut_build). It must equal the float4 path bit for bit:
 * 1. Every element value: SNORM16 and HALF all 65,536 codes and UNORM8 all 256 in every component position,
 *    n = 1-4; CMP32 every x, y and z field plus 2^20 random words; FLOAT n = 1-3 specials (+-0, +-denormal, +-Inf,
 *    quiet and signalling NaN with payloads, FLT_MAX) plus 2^20 random words: rsx_vn_repack_one + decode vs
 *    rsx_vertex_decode_element.
 * 2. Random draws through the production rsx_vertex_fetch_many twice: path A float4 layout
 *    (rsx_vertex_layout_plan_init, also checked against rsx_vertex_fetch_one per vertex = the off path unchanged),
 *    path B native layout (rsx_vertex_layout_plan_init_fmt) decoded slot by slot: 0 mismatches. Random strides
 *    elem_size..256, guest bases offset 0-3, interleaved and separate buffers, duplicate refs, nonzero base_index,
 *    divided / disabled / inline attributes (code 0, must still match), SINT16/UINT8 (code 0). Layout checks: every
 *    off a multiple of 4, stride = sum of widths; canaries: every byte of every native vertex written, none past
 *    n * stride.
 * 3. A native slot without stable_base: rsx_vertex_native_ready = 0; fetch_many refuses it (rsx_vn_span_bad).
 * 4. Census: with rsx_vtx_census_on = 0 every bin, value counter and timer stays 0; with it on the bins add up
 *    (f4B = 16 x slot-verts, natB = the native layout's bytes) and the value scan counts planted values; a call
 *    that fails part-way adds nothing.
 * 5. rsx_vn_verify: clean draw 0 bad; source rewritten after the draw's fetch = racy, 0 bad; a persistent decode
 *    fault (test hook on the repack) = bad, not racy; census and type timers paused around it; no guest_ptr call.
 * 6. rsx_vn_key: all-F4 keeps the float4 key; any other vector changes it. Shared text offsets = RSX_VG_LUT_*.
 * [time] lines: ns per slot-vertex, float4 path vs native repack, per type (indicative only: min of 30 warm-cache
 * repeats on a shared machine, they move 2x between runs; the in-game ns_sv_f4/ns_sv_nat are the numbers that count).
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "rsx_vtx_gpu.h"      /* rsx_vg_lut_build, RSX_VG_LUT_* */
#define RSX_VN_TEST_HOOKS 1   /* rsx_vn_test_after_repack: a persistent decode fault for part 5 */
#include "rsx_vtx_native.h"
#include "rsx_vtx_census.h"
#include "rsx_vertex_formats.h"

u32 rsx_dsp_vertex_data_base_offset(const rsx_dispatch* rsx) { (void)rsx; return 0; }
void rsx_dsp_get_vertex_attr(const rsx_dispatch* rsx, u32 index, rsx_dsp_vertex_attr* out) { (void)rsx; (void)index; memset(out, 0, sizeof(*out)); }
void rsx_dsp_vertex_default(const rsx_dispatch* rsx, u32 attr, float out[4]) { (void)rsx; (void)attr; out[0] = out[1] = out[2] = 0; out[3] = 1; }
extern long long (*rsx_vtx_prof_clock)(void);
extern unsigned long long rsx_vtx_prof[10][3];

static int g_fail;
#define CHECK(cond, ...) do { if (cond) printf("[PASS] " __VA_ARGS__); else { printf("[FAIL] " __VA_ARGS__); g_fail = 1; } printf("\n"); } while (0)
static u64 g_rng = 0x9E3779B97F4A7C15ull;
static u32 rnd(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return (u32)(g_rng >> 11); }
static float g_lut[RSX_VG_LUT_WORDS];

/* ---- part 1: one element ---- */
static unsigned long long g_cmp1, g_bad1;
static void one(u32 type, u32 size, const u8* be)
{
    const u8 code = rsx_vn_code(type, size, 0, 0, 0, RSX_VN_MODE_VERIFY);
    float want[4], got[4];
    rsx_vertex_decode_element(type, size, be, want);
    u8 nat[16];
    memset(nat, 0xCD, sizeof nat);
    if (code == RSX_VN_F4) memcpy(nat, want, 16); else rsx_vn_repack_one(code, be, size < 4u ? size : 4u, nat);
    rsx_vn_decode_slot(code, nat, got);
    g_cmp1 += 4;
    if (memcmp(got, want, 16)) {
        if (g_bad1++ < 8) {
            u32 g[4], w[4]; memcpy(g, got, 16); memcpy(w, want, 16);
            printf("  mismatch type %u size %u code %u: got %08X %08X %08X %08X want %08X %08X %08X %08X\n", type, size, code,
                   g[0], g[1], g[2], g[3], w[0], w[1], w[2], w[3]);
        }
    }
}
static void part1(void)
{
    u8 b[16];
    for (u32 size = 1; size <= 4; size++) {
        for (u32 v = 0; v < 65536u; v++)
            for (u32 pos = 0; pos < size; pos++) {
                for (u32 c = 0; c < 16; c++) b[c] = (u8)rnd();
                b[pos * 2] = (u8)(v >> 8); b[pos * 2 + 1] = (u8)v;
                one(RSX_VTX_TYPE_HALF, size, b);
                one(RSX_VTX_TYPE_SNORM16, size, b);
            }
        for (u32 v = 0; v < 256u; v++)
            for (u32 pos = 0; pos < size; pos++) {
                for (u32 c = 0; c < 16; c++) b[c] = (u8)rnd();
                b[pos] = (u8)v;
                one(RSX_VTX_TYPE_UNORM8, size, b);
            }
    }
    static const u32 special[] = { 0, 0x80000000u, 0x00000001u, 0x80000001u, 0x007FFFFFu, 0x807FFFFFu, 0x7F800000u,
                                   0xFF800000u, 0x7FC00000u, 0xFFC00001u, 0x7FC12345u, 0x7F800001u, 0xFFA00000u,
                                   0x7F7FFFFFu, 0xFF7FFFFFu, 0x3F800000u };
    const u32 ns = (u32)(sizeof special / sizeof special[0]);
    for (u32 size = 1; size <= 4; size++)
        for (u32 i = 0; i < (1u << 20) + ns * ns; i++) {
            for (u32 c = 0; c < 4; c++) {
                const u32 w = i < ns * ns ? special[(c & 1u) ? i % ns : i / ns] : rnd() ^ (rnd() << 21);
                b[c * 4] = (u8)(w >> 24); b[c * 4 + 1] = (u8)(w >> 16); b[c * 4 + 2] = (u8)(w >> 8); b[c * 4 + 3] = (u8)w;
            }
            one(RSX_VTX_TYPE_FLOAT, size, b);
            if (size != 1 && i > 4096u) i += 3;   /* random words: 2^20 for n = 1, fewer for n = 2-4 */
        }
    for (u32 i = 0; i < 2048u * 3u + (1u << 20); i++) {   /* every x, y (11 bits) and z (10 bits), the rest random */
        u32 w = rnd() ^ (rnd() << 21);
        if (i < 2048u) w = (w & ~0x7FFu) | i;
        else if (i < 4096u) w = (w & ~(0x7FFu << 11)) | ((i - 2048u) << 11);
        else if (i < 6144u) w = (w & 0x3FFFFFu) | (((i - 4096u) & 0x3FFu) << 22);
        b[0] = (u8)(w >> 24); b[1] = (u8)(w >> 16); b[2] = (u8)(w >> 8); b[3] = (u8)w;
        one(RSX_VTX_TYPE_CMP32, 1 + (i & 3u), b);
    }
    CHECK(g_bad1 == 0, "part 1: %llu components (SNORM16/HALF/UNORM8 every code in every position, FLOAT specials + random, "
          "CMP32 every field + 2^20 random): %llu mismatches", g_cmp1, g_bad1);
    CHECK(rsx_vn_code(RSX_VTX_TYPE_FLOAT, 4, 0, 0, 0, 1) == RSX_VN_F4 && rsx_vn_code(RSX_VTX_TYPE_SINT16, 2, 0, 0, 0, 1) == RSX_VN_F4 &&
          rsx_vn_code(RSX_VTX_TYPE_UINT8, 4, 0, 0, 0, 1) == RSX_VN_F4 && rsx_vn_code(RSX_VTX_TYPE_HALF, 2, 3, 0, 0, 1) == RSX_VN_F4 &&
          rsx_vn_code(RSX_VTX_TYPE_HALF, 2, 1, 1, 0, 1) == RSX_VN_F4 && rsx_vn_code(RSX_VTX_TYPE_HALF, 2, 0, 0, 1, 1) == RSX_VN_F4 &&
          rsx_vn_code(RSX_VTX_TYPE_HALF, 2, 0, 0, 0, 0) == RSX_VN_F4 && rsx_vn_code(RSX_VTX_TYPE_HALF, 2, 1, 0, 0, 1) == RSX_VN_H16_2 &&
          rsx_vn_code(RSX_VTX_TYPE_CMP32, 3, 0, 0, 0, 1) == RSX_VN_CMP && rsx_vn_code(0, 0, 0, 0, 0, 1) == RSX_VN_F4,
          "part 1: code 0 for FLOAT4, SINT16, UINT8, divided, modulo, inline, mode 0, disabled");
}

/* ---- part 2: random draws ---- */
#define SRC_BYTES (1u << 20)
#define MAXV 4096u
static u8 g_src[SRC_BYTES];
static rsx_vertex_ref g_refs[MAXV];
static u8 g_a[MAXV * 256u + 512u], g_b[MAXV * 256u + 512u], g_b2[MAXV * 256u + 512u], g_one[256];
static unsigned long long g_guest_calls;
static const u8* guest_ptr(void* user, u32 location, u32 offset, u32 min_bytes)
{
    (void)user;
    g_guest_calls++;
    if (location != 0 || (u64)offset + min_bytes > SRC_BYTES) return NULL;
    return g_src + offset;
}
static void set_attr(rsx_vertex_fetch_plan* p, u32 attr, u32 type, u32 size, u32 stride, u32 offset, u32 freq)
{
    rsx_vertex_fetch_attr* f = &p->attr[attr];
    memset(&f->desc, 0, sizeof f->desc);
    f->desc.type = type; f->desc.size = size; f->desc.stride = stride; f->desc.offset = offset; f->desc.frequency = freq;
    f->elem_size = type ? rsx_vertex_attrib_size(type, size) : 0;
    f->stride = stride ? stride : f->elem_size;
    for (int c = 0; c < 4; c++) f->default_value[c] = (float)(rnd() % 1000) / 7.0f;
}
static void fmt_vector(const rsx_vertex_fetch_plan* p, u8 fmt[16])
{
    for (u32 a = 0; a < 16u; a++) {
        const rsx_vertex_fetch_attr* f = &p->attr[a];
        fmt[a] = f->desc.type ? rsx_vn_code(f->desc.type, f->desc.size, f->desc.frequency, (p->divider_mask >> a) & 1u,
                                            p->inline_data != NULL, RSX_VN_MODE_VERIFY) : 0;
    }
}

/* Path A and path B of one prepared plan pa (float4 layout). Returns the mismatching components. */
static unsigned long long g_layout_bad, g_canary_bad, g_nat_slots, g_f4_slots, g_one_bad;
static unsigned long long run_draw(rsx_vertex_fetch_plan* pa, u32 count, unsigned long long* comps)
{
    unsigned long long bad = 0;
    rsx_vertex_fetch_plan_prepare(pa, g_refs, count);
    if (!rsx_vertex_fetch_many(pa, g_refs, count, g_a)) { printf("  path A failed\n"); return 1; }
    for (u32 i = 0; i < count; i += 1u + i / 64u) {   /* the off path: fetch_one per vertex is the reference */
        if (!rsx_vertex_fetch_one(pa, &g_refs[i], g_one) || memcmp(g_one, g_a + (size_t)i * pa->layout.stride, pa->layout.stride))
            g_one_bad++;
    }
    u8 fmt[16];
    fmt_vector(pa, fmt);
    rsx_vertex_fetch_plan pb = *pa;
    rsx_vertex_layout_plan_init_fmt(&pb.layout, pa->layout.mask, fmt);
    u32 sum = 0;
    for (u32 s = 0; s < pb.layout.count; s++) {
        if (pb.layout.off[s] % 4u || pb.layout.off[s] != sum) g_layout_bad++;
        sum += rsx_vn_bytes[pb.layout.fmt[s]];
        if (pb.layout.fmt[s]) g_nat_slots++; else g_f4_slots++;
    }
    if (sum != pb.layout.stride || pb.layout.count != pa->layout.count) g_layout_bad++;
    if (!rsx_vertex_native_ready(&pb)) {   /* only plans with an unmapped native slot */
        u32 unmapped = 0;
        for (u32 s = 0; s < pb.layout.count; s++) unmapped += pb.layout.fmt[s] && !pb.attr[pb.layout.attrs[s]].stable_base;
        if (!unmapped) g_layout_bad++;
        return 0;
    }
    const size_t nb = (size_t)count * pb.layout.stride;
    memset(g_b, 0xA5, nb + 256u); memset(g_b2, 0x5A, nb + 256u);
    if (!rsx_vertex_fetch_many(&pb, g_refs, count, g_b) || !rsx_vertex_fetch_many(&pb, g_refs, count, g_b2)) {
        printf("  path B failed\n"); return 1; }
    if (memcmp(g_b, g_b2, nb)) g_canary_bad++;   /* a byte left unwritten keeps its two different canaries */
    for (size_t k = nb; k < nb + 256u; k++) if (g_b[k] != 0xA5 || g_b2[k] != 0x5A) { g_canary_bad++; break; }
    for (u32 i = 0; i < count; i++)
        for (u32 s = 0; s < pb.layout.count; s++) {
            float got[4];
            rsx_vn_decode_slot(pb.layout.fmt[s], g_b + (size_t)i * pb.layout.stride + pb.layout.off[s], got);
            *comps += 4;
            if (memcmp(got, g_a + (size_t)i * pa->layout.stride + s * 16u, 16) && bad++ < 6) {
                const rsx_vertex_fetch_attr* f = &pa->attr[pa->layout.attrs[s]];
                printf("  draw mismatch vertex %u slot %u type %u size %u code %u\n", i, s, f->desc.type, f->desc.size, pb.layout.fmt[s]);
            }
        }
    return bad;
}

static void part2(void)
{
    for (u32 i = 0; i < SRC_BYTES; i++) g_src[i] = (u8)rnd();
    /* plant specials so random draws meet them: half denormals/NaN, SNORM16 0x8000, float NaN/denormal */
    for (u32 i = 0; i < SRC_BYTES / 64u; i++) {
        const u32 at = (rnd() % (SRC_BYTES - 4u));
        static const u8 pat[][4] = { {0x80, 0x00, 0x80, 0x00}, {0x00, 0x01, 0x80, 0x3F}, {0x7C, 0x01, 0xFE, 0x00},
                                     {0x7F, 0xA0, 0x00, 0x01}, {0x00, 0x00, 0x00, 0x01}, {0x80, 0x00, 0x00, 0x00} };
        memcpy(g_src + at, pat[rnd() % 6u], 4);
    }
    static const u32 types[] = { RSX_VTX_TYPE_FLOAT, RSX_VTX_TYPE_HALF, RSX_VTX_TYPE_UNORM8, RSX_VTX_TYPE_UINT8,
                                 RSX_VTX_TYPE_SNORM16, RSX_VTX_TYPE_SINT16, RSX_VTX_TYPE_CMP32 };
    unsigned long long comps = 0, bad = 0;
    u32 draws = 0, inl = 0, notready = 0;
    rsx_vertex_fetch_plan p;
    for (u32 iter = 0; iter < 3000u; iter++) {
        const u32 mask = (rnd() & 0xFFFFu) | 1u;
        memset(&p, 0, sizeof p);
        rsx_vertex_layout_plan_init(&p.layout, mask);
        p.guest_ptr = guest_ptr;
        p.divider_mask = rnd() & 0xFFFFu;
        const u32 interleaved = rnd() & 1u;
        const u32 vstride = 4u + rnd() % 253u;
        const u32 vbase = rnd() % 4096u + rnd() % 4u;
        for (u32 a = 0; a < 16u; a++) {
            if (rnd() % 7u == 0) { set_attr(&p, a, 0, 0, 0, 0, 0); continue; }
            const u32 t = types[rnd() % 7u], sz = 1u + rnd() % 4u;
            const u32 es = rsx_vertex_attrib_size(t, sz);
            const u32 fr = rnd() % 10u == 0 ? 2u + rnd() % 3u : rnd() % 2u;   /* some divided / modulo */
            if (interleaved) set_attr(&p, a, t, sz, vstride > es ? vstride : es, vbase + rnd() % 16u, fr);
            else set_attr(&p, a, t, sz, rnd() % 8u == 0 ? 0u : es + rnd() % (257u - es), rnd() % 65536u + rnd() % 4u, fr);
        }
        if (iter % 97u == 96u) set_attr(&p, 1, RSX_VTX_TYPE_HALF, 2, 4, SRC_BYTES - 6u, 0);   /* unmapped: not ready */
        const u32 count = 1u + rnd() % (iter % 10u == 0 ? MAXV : 300u);
        const u32 bi = rnd() % 64u, maxid = 1u + rnd() % 1500u;
        for (u32 i = 0; i < count; i++) { g_refs[i].vertex_id = rnd() % maxid; g_refs[i].base_index = bi; }
        if (iter % 50u == 49u) {   /* INLINE_ARRAY: every slot code 0 */
            u32 off = 0;
            for (u32 a = 0; a < 16u; a++) { p.inline_off[a] = off; off += p.attr[a].elem_size; }
            p.inline_stride = off ? off : 4u;
            p.inline_data = g_src + 1;
            p.inline_bytes = p.inline_stride * (maxid + bi);
            if (p.inline_bytes > SRC_BYTES - 1) continue;
            inl++;
        }
        rsx_vertex_fetch_plan_prepare(&p, g_refs, count);
        u8 fmt[16]; fmt_vector(&p, fmt);
        rsx_vertex_fetch_plan q = p; rsx_vertex_layout_plan_init_fmt(&q.layout, mask, fmt);
        if (!rsx_vertex_native_ready(&q)) notready++;
        bad += run_draw(&p, count, &comps);
        draws++;
    }
    printf("  %u draws (%u inline, %u not ready), %llu native slots, %llu float4 slots\n", draws, inl, notready, g_nat_slots, g_f4_slots);
    CHECK(bad == 0 && draws > 2900u && g_nat_slots > 5000u && g_f4_slots > 5000u,
          "part 2: %llu components of %u random draws, native decode vs float4 payload: %llu mismatches", comps, draws, bad);
    CHECK(g_one_bad == 0, "part 2: float4 path (rsx_vertex_fetch_many) = rsx_vertex_fetch_one per vertex (off path unchanged): %llu bad", g_one_bad);
    CHECK(g_layout_bad == 0, "part 2: every native off a multiple of 4, stride = sum of widths, not-ready only with an unmapped native slot");
    CHECK(g_canary_bad == 0, "part 2: canaries: every native byte written, nothing past n * stride (%llu bad)", g_canary_bad);
    CHECK(notready > 10u, "part 2: unmapped native slots reported not ready (%u)", notready);
}

static void part3(void)
{
    rsx_vertex_fetch_plan p;
    memset(&p, 0, sizeof p);
    rsx_vertex_layout_plan_init(&p.layout, 0x3u);
    p.guest_ptr = guest_ptr;
    set_attr(&p, 0, RSX_VTX_TYPE_FLOAT, 3, 12, 0, 0);
    set_attr(&p, 1, RSX_VTX_TYPE_HALF, 2, 4, SRC_BYTES - 8u, 0);   /* span past the mapping */
    for (u32 i = 0; i < 16; i++) { g_refs[i].vertex_id = i; g_refs[i].base_index = 0; }
    u8 fmt[16]; fmt_vector(&p, fmt);
    rsx_vertex_layout_plan_init_fmt(&p.layout, 0x3u, fmt);
    rsx_vertex_fetch_plan_prepare(&p, g_refs, 16);
    const unsigned long long sb = rsx_vn_span_bad;
    CHECK(!rsx_vertex_native_ready(&p) && !p.attr[1].stable_base && p.attr[0].stable_base,
          "part 3: a native slot without stable_base: rsx_vertex_native_ready = 0 (the caller keeps the float4 layout)");
    CHECK(!rsx_vertex_fetch_many(&p, g_refs, 16, g_b) && rsx_vn_span_bad == sb + 1,
          "part 3: fetch_many refuses an unmapped native slot and counts it (no float4 write into a native slot)");
    CHECK(!rsx_vertex_fetch_one(&p, &g_refs[0], g_one), "part 3: fetch_one refuses a native layout");
    rsx_vertex_layout_plan l4, ln;
    rsx_vertex_layout_plan_init(&l4, 0xA5C3u);
    rsx_vertex_layout_plan_init_fmt(&ln, 0xA5C3u, NULL);
    int same = !memcmp(&l4, &ln, sizeof l4);
    for (u32 s = 0; s < l4.count; s++) same &= l4.off[s] == s * 16u && l4.fmt[s] == 0;
    CHECK(same && l4.stride == l4.count * 16u, "part 3: float4 layout: fmt 0, off slot*16, stride count*16; init_fmt(NULL) identical");
}

static unsigned long long bins_sum(int field)
{
    unsigned long long t = 0;
    for (u32 k = 0; k < RSX_VC_TYPES; k++)
        for (u32 z = 0; z < RSX_VC_SIZES; z++) {
            const rsx_vc_bin* b = &rsx_vc_bins[k][z];
            t += field == 0 ? b->slot_verts : field == 1 ? b->f4B : field == 2 ? b->natB : field == 3 ? b->rawB : b->ticks;
        }
    return t;
}
static long long fake_clock(void) { static long long t; return t += 7; }
static void part4_off(void)   /* after parts 2-3 ran with the census off */
{
    unsigned long long prof = 0;
    for (u32 k = 0; k < 10; k++) prof += rsx_vtx_prof[k][0] + rsx_vtx_prof[k][1] + rsx_vtx_prof[k][2];
    const rsx_vc_vals z = {0};
    CHECK(bins_sum(0) + bins_sum(1) + bins_sum(2) + bins_sum(3) + bins_sum(4) == 0 && !memcmp(&rsx_vc_val, &z, sizeof z) && prof == 0,
          "part 4: census off: every bin, value counter and type timer stays 0");
}
static void part4_on(void)
{
    rsx_vtx_census_on = 1; rsx_vtx_prof_clock = fake_clock;
    memset(&rsx_vc_val, 0, sizeof rsx_vc_val);
    rsx_vertex_fetch_plan p;
    memset(&p, 0, sizeof p);
    rsx_vertex_layout_plan_init(&p.layout, 0x1Fu);
    p.guest_ptr = guest_ptr;
    memset(g_src, 0, 8192);
    set_attr(&p, 0, RSX_VTX_TYPE_FLOAT, 3, 12, 0, 0);
    set_attr(&p, 1, RSX_VTX_TYPE_HALF, 4, 8, 2048, 0);
    set_attr(&p, 2, RSX_VTX_TYPE_SNORM16, 2, 4, 4096, 0);
    set_attr(&p, 3, RSX_VTX_TYPE_CMP32, 1, 4, 6144, 0);
    set_attr(&p, 4, 0, 0, 0, 0, 0);
    for (u32 i = 0; i < 4; i++) { g_refs[i].vertex_id = i; g_refs[i].base_index = 0; }
    /* planted: vertex 1 FLOAT y denormal, vertex 2 FLOAT z NaN; HALF v0 c0 denormal, v3 c2 Inf; SNORM16 v2 c1 0x8000;
     * CMP v1 z = 0x200 */
    g_src[12 + 7] = 1;
    memcpy(g_src + 24 + 8, "\x7F\xC0\x00\x01", 4);
    g_src[2048 + 1] = 0x01;
    g_src[2048 + 24 + 4] = 0x7C;
    g_src[4096 + 8 + 2] = 0x80;
    g_src[6144 + 4] = 0x80;
    rsx_vertex_fetch_plan_prepare(&p, g_refs, 4);
    CHECK(rsx_vertex_fetch_many(&p, g_refs, 4, g_a), "part 4: census-on fetch");
    u8 fmt[16]; fmt_vector(&p, fmt);
    rsx_vertex_layout_plan ln; rsx_vertex_layout_plan_init_fmt(&ln, 0x1Fu, fmt);
    CHECK(bins_sum(0) == 20 && bins_sum(1) == 20u * 16u && bins_sum(2) == 4ull * ln.stride && bins_sum(3) == 4u * (12u + 8u + 4u + 4u) &&
          bins_sum(4) == 5u * 7u && rsx_vc_bins[2][3].slot_verts == 4 && rsx_vc_bins[8][0].slot_verts == 4,
          "part 4: census on: slot-verts %llu, f4B %llu = 16 x, natB %llu = native layout, rawB %llu, ticks %llu (5 slots timed)",
          bins_sum(0), bins_sum(1), bins_sum(2), bins_sum(3), bins_sum(4));
    CHECK(rsx_vc_val.sampled == 1 && rsx_vc_val.f_den == 1 && rsx_vc_val.f_nan == 1 && rsx_vc_val.h_den == 1 && rsx_vc_val.h_naninf == 1 &&
          rsx_vc_val.s16_8000 == 1 && rsx_vc_val.cmp_zmin == 1,
          "part 4: value scan: f_den %llu f_nan %llu h_den %llu h_naninf %llu s16_8000 %llu cmp_zmin %llu (1 each planted)",
          rsx_vc_val.f_den, rsx_vc_val.f_nan, rsx_vc_val.h_den, rsx_vc_val.h_naninf, rsx_vc_val.s16_8000, rsx_vc_val.cmp_zmin);
    rsx_vertex_fetch_many(&p, g_refs, 4, g_a);
    CHECK(rsx_vc_val.sampled == 1 && rsx_vc_val.draws == 2, "part 4: one draw in eight scanned");
    /* a call that fails part-way (slot 0 converted, slot 1 a native slot without stable_base) adds nothing: its
     * payload never reaches [perf-vtx], so census f4B must not count it either */
    {
        const unsigned long long sv0 = bins_sum(0), f40 = bins_sum(1), d0 = rsx_vc_val.draws;
        rsx_vertex_fetch_plan q;
        memset(&q, 0, sizeof q);
        rsx_vertex_layout_plan_init(&q.layout, 0x3u);
        q.guest_ptr = guest_ptr;
        set_attr(&q, 0, RSX_VTX_TYPE_FLOAT, 4, 16, 0, 0);
        set_attr(&q, 1, RSX_VTX_TYPE_HALF, 2, 4, SRC_BYTES - 8u, 0);   /* span past the mapping */
        for (u32 i = 0; i < 16; i++) { g_refs[i].vertex_id = i; g_refs[i].base_index = 0; }
        u8 qf[16]; fmt_vector(&q, qf);
        rsx_vertex_layout_plan_init_fmt(&q.layout, 0x3u, qf);
        rsx_vertex_fetch_plan_prepare(&q, g_refs, 16);
        CHECK(!rsx_vertex_fetch_many(&q, g_refs, 16, g_b) && bins_sum(0) == sv0 && bins_sum(1) == f40 && rsx_vc_val.draws == d0,
              "part 4: census on, a fetch failing at slot 1 after slot 0 converted: no bin or draw counted (sv %llu -> %llu)",
              sv0, bins_sum(0));
    }
    rsx_vtx_census_on = 0; rsx_vtx_prof_clock = NULL;
}

/* Part 5: the verify mode's function (rsx_vn_verify) on real-shaped draws: clean draws compare equal; a source written
 * between the float4 fetch and the verify is reported racy, not bad; a persistent decode fault is reported bad, not
 * racy; the census and type timers are paused around the verify; the verify never calls guest_ptr; an unmapped native
 * slot is NOTREADY. */
static u8 g_s1[MAXV * 256u], g_s2[MAXV * 256u], g_s3[MAXV * 256u];
static rsx_vertex_ref g_rs[MAXV];
static void corrupt_first(u8* nat, u64 bytes) { if (bytes) nat[1] ^= 0x10; }   /* a mantissa bit of vertex 0, slot 0 */
static void part5(void)
{
    rsx_vertex_fetch_plan p;
    memset(&p, 0, sizeof p);
    rsx_vertex_layout_plan_init(&p.layout, 0x0Fu);
    p.guest_ptr = guest_ptr;
    for (u32 i = 0; i < 65536u; i++) g_src[i] = (u8)rnd();
    set_attr(&p, 0, RSX_VTX_TYPE_FLOAT, 3, 32, 0, 0);
    set_attr(&p, 1, RSX_VTX_TYPE_HALF, 4, 32, 12, 0);
    set_attr(&p, 2, RSX_VTX_TYPE_SNORM16, 3, 32, 20, 0);
    set_attr(&p, 3, RSX_VTX_TYPE_SINT16, 2, 32, 28, 0);
    const u32 count = 500u;
    for (u32 i = 0; i < count; i++) { g_refs[i].vertex_id = rnd() % 1000u; g_refs[i].base_index = 7; }
    rsx_vertex_fetch_plan_prepare(&p, g_refs, count);
    rsx_vertex_fetch_many(&p, g_refs, count, g_a);
    rsx_vn_vres r;
    int rc = rsx_vn_verify(&p, g_refs, count, g_a, g_s1, g_s2, g_s3, g_rs, fake_clock, &r);
    CHECK(rc == RSX_VN_V_DONE && r.sv == 3ull * count && r.nat_slots == 3 && r.bad_sv == 0 && !r.racy && r.racy_sv == 0 &&
          r.nat_stride == 12u + 8u + 8u + 16u && r.nat_ticks > 0 && r.f4_ticks > 0,
          "part 5: verify on a clean draw: DONE, %llu native slot-verts, 0 bad, not racy, native stride %u, both paths timed",
          r.sv, r.nat_stride);
    const u32 el = (g_refs[0].vertex_id + 7u) * 32u;
    g_src[el + 12] ^= 0x40;   /* the guest rewrites a HALF after the float4 fetch (exponent bit: never a flushed denormal both ways) */
    rc = rsx_vn_verify(&p, g_refs, count, g_a, g_s1, g_s2, g_s3, g_rs, NULL, &r);
    CHECK(rc == RSX_VN_V_DONE && r.racy && r.racy_sv > 0 && r.bad_sv == 0 && r.first_s == 1,
          "part 5: source written after the float4 fetch: racy (%llu slot-verts), 0 bad", r.racy_sv);
    rsx_vertex_fetch_many(&p, g_refs, count, g_a);
    rsx_vn_test_after_repack = corrupt_first;   /* the native repack is wrong every time (a decode fault) */
    rc = rsx_vn_verify(&p, g_refs, count, g_a, g_s1, g_s2, g_s3, g_rs, NULL, &r);
    rsx_vn_test_after_repack = NULL;
    CHECK(rc == RSX_VN_V_DONE && r.bad_sv > 0 && !r.racy && r.racy_sv == 0 && r.first_v == 0 && r.first_s == 0,
          "part 5: persistent decode fault: bad %llu, not racy, first vertex 0 slot 0", r.bad_sv);
    {   /* census and type timers on: the verify's own fetches add nothing */
        rsx_vtx_census_on = 1; rsx_vtx_prof_clock = fake_clock;
        const unsigned long long b0 = bins_sum(0) + bins_sum(1) + bins_sum(4), d0 = rsx_vc_val.draws;
        unsigned long long p0 = 0, p1 = 0;
        for (u32 k = 0; k < 10; k++) p0 += rsx_vtx_prof[k][0] + rsx_vtx_prof[k][1] + rsx_vtx_prof[k][2];
        rc = rsx_vn_verify(&p, g_refs, count, g_a, g_s1, g_s2, g_s3, g_rs, NULL, &r);
        for (u32 k = 0; k < 10; k++) p1 += rsx_vtx_prof[k][0] + rsx_vtx_prof[k][1] + rsx_vtx_prof[k][2];
        CHECK(rc == RSX_VN_V_DONE && bins_sum(0) + bins_sum(1) + bins_sum(4) == b0 && rsx_vc_val.draws == d0 && p1 == p0 &&
              rsx_vtx_census_on == 1 && rsx_vtx_prof_clock == fake_clock,
              "part 5: census on: the verify's fetches add no bin, draw or type-timer count; census and clock restored");
        rsx_vtx_census_on = 0; rsx_vtx_prof_clock = NULL;
    }
    {   /* an unmapped SINT16 float4 slot next to the native ones: the draw's fetch reads it through guest_ptr, the
         * verify does not (only the native slots' snapshot) */
        rsx_vertex_fetch_plan u = p;
        u.attr[3].desc.offset = SRC_BYTES - 16u;   /* SINT16 past the mapping: the slow path, default value */
        rsx_vertex_fetch_plan_prepare(&u, g_refs, count);
        rsx_vertex_fetch_many(&u, g_refs, count, g_a);
        const unsigned long long gc = g_guest_calls;
        rc = rsx_vn_verify(&u, g_refs, count, g_a, g_s1, g_s2, g_s3, g_rs, NULL, &r);
        CHECK(!u.attr[3].stable_base && rc == RSX_VN_V_DONE && r.bad_sv == 0 && !r.racy && g_guest_calls == gc,
              "part 5: verify makes no guest_ptr call (unmapped float4 slot present): %llu calls", g_guest_calls - gc);
    }
    rsx_vertex_fetch_many(&p, g_refs, count, g_a);
    set_attr(&p, 4, RSX_VTX_TYPE_HALF, 2, 4, 0, 0);
    rsx_vertex_layout_plan_init(&p.layout, 0x1Fu);
    p.attr[4].desc.offset = SRC_BYTES - 64u;   /* unmapped */
    rsx_vertex_fetch_plan_prepare(&p, g_refs, count);
    rsx_vertex_fetch_many(&p, g_refs, count, g_a);
    CHECK(rsx_vn_verify(&p, g_refs, count, g_a, g_s1, g_s2, g_s3, g_rs, NULL, &r) == RSX_VN_V_NOTREADY, "part 5: unmapped native slot: NOTREADY");
    memset(&p, 0, sizeof p);
    rsx_vertex_layout_plan_init(&p.layout, 0x3u);
    p.guest_ptr = guest_ptr;
    set_attr(&p, 0, RSX_VTX_TYPE_FLOAT, 4, 16, 0, 0);
    set_attr(&p, 1, RSX_VTX_TYPE_UINT8, 4, 4, 4096, 0);
    rsx_vertex_fetch_plan_prepare(&p, g_refs, count);
    rsx_vertex_fetch_many(&p, g_refs, count, g_a);
    CHECK(rsx_vn_verify(&p, g_refs, count, g_a, g_s1, g_s2, g_s3, g_rs, NULL, &r) == RSX_VN_V_NONE, "part 5: FLOAT4 + UINT8 only: no native slot");
}

static double now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e9 + t.tv_nsec; }
static void timing(void)
{
    static const struct { u32 t, n; const char* nm; } ty[] = {
        { RSX_VTX_TYPE_FLOAT, 3, "FLOATx3" }, { RSX_VTX_TYPE_HALF, 2, "HALFx2" }, { RSX_VTX_TYPE_HALF, 4, "HALFx4" },
        { RSX_VTX_TYPE_SNORM16, 3, "SNORM16x3" }, { RSX_VTX_TYPE_UNORM8, 4, "UNORM8x4" }, { RSX_VTX_TYPE_CMP32, 1, "CMP32" } };
    const u32 N = 4096u;
    for (u32 i = 0; i < N; i++) { g_refs[i].vertex_id = (i * 2654435761u) % N; g_refs[i].base_index = 0; }
    for (u32 k = 0; k < sizeof ty / sizeof ty[0]; k++) {
        rsx_vertex_fetch_plan p;
        memset(&p, 0, sizeof p);
        rsx_vertex_layout_plan_init(&p.layout, 1u);
        p.guest_ptr = guest_ptr;
        set_attr(&p, 0, ty[k].t, ty[k].n, 0, 0, 0);
        rsx_vertex_fetch_plan_prepare(&p, g_refs, N);
        u8 fmt[16]; fmt_vector(&p, fmt);
        rsx_vertex_fetch_plan q = p; rsx_vertex_layout_plan_init_fmt(&q.layout, 1u, fmt);
        double ta = 1e30, tb = 1e30;
        for (int rep = 0; rep < 30; rep++) {
            double t0 = now_ns(); rsx_vertex_fetch_many(&p, g_refs, N, g_a); double t1 = now_ns();
            rsx_vertex_fetch_many(&q, g_refs, N, g_b); double t2 = now_ns();
            if (t1 - t0 < ta) ta = t1 - t0;
            if (t2 - t1 < tb) tb = t2 - t1;
        }
        printf("[time] %-9s %u slot-verts: float4 %.2f ns, native %.2f ns per slot-vertex; %u -> %u bytes\n", ty[k].nm, N,
               ta / N, tb / N, 16u, q.layout.stride);
    }
}

int main(void)
{
    rsx_vg_lut_build(g_lut);
    rsx_vn_set_lut(g_lut);
    rsx_vtx_simd = 0;   /* the scalar loops; RSX_VTX_SIMD=1 for the kernel */
    if (getenv("RSX_VTX_SIMD") && getenv("RSX_VTX_SIMD")[0] == '1') rsx_vtx_simd = 1;
    const char* text = RSX_VN_SHARED(RSX_VN_TEXT);
    char n1[16], n2[16];
    snprintf(n1, sizeof n1, "%uu +", RSX_VG_LUT_CMPXY); snprintf(n2, sizeof n2, "%uu +", RSX_VG_LUT_CMPZ);
    CHECK(strstr(text, n1) && strstr(text, n2) && RSX_VG_LUT_SNORM16 == 256u && RSX_VG_LUT_UNORM8 == 0u && sizeof(RSX_VN_SHARED(RSX_VN_TEXT)) > 300u,
          "shared text: CMP table offsets match RSX_VG_LUT_*, SNORM16 at 256, UNORM8 at 0");
    {
        u8 z[16] = {0}, f[16] = {0}, g[16] = {0};
        f[3] = RSX_VN_H16_2; g[3] = RSX_VN_H16_4;
        const u64 k = 0x0123456789ABCDEFull;
        CHECK(rsx_vn_key(k, z, 16) == k && rsx_vn_key(k, f, 16) != k && rsx_vn_key(k, g, 16) != rsx_vn_key(k, f, 16) &&
              rsx_vn_key(k + 1, f, 16) != rsx_vn_key(k, f, 16), "rsx_vn_key: all-F4 keeps the float4 key, native vectors differ");
    }
    part1();
    part2();
    part3();
    part4_off();
    part4_on();
    part5();
    if (!getenv("VN_NO_TIME")) timing();
    printf(g_fail ? "[FAIL] test_vtx_native\n" : "[PASS] test_vtx_native\n");
    return g_fail;
}
