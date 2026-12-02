/* Host test for KZ3 patch 2235 (KZ3_VTX_NATIVE=1 draws native): the parts of the drawing mode that run without a GPU.
 *
 *  (a) translator: rsx_vp_decompile_native_ex with an all-zero (or NULL, or FLOAT-only) vector is byte-equal to
 *      rsx_vp_decompile_compact_ex; with native codes every integer/CMP register is declared uint4 and decoded through
 *      vn_comp(<code>u, ...) with the t21 table and the RSX_VN_SHARED text emitted once, FLOAT n<4 stays float4.
 *  (b) input layout (rsx_vn_il): format byte size = rsx_vn_bytes, UINT formats exactly where the HLSL says uint4,
 *      offsets = rsx_vn_layout's running sum, float4 layouts = the old elements (slot*16, attr*16 unpacked).
 *  (c) keys: rsx_vn_key separates format vectors and keeps an all-F4 key; rsx_vn_key_stride = count*16 for native.
 *  (d) rsx_vn_sig is exact: every single-slot change of every code changes it.
 *  (e) PSO key memo: inputs differing only in lay_fmt are never a HIT.
 *  (f) HALF through the integer prologue: all 65,536 halves, every position, = rsx_vertex_decode_element.
 *  (g) template v3: round trip of a float4 and a NATIVE record; a v2 file reads back with attr_fmt/f4_key zero and
 *      every other field equal; another record size is refused.
 * The shell script adds the negative controls (each mutation must make this test FAIL) and source checks. */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rsx_vtx_gpu.h"
#include "rsx_vtx_native.h"
#include "rsx_vp_decompiler.h"
#include "rsx_test_programs.h"
#include "rsx_pso_keymemo.h"
#include "rsx_pso_template.h"
#include "rsx_vertex_formats.h"

u32 rsx_dsp_vertex_data_base_offset(const rsx_dispatch* rsx) { (void)rsx; return 0; }
void rsx_dsp_get_vertex_attr(const rsx_dispatch* rsx, u32 index, rsx_dsp_vertex_attr* out) { (void)rsx; (void)index; memset(out, 0, sizeof(*out)); }
void rsx_dsp_vertex_default(const rsx_dispatch* rsx, u32 attr, float out[4]) { (void)rsx; (void)attr; out[0] = out[1] = out[2] = 0; out[3] = 1; }

static int g_fail;
#define CHECK(cond, ...) do { if (cond) printf("[PASS] " __VA_ARGS__); else { printf("[FAIL] " __VA_ARGS__); g_fail = 1; } printf("\n"); } while (0)
static u64 g_rng = 0x9E3779B97F4A7C15ull;
static u32 rnd(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return (u32)(g_rng >> 11); }
static float g_lut[RSX_VG_LUT_WORDS];

