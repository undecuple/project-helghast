// S13 MotionBlur (ovl241): idx1 RGBM bytes [M,R,G,B] + idx2 velocity [strength, vx code, vy code, -]
// -> idx2 in place (the velocity word is read and the result written by the same thread, taps read idx1 only).
//   per tap: x = {255,R,G,B}/256, T = x * (1 + M/16)
//   12 taps along +-velocity, signed scales {3020,2520,1960,1400,840,280}, the six taps of the minus side first;
//   dx = floor(vx*scale / 2^20) with vx = 16*vx_code - 2048, dy = floor(vy*scale / 2^16) with vy = vy_code - 128;
//   sum = T11 + ... with tap 0 and tap 6 at weight 0.5; out = low byte of floor(256 * strength/256 * sum / sum.x).
// Float steps: the SPU helpers' sequence (fma per tap, fa chain with fma(T, 0.5, sum) at taps 6 and 0, rec = fi(s0, frest(s0)),
// fm, fm, cfltu 165), exact against gpost_s13 (tolerance 0). lifted job_011f7d00 @0x51F0 (unpack), @0x5700..0x5A74 (row loop).
// Taps reach [-6,+5] pixels; reads of idx1 clamp to the surface rectangle (staged halo, then image edge).
cbuffer C : register(b0)
{
    int4 Dst;   // x = base of idx2 (0,0), y = pitch in pixels, z = width, w = height
    int4 Src;   // idx1: x = base of (0,0), y = pitch in pixels, z = xmin, w = ymin (relative to the tile origin)
    int4 Lim;   // idx1: x = xmax, y = ymax
};
StructuredBuffer<uint>   idx1 : register(t0);
RWStructuredBuffer<uint> idx2 : register(u4);

#ifdef NEGCTL
#define HALF 0.25
#else
#define HALF 0.5
#endif

// The game's SPU job runs in the port on the toolkit's float helpers (patched spu_helpers.h): fa/fm are IEEE single ops
// (round to nearest), the reciprocal is fi(s, frest(s)), and the store is cfltu (floor of 256 x). This shader does the same
// operations in the same order, so the GPU equals the SPU in every byte (tolerance 0; tools/gpost/e36.c is the C twin).
// A D3D12 compiler or driver may contract a multiply and the add that follows into one fused operation although the
// values are `precise` (evidence: run 3 on NVIDIA, vkd3d-shader): nf() ORs the value with a run-time zero, which no
// compiler can see through, so a product is rounded before it is added or subtracted.
static uint ZERO;
float nf(float v) { return asfloat(asuint(v) | ZERO); }
float4 nf4(float4 v) { return float4(nf(v.x), nf(v.y), nf(v.z), nf(v.w)); }
// frest fraction table (spu_frest_fraction_lut, indexed by mantissa bits 22..18)
static const uint FREST[32] = {0x7FFBE0u, 0x7F87A6u, 0x70EF72u, 0x708B40u, 0x638B12u, 0x633AEAu, 0x5792C4u, 0x574AA0u,
                              0x4CCA7Eu, 0x4C9262u, 0x430A44u, 0x42D62Au, 0x3A2E12u, 0x39FDFAu, 0x3215E4u, 0x31F1D2u,
                              0x2AA9BEu, 0x2A85ACu, 0x23D59Au, 0x23BD8Eu, 0x1D8576u, 0x1D8576u, 0x17AD5Au, 0x17AD5Au,
                              0x124543u, 0x124543u, 0x0D392Du, 0x0D392Du, 0x08851Au, 0x08851Au, 0x041D07u, 0x041D07u};
// fi(s, frest(s)) of a positive normal s, as the helpers compute it: e = 253 - exponent(s), b = e << 23 | FREST[...];
// base = b & 0xFFFFFC00, step = (b & 0x3FF) * 2^(e - 140) and y = (s & 0x7FFFF) * 2^-19 (both exact), r = base - step * y
// (the product rounded, then the difference rounded).
float spu_rec(float s)
{
    uint a = asuint(s);
    uint e = 253u - ((a >> 23) & 255u);
    uint b = (e << 23) | (FREST[(a >> 18) & 31u] & 0x7fffffu);
    float base = asfloat(b & 0xfffffc00u);
    precise float step = (float)(b & 0x3ffu) * asfloat((e - 13u) << 23);
    precise float y = (float)(a & 0x7ffffu) * (1.0 / 524288.0);
    precise float r = base - nf(step * y);
    return r;
}
static const int SCALE[6] = {3020, 2520, 1960, 1400, 840, 280};

// floor(a / 2^n): an arithmetic shift (HLSL/SPIR-V % is not C remainder for negative operands everywhere)
int fdiv(int a, int n) { return a >> n; }

float4 tap(int x, int y)
{
    uint w = idx1[Src.x + clamp(y, Src.w, Lim.y) * Src.y + clamp(x, Src.z, Lim.x)];
    // fma(x, M/16, x) with x = {255,R,G,B}/256 is x * (16 + M) / 16 = c * (16 + M) / 4096: an integer below 2^17 times 2^-12,
    // exact in float, so the fused SPU result is this value whatever the rounding
    uint m = w & 255u;
    uint4 c = uint4(255u, (w >> 8) & 255u, (w >> 16) & 255u, w >> 24) * (16u + m);
    precise float4 r = float4(c) * (1.0 / 4096.0);
    return r;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    ZERO = id.x >> 31;
    int x = (int)id.x, y = (int)id.y;
    if (x >= Dst.z || y >= Dst.w) return;
    uint i = (uint)(Dst.x + y * Dst.y + x);
    uint v = idx2[i];
    int vx = 16 * (int)((v >> 8) & 255u) - 2048;
    int vy = (int)((v >> 16) & 255u) - 128;
    float strength = (float)(v & 255u) * (1.0 / 256.0);

    precise float4 sum = float4(0, 0, 0, 0);
    for (int k = 11; k >= 0; --k)
    {
        int factor = k < 6 ? -SCALE[min(k, 5)] : SCALE[max(k - 6, 0)];   // clamped: an unrolled dead branch must not index out of range
        float4 t = tap(x + fdiv(vx * factor, 20), y + fdiv(vy * factor, 16));
        sum += (k == 6 || k == 0) ? t * HALF : t;
    }
    precise float4 q = floor(sum * spu_rec(sum.x) * strength * 256.0);
    uint4 b = uint4(clamp(q, 0.0, 4.0e9)) & 255u;   // clamp first: an out-of-range float to uint cast is undefined
    idx2[i] = b.x | (b.y << 8) | (b.z << 16) | (b.w << 24);
}
