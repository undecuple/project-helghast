/* Host test for KZ3 patch 2236 part A (KZ3_PPU_ISA): the four-lane vmaddfp / vnmsubfp of runtime/ppu/ppu_vmx.h, built
 * with -msse4.1 -mfma, against the unchanged scalar path built with -msse4.1 -mno-fma (the reference), bit for bit.
 * The same file is compiled three times (test_ppu_vmx_fma.sh):
 *   -DROLE=ref  ppu_vmx.h with -mno-fma            -> ref_* wrappers (scalar path, the pre-2236 code)
 *   -DROLE=isa  ppu_vmx.h with -mfma               -> isa_* wrappers (VMX_SIMD_FMA path)
 *   no ROLE     the driver, built without FMA: runs every operand set through both and counts differing bits.
 * Operand sets: random words, mid exponents, products made to nearly cancel the addend, all lane combinations of the
 * specials (+-0, +-denormal min/max, +-FLT_MIN/MAX, +-inf, qNaN/sNaN with payloads), exact zero results, denormal
 * inputs and results; each with VSCR 0 and VSCR[NJ]. Exit 0 = no difference, 1 = a difference, 77 = no host FMA. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define CAT_(a, b) a##_##b
#define CAT(a, b) CAT_(a, b)

#ifdef ROLE
#include "ppu_vmx.h"
void CAT(ROLE, maddfp)(void* d, const void* a, const void* b, const void* c, uint32_t vscr) { vmx_vmaddfp(d, a, b, c, vscr); }
void CAT(ROLE, nmsubfp)(void* d, const void* a, const void* b, const void* c, uint32_t vscr) { vmx_vnmsubfp(d, a, b, c, vscr); }
float  CAT(ROLE, fmaf)(float x, float y, float z) { return fmaf(x, y, z); }
double CAT(ROLE, fma)(double x, double y, double z) { return fma(x, y, z); }
int CAT(ROLE, simd)(void) {
#ifdef VMX_SIMD_FMA
    return 1;
#else
    return 0;
#endif
}
#else

typedef void (*vop)(void*, const void*, const void*, const void*, uint32_t);
void ref_maddfp(void*, const void*, const void*, const void*, uint32_t);
void ref_nmsubfp(void*, const void*, const void*, const void*, uint32_t);
void isa_maddfp(void*, const void*, const void*, const void*, uint32_t);
void isa_nmsubfp(void*, const void*, const void*, const void*, uint32_t);
float ref_fmaf(float, float, float); float isa_fmaf(float, float, float);
double ref_fma(double, double, double); double isa_fma(double, double, double);
int ref_simd(void); int isa_simd(void);

#define NJ 0x00010000u
static uint64_t rng = 0x9E3779B97F4A7C15ull;
static uint32_t r32(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 16); }
static uint64_t r64(void) { return (uint64_t)r32() << 32 | r32(); }
static uint32_t fu(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static float uf(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint64_t du(double f) { uint64_t u; memcpy(&u, &f, 8); return u; }
static double ud(uint64_t u) { double f; memcpy(&f, &u, 8); return f; }
static void put(uint8_t* v, int i, uint32_t x) { v[4 * i] = x >> 24; v[4 * i + 1] = x >> 16; v[4 * i + 2] = x >> 8; v[4 * i + 3] = x; }
static uint32_t get(const uint8_t* v, int i) {
    return (uint32_t)v[4 * i] << 24 | (uint32_t)v[4 * i + 1] << 16 | (uint32_t)v[4 * i + 2] << 8 | v[4 * i + 3];
}

static long n_vec, n_diff, n_nj_diff, n_zero_cases;
static const char* first_set;
static void one(const char* set, const uint8_t* a, const uint8_t* b, const uint8_t* c)
{
    static const vop ref[2] = {ref_maddfp, ref_nmsubfp}, isa[2] = {isa_maddfp, isa_nmsubfp};
    static const uint32_t vs[2] = {0, NJ};
    for (int op = 0; op < 2; op++)
        for (int s = 0; s < 2; s++) {
            uint8_t r1[16], r2[16];
            memset(r1, 0xA5, 16); memset(r2, 0x5A, 16);
            ref[op](r1, a, b, c, vs[s]);
            isa[op](r2, a, b, c, vs[s]);
            n_vec++;
            if (memcmp(r1, r2, 16)) {
                n_diff++;
                if (s) n_nj_diff++;
                if (n_diff <= 4) {
                    fprintf(stderr, "[test_ppu_vmx_fma] diff set=%s op=%s vscr=%s\n", set, op ? "vnmsubfp" : "vmaddfp", s ? "NJ" : "0");
                    for (int i = 0; i < 4; i++)
                        fprintf(stderr, "    a=%08X b=%08X c=%08X ref=%08X isa=%08X\n", get(a, i), get(b, i), get(c, i), get(r1, i), get(r2, i));
                }
                if (!first_set) first_set = set;
            }
        }
}
static void lanes(const char* set, const uint32_t* aw, const uint32_t* bw, const uint32_t* cw)
{
    uint8_t a[16], b[16], c[16];
    for (int i = 0; i < 4; i++) { put(a, i, aw[i]); put(b, i, bw[i]); put(c, i, cw[i]); }
    one(set, a, b, c);
}
static uint32_t mid(void) { return (r32() & 0x807FFFFFu) | ((100u + r32() % 55u) << 23); }
static uint32_t denorm(void) { return (r32() & 0x807FFFFFu) | 1u; }

int main(int argc, char** argv)
{
    long nrand = argc > 1 ? atol(argv[1]) : 5000000;   /* vectors: 4 words each, 20M words per operand */
    __builtin_cpu_init();
    if (!__builtin_cpu_supports("fma") || !__builtin_cpu_supports("avx")) {
        printf("[test_ppu_vmx_fma] SKIP: host CPU has no FMA3/AVX\n");
        return 77;
    }
    if (ref_simd() != 0 || isa_simd() != 1) {
        printf("[test_ppu_vmx_fma] FAIL: build roles wrong (ref simd=%d, want 0; isa simd=%d, want 1)\n", ref_simd(), isa_simd());
        return 1;
    }
    uint32_t A[4], B[4], C[4];
    /* 1. random words */
    for (long n = 0; n < nrand; n++) { for (int i = 0; i < 4; i++) { A[i] = r32(); B[i] = r32(); C[i] = r32(); } lanes("random", A, B, C); }
    /* 2. mid exponents (the common case: finite, normal, no overflow) */
    for (long n = 0; n < nrand / 4; n++) { for (int i = 0; i < 4; i++) { A[i] = mid(); B[i] = mid(); C[i] = mid(); } lanes("mid", A, B, C); }
    /* 3. nearly cancelling: b = -(a*c) (vmaddfp) or +(a*c) (vnmsubfp) rounded to float, nudged by a few ulps, so the
     *    fused result is the product's rounding error: an unfused multiply-add gets it wrong */
    for (long n = 0; n < nrand / 4; n++) {
        for (int i = 0; i < 4; i++) {
            A[i] = mid(); C[i] = (mid() & 0x3FFFFFFFu) | 0x3F000000u;
            float p = uf(A[i]) * uf(C[i]);
            uint32_t pb = fu((n & 1) ? -p : p);
            pb += (int32_t)(r32() % 5u) - 2;
            B[i] = pb;
        }
        lanes("cancel", A, B, C);
    }
    /* 4. specials, every lane combination */
    static const uint32_t sp[] = {0x00000000u, 0x80000000u, 0x00000001u, 0x80000001u, 0x007FFFFFu, 0x807FFFFFu,
                                  0x00800000u, 0x80800000u, 0x7F7FFFFFu, 0xFF7FFFFFu, 0x7F800000u, 0xFF800000u,
                                  0x7FC00000u, 0xFFC12345u, 0x7F812345u, 0xFFA00001u, 0x3F800000u, 0xBF800000u,
                                  0x40000000u, 0x00400000u};
    const int ns = (int)(sizeof sp / sizeof sp[0]);
    for (int x = 0; x < ns; x++)
        for (int y = 0; y < ns; y++)
            for (int z = 0; z < ns; z++) {
                for (int i = 0; i < 4; i++) { A[i] = sp[(x + i) % ns]; B[i] = sp[(y + 3 * i) % ns]; C[i] = sp[(z + 7 * i) % ns]; }
                lanes("special", A, B, C);
            }
    /* 5. exact zero results: a*c == b (vnmsubfp gives -0) and a*c == -b (vmaddfp gives +0), incl. x=z=y=1 */
    for (long n = 0; n < 100000; n++) {
        for (int i = 0; i < 4; i++) {
            const int32_t ia = (int32_t)(r32() % 4001u) - 2000, ic = (int32_t)(r32() % 4001u) - 2000;
            A[i] = fu((float)ia); C[i] = fu((float)ic);
            B[i] = fu((n & 1) ? (float)(ia * ic) : -(float)(ia * ic));
        }
        if (n == 0) { for (int i = 0; i < 4; i++) { A[i] = C[i] = B[i] = 0x3F800000u; } }
        lanes("zero", A, B, C);
        n_zero_cases++;
    }
    /* 6. denormal inputs (flushed under NJ) and products that land in the denormal range (result flush) */
    for (long n = 0; n < nrand / 8; n++) {
        for (int i = 0; i < 4; i++) {
            const uint32_t k = r32() % 4u;
            A[i] = k == 0 ? denorm() : (k == 1 ? (r32() & 0x80000000u) | ((1u + r32() % 40u) << 23) | (r32() & 0x7FFFFFu) : mid());
            C[i] = k == 1 ? (r32() & 0x80000000u) | ((1u + r32() % 60u) << 23) | (r32() & 0x7FFFFFu)
                          : (k == 2 ? denorm() : (r32() & 0x807FFFFFu) | (150u << 23));
            B[i] = (r32() & 1) ? denorm() : (r32() & 3) ? 0x00000000u : mid();
        }
        lanes("denormal", A, B, C);
    }
    /* scalar fma / fmaf: the -mfma build inlines them to vfmadd*; must equal the library call (a NaN equals a NaN:
     * which operand's payload x86 propagates depends on the vfmadd form the compiler picks) */
    long sdiff = 0, scnt = 0;
    for (long n = 0; n < nrand / 4; n++) {
        float x = uf(n & 1 ? r32() : mid()), y = uf(n & 1 ? r32() : mid()), z = uf(n & 1 ? r32() : mid());
        float f1 = ref_fmaf(x, y, z), f2 = isa_fmaf(x, y, z);
        if (fu(f1) != fu(f2) && !(isnan(f1) && isnan(f2))) { if (++sdiff <= 4) fprintf(stderr, "  fmaf %08X %08X %08X: %08X vs %08X\n", fu(x), fu(y), fu(z), fu(f1), fu(f2)); }
        double dx = ud(r64()), dy = ud(r64()), dz = ud(r64());
        if (n & 2) { dx = (double)x; dy = (double)y; dz = -(double)x * (double)y + ud(r64() & 0x3FFFFFFFFFFFull); }
        double d1 = ref_fma(dx, dy, dz), d2 = isa_fma(dx, dy, dz);
        if (du(d1) != du(d2) && !(isnan(d1) && isnan(d2))) { if (++sdiff <= 4) fprintf(stderr, "  fma %016llX: %016llX vs %016llX\n", (unsigned long long)du(dx), (unsigned long long)du(d1), (unsigned long long)du(d2)); }
        scnt += 2;
    }
    printf("[test_ppu_vmx_fma] vectors=%ld diff=%ld (nj=%ld) first_set=%s zero_cases=%ld scalar=%ld scalar_diff=%ld\n",
           n_vec, n_diff, n_nj_diff, first_set ? first_set : "-", n_zero_cases, scnt, sdiff);
    if (n_diff || sdiff) { printf("[test_ppu_vmx_fma] FAIL\n"); return 1; }
    printf("[test_ppu_vmx_fma] PASS\n");
    return 0;
}
#endif