/* ---- (a) translator ---- */
static u8 g_vp[16 * 16];
static char g_h1[256 * 1024], g_h2[256 * 1024];
static u32 build_vp(void)   /* MOV o[k] = v[k] for k = 0..9: reads registers 0..9 */
{
    for (u32 k = 0; k < 10u; k++) rsx_test_vp_mov_out(g_vp + k * 16u, k, RSX_TEST_VP_SWZ_IDENT, k, k == 9u);
    return 10u;
}
static int count_of(const char* h, const char* needle)
{
    int n = 0;
    for (const char* p = strstr(h, needle); p; p = strstr(p + 1, needle)) n++;
    return n;
}
static void part_a(void)
{
    const u32 n = build_vp(), mask = 0x3FFu;
    const int r0 = rsx_vp_decompile_compact_ex(g_vp, n * 16u, 0u, mask, g_h1, sizeof g_h1);
    u8 z[16] = {0};
    const int r1 = rsx_vp_decompile_native_ex(g_vp, n * 16u, 0u, mask, z, g_h2, sizeof g_h2);
    CHECK(r0 > 0 && r1 == r0 && !strcmp(g_h1, g_h2), "(a) all-zero vector: native_ex text = compact_ex text byte for byte (%u bytes)", (u32)strlen(g_h1));
    const int r2 = rsx_vp_decompile_native_ex(g_vp, n * 16u, 0u, mask, NULL, g_h2, sizeof g_h2);
    CHECK(r2 == r0 && !strcmp(g_h1, g_h2), "(a) NULL vector: compact_ex text");
    u8 fl[16] = {0}; fl[1] = RSX_VN_F32_1; fl[2] = RSX_VN_F32_2; fl[3] = RSX_VN_F32_3;
    const int r3 = rsx_vp_decompile_native_ex(g_vp, n * 16u, 0u, mask, fl, g_h2, sizeof g_h2);
    CHECK(r3 == r0 && !strcmp(g_h1, g_h2), "(a) FLOAT n=1..3 only: float4 inputs, no prologue, compact_ex text");

    u8 f[16] = {0};
    for (u32 a = 0; a < 10u; a++) f[a] = (u8)a;   /* register a gets code a: every code once */
    const int r4 = rsx_vp_decompile_native_ex(g_vp, n * 16u, 0u, mask, f, g_h2, sizeof g_h2);
    int decl_ok = 1, use_ok = 1;
    for (u32 a = 0; a < 10u; a++) {
        char d[64], u[96];
        const int ui = rsx_vn_is_uint(f[a]);
        snprintf(d, sizeof d, "%s a%u:ATTR%u;", ui ? "uint4" : "float4", a, a);
        if (count_of(g_h2, d) != 1) { decl_ok = 0; printf("  missing declaration '%s'\n", d); }
        if (ui) snprintf(u, sizeof u, "v[%u]=float4(vn_comp(%uu,input.a%u.x,input.a%u.x,0u),", a, (u32)f[a], a, a);
        else snprintf(u, sizeof u, "v[%u]=input.a%u;", a, a);
        if (count_of(g_h2, u) != 1) { use_ok = 0; printf("  missing use '%s'\n", u); }
        if (ui) {
            snprintf(u, sizeof u, "vn_comp(%uu,input.a%u.w,input.a%u.x,3u));", (u32)f[a], a, a);
            if (count_of(g_h2, u) != 1) { use_ok = 0; printf("  missing use '%s'\n", u); }
        }
    }
    CHECK(r4 > 0 && decl_ok, "(a) codes 0-9: uint4 exactly for HALF/SNORM16/UNORM8/CMP, float4 for F4 and FLOAT n<4");
    CHECK(use_ok, "(a) every uint4 register decoded by vn_comp(<code>u, comp, comp0, c) for c = 0..3; float registers copied");
    const char* shared = RSX_VN_SHARED(RSX_VN_TEXT);
    CHECK(count_of(g_h2, "ByteAddressBuffer vn_lut : register(t21);") == 1 && count_of(g_h2, shared) == 1 &&
          count_of(g_h2, "#define VN_LUT(i) asfloat(vn_lut.Load((i) * 4u))") == 1 &&
          strstr(g_h2, shared) < strstr(g_h2, "VSOutput main("),
          "(a) prologue: t21 table, the RSX_VN_SHARED text once, before main");
    CHECK(!strstr(g_h1, "vn_lut") && !strstr(g_h1, "uint4"), "(a) float4 text has no native trace");
}

/* ---- (b) input layout ---- */
static const struct { u8 dxgi, bytes, is_uint; } k_dxgi[] = {   /* dxgiformat.h numbers and sizes, written independently */
    { 2, 16, 0 }, { 6, 12, 0 }, { 12, 8, 1 }, { 16, 8, 0 }, { 30, 4, 1 }, { 36, 4, 1 }, { 41, 4, 0 }, { 42, 4, 1 } };
static int dxgi_info(u8 d, u8* bytes, u8* is_uint)
{
    for (u32 i = 0; i < sizeof k_dxgi / sizeof k_dxgi[0]; i++)
        if (k_dxgi[i].dxgi == d) { *bytes = k_dxgi[i].bytes; *is_uint = k_dxgi[i].is_uint; return 1; }
    return 0;
}
static void random_layout(rsx_vertex_layout_plan* l, u8 fba[16])
{
    const u32 mask = (rnd() & 0xFFFFu) | 1u;
    rsx_vertex_layout_plan_init(l, mask);
    memset(fba, 0, 16);
    for (u32 a = 0; a < 16u; a++) fba[a] = (u8)(rnd() % RSX_VN_CODES);
    if (rnd() & 1u) rsx_vn_layout(l, fba);
}
static void part_b(void)
{
    unsigned long long bad_size = 0, bad_class = 0, bad_off = 0, bad_f4 = 0, layouts = 0;
    for (u32 c = 0; c < RSX_VN_CODES; c++) {
        u8 b = 0, u = 0;
        if (!dxgi_info(rsx_vn_dxgi[c], &b, &u) || b != rsx_vn_bytes[c]) bad_size++;
        if (u != (u8)rsx_vn_is_uint(c)) bad_class++;
    }
    for (u32 it = 0; it < 20000u; it++) {
        rsx_vertex_layout_plan l; u8 fba[16];
        random_layout(&l, fba);
        rsx_vn_ie ie[16];
        const u32 n = rsx_vn_il(l.count, l.attrs, l.fmt, 1, 1, ie);
        u32 sum = 0;
        for (u32 s = 0; s < n; s++) {
            u8 b = 0, u = 0;
            dxgi_info(ie[s].dxgi, &b, &u);
            if (ie[s].sem != l.attrs[s] || ie[s].off != l.off[s] || ie[s].off != sum) bad_off++;
            if (b != rsx_vn_bytes[l.fmt[s]] || ie[s].dxgi != rsx_vn_dxgi[l.fmt[s]]) bad_size++;
            sum += b;
        }
        if (n != l.count || sum != l.stride) bad_off++;
        /* float4: NULL formats, and the unpacked / unmasked forms, are the old elements */
        rsx_vn_ie f4[16];
        rsx_vn_il(l.count, l.attrs, NULL, 1, 1, f4);
        for (u32 s = 0; s < n; s++) if (f4[s].dxgi != 2 || f4[s].off != s * 16u || f4[s].sem != l.attrs[s]) bad_f4++;
        rsx_vn_il(l.count, l.attrs, l.fmt, 1, 0, f4);
        for (u32 s = 0; s < n; s++) if (f4[s].dxgi != 2 || f4[s].off != l.attrs[s] * 16u) bad_f4++;
        rsx_vn_il(16, NULL, l.fmt, 0, 1, f4);
        for (u32 s = 0; s < 16u; s++) if (f4[s].dxgi != 2 || f4[s].off != s * 16u || f4[s].sem != s) bad_f4++;
        layouts++;
    }
    CHECK(!bad_size, "(b) DXGI byte size = rsx_vn_bytes for every code and every slot (%llu bad)", bad_size);
    CHECK(!bad_class, "(b) UINT formats exactly for the uint4 (vn_comp) codes");
    CHECK(!bad_off, "(b) %llu layouts: offsets = rsx_vn_layout off[] = running sum, stride = sum, semantics = attrs (%llu bad)", layouts, bad_off);
    CHECK(!bad_f4, "(b) float4 elements: R32G32B32A32_FLOAT at slot*16 (packed), attr*16 (unpacked), slot (unmasked) (%llu bad)", bad_f4);
}

/* ---- (c) keys, (d) signature ---- */
static void part_cd(void)
{
    unsigned long long same = 0, kept = 0, stride_bad = 0, sig_bad = 0, sig_n = 0;
    for (u32 it = 0; it < 20000u; it++) {
        const u64 k = ((u64)rnd() << 32) | rnd();
        u8 a[16] = {0}, b[16];
        const u32 cnt = 1u + rnd() % 16u;
        for (u32 i = 0; i < cnt; i++) a[i] = (u8)(rnd() % RSX_VN_CODES);
        memcpy(b, a, 16);
        const u32 s = rnd() % cnt;
        b[s] = (u8)((b[s] + 1u + rnd() % (RSX_VN_CODES - 1u)) % RSX_VN_CODES);
        if (rsx_vn_key(k, a, cnt) == rsx_vn_key(k, b, cnt)) same++;
        u8 z[16] = {0};
        if (rsx_vn_key(k, z, cnt) != k) kept++;
    }
    for (u32 it = 0; it < 2000u; it++) {
        rsx_vertex_layout_plan l; u8 fba[16];
        random_layout(&l, fba);
        const int nat = rsx_vn_sig(&l) != 0;
        if (rsx_vn_key_stride(&l) != (nat ? (u32)l.count * 16u : l.stride) || (!nat && l.stride != (u32)l.count * 16u)) stride_bad++;
    }
    /* every (slot, code) single change from many bases changes the signature, and from zero all 16 x 9 are distinct */
    for (u32 it = 0; it < 200u; it++) {
        rsx_vertex_layout_plan l; memset(&l, 0, sizeof l); l.count = 16;
        for (u32 s = 0; s < 16u; s++) l.fmt[s] = it ? (u8)(rnd() % RSX_VN_CODES) : 0;
        const u64 base = rsx_vn_sig(&l);
        for (u32 s = 0; s < 16u; s++)
            for (u32 c = 0; c < RSX_VN_CODES; c++) {
                if (c == l.fmt[s]) continue;
                rsx_vertex_layout_plan m = l; m.fmt[s] = (u8)c;
                sig_n++;
                if (rsx_vn_sig(&m) == base) sig_bad++;
            }
    }
    {
        static u64 seen[16 * RSX_VN_CODES]; u32 ns = 0; int dup = 0;
        for (u32 s = 0; s < 16u; s++)
            for (u32 c = 1; c < RSX_VN_CODES; c++) {
                rsx_vertex_layout_plan m; memset(&m, 0, sizeof m); m.count = 16; m.fmt[s] = (u8)c;
                const u64 v = rsx_vn_sig(&m);
                for (u32 j = 0; j < ns; j++) dup |= seen[j] == v;
                dup |= v == 0;
                seen[ns++] = v;
            }
        if (dup) sig_bad++;
    }
    CHECK(!same, "(c) rsx_vn_key: one slot's code changed -> another key (%llu collisions in 20000)", same);
    CHECK(!kept, "(c) rsx_vn_key: an all-F4 vector keeps the float4 key");
    CHECK(!stride_bad, "(c) rsx_vn_key_stride: count*16 for a native layout, the stride otherwise");
    CHECK(!sig_bad, "(d) rsx_vn_sig exact: %llu single-slot changes all change it; 16 x 9 one-slot vectors distinct and non-zero", sig_n);
}

/* ---- (e) key memo ---- */
static void part_e(void)
{
    rsx_pkm_in a, b;
    memset(&a, 0, sizeof a);
    a.lay_on = 1; a.lay_mask = 0x0F; a.lay_stride = 32; a.packed = 1;
    b = a; b.lay_fmt = 0x9u;
    const int w1 = rsx_pkm_classify(&a, 1, &a, 1), w2 = rsx_pkm_classify(&a, 1, &b, 1), w3 = rsx_pkm_classify(&b, 1, &a, 1);
    CHECK(w1 == RSX_PKM_HIT && w2 == RSX_PKM_MISS_LAYOUT && w3 == RSX_PKM_MISS_LAYOUT,
          "(e) memo: inputs differing only in lay_fmt are a layout miss, never a HIT (%d %d %d)", w1, w2, w3);
}

/* ---- (f) HALF through the integer prologue ---- */
static void part_f(void)
{
    unsigned long long bad = 0, n = 0;
    for (u32 h = 0; h < 65536u; h++)
        for (u32 pos = 0; pos < 4u; pos++)
            for (u32 size = 1; size <= 4u; size++) {
                if (pos >= size) continue;
                u8 be[8];
                for (u32 c = 0; c < 4u; c++) { const u32 v = c == pos ? h : (rnd() & 0xFFFFu); be[2 * c] = (u8)(v >> 8); be[2 * c + 1] = (u8)v; }
                float want[4], got[4];
                rsx_vertex_decode_element(RSX_VTX_TYPE_HALF, size, be, want);
                const u8 code = rsx_vn_code(RSX_VTX_TYPE_HALF, size, 0, 0, 0, RSX_VN_MODE_ON);
                u8 nat[16]; memset(nat, 0xCD, sizeof nat);
                rsx_vn_repack_one(code, be, size, nat);
                rsx_vn_decode_slot(code, nat, got);
                n++;
                if (memcmp(got, want, 16) && bad++ < 4) {
                    u32 g[4], w[4]; memcpy(g, got, 16); memcpy(w, want, 16);
                    printf("  half %04X pos %u size %u: got %08X %08X %08X %08X want %08X %08X %08X %08X\n", h, pos, size,
                           g[0], g[1], g[2], g[3], w[0], w[1], w[2], w[3]);
                }
            }
    CHECK(!bad && rsx_vn_class[RSX_VN_H16_2] == RSX_VN_CLASS_UTAB && rsx_vn_class[RSX_VN_H16_4] == RSX_VN_CLASS_UTAB,
          "(f) HALF as UINT + integer prologue: %llu elements (all 65,536 halves in every position, sizes 1-4) = the CPU decode, %llu bad", n, bad);
}

/* ---- (g) template v3 ---- */
static void fill_rec(rsx_pt_rec* r, uint64_t key)
{
    memset(r, 0, sizeof *r);
    uint8_t* p = (uint8_t*)r;
    for (size_t i = 0; i < offsetof(rsx_pt_rec, attr_fmt); i++) p[i] = (uint8_t)rnd();
    r->key = key; r->rs_words = 32; r->layout_count = 3;
}
static void part_g(const char* dir)
{
    char v3[512], v2[512], bad[512];
    snprintf(v3, sizeof v3, "%s/v3.kzpt", dir); snprintf(v2, sizeof v2, "%s/v2.kzpt", dir); snprintf(bad, sizeof bad, "%s/bad.kzpt", dir);
    rsx_pt_rec r[2];
    fill_rec(&r[0], 0x1111);
    fill_rec(&r[1], 0x2222);
    r[1].flags |= RSX_PT_FLAG_NATIVE; r[1].attr_fmt[0] = RSX_VN_H16_2; r[1].attr_fmt[2] = RSX_VN_CMP; r[1].f4_key = 0x1111;
    CHECK(sizeof(rsx_pt_rec) == 584 && RSX_PT_REC_V2_SIZE == 560 && RSX_PT_VERSION == 3 && RSX_PT_FLAG_NATIVE == (1u << 24),
          "(g) v3 record: 584 bytes, v2 prefix 560, version 3, NATIVE flag bit 24");
    rsx_pt_rec* got = NULL; uint32_t n = 0, dropped = 0, flags = 0;
    CHECK(rsx_pt_write(v3, r, 2, RSX_PT_FLAG_BUFFERED) == 0 && rsx_pt_read(v3, &got, &n, &dropped, &flags) == 0 && n == 2 &&
          !memcmp(got, r, sizeof r), "(g) v3 round trip (float4 + NATIVE record) byte for byte");
    free(got); got = NULL;
    /* a v2 file: header version 2, record size 560, the records' first 560 bytes */
    FILE* f = fopen(v2, "wb");
    rsx_pt_hdr h = { RSX_PT_MAGIC, 2u, RSX_PT_REC_V2_SIZE, RSX_PT_KEYVER, RSX_PT_FLAG_BUFFERED, 2 };
    int wr = f && fwrite(&h, sizeof h, 1, f) == 1 && fwrite(&r[0], RSX_PT_REC_V2_SIZE, 1, f) == 1 && fwrite(&r[1], RSX_PT_REC_V2_SIZE, 1, f) == 1;
    if (f) fclose(f);
    int v2ok = wr && rsx_pt_read(v2, &got, &n, &dropped, &flags) == 0 && n == 2;
    for (uint32_t i = 0; v2ok && i < 2; i++) {
        static const uint8_t zero[16] = {0};
        v2ok = !memcmp(&got[i], &r[i], RSX_PT_REC_V2_SIZE) && !memcmp(got[i].attr_fmt, zero, 16) && got[i].f4_key == 0;
    }
    CHECK(v2ok, "(g) v2 file: read with attr_fmt and f4_key zero, every v2 field equal");
    free(got); got = NULL;
    f = fopen(bad, "wb");
    rsx_pt_hdr hb = { RSX_PT_MAGIC, RSX_PT_VERSION, RSX_PT_REC_V2_SIZE, RSX_PT_KEYVER, 0, 0 };   /* v3 header, v2 size */
    if (f) { fwrite(&hb, sizeof hb, 1, f); fclose(f); }
    const int rb1 = rsx_pt_read(bad, &got, &n, &dropped, &flags);
    f = fopen(bad, "wb");
    rsx_pt_hdr hc = { RSX_PT_MAGIC, 2u, (uint32_t)sizeof(rsx_pt_rec), RSX_PT_KEYVER, 0, 0 };     /* v2 header, v3 size */
    if (f) { fwrite(&hc, sizeof hc, 1, f); fclose(f); }
    const int rb2 = rsx_pt_read(bad, &got, &n, &dropped, &flags);
    CHECK(rb1 == -2 && rb2 == -2, "(g) a record size that does not match its version is refused (%d %d)", rb1, rb2);
    /* The key rule ld_pt_rec_ok applies (key = rsx_vn_key(f4_key, attr_fmt, layout_count)). ld_pt_rec_ok itself, the
     * prewarm filter, ld_pt_note, ld_pso_key_tail and ld_vn_prepare live in rsx_live_draw.c (D3D12) and are only
     * source-checked by the .sh, not run here. */
    uint8_t fm[16]; memcpy(fm, r[1].attr_fmt, 16);
    const uint64_t nk = rsx_vn_key(r[1].f4_key, fm, r[1].layout_count);
    fm[2] = RSX_VN_U8N_4;
    CHECK(nk != r[1].f4_key && rsx_vn_key(r[1].f4_key, fm, r[1].layout_count) != nk,
          "(g) rsx_vn_key depends on attr_fmt: an altered attr_fmt gives another key (the rule ld_pt_rec_ok checks; ld_pt_rec_ok not run)");
}

int main(int argc, char** argv)
{
    rsx_vg_lut_build(g_lut);
    rsx_vn_set_lut(g_lut);
    part_a();
    part_b();
    part_cd();
    part_e();
    part_f();
    part_g(argc > 1 ? argv[1] : ".");
    printf(g_fail ? "[FAIL] test_vtx_native2\n" : "[PASS] test_vtx_native2\n");
    return g_fail;
}
