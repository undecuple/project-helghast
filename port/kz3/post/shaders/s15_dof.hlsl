// S15 DepthOfField (ovl242): idx1 RGBM + idx3 CoC stream (byte 0 = c) -> composited over idx2 (RW).
//   sample: x = {255,R,G,B}; v = x + ((M*x) >> 4); s = v/256 * k * (c/256 * k), k = 256/255; channel 0 = the weight.
//   gather: the centre, plus 36 taps of the integer disc x*x+y*y <= 10 (offsets in 1/512 px, scaled by the centre
//   pixel's CoC: floor(512*coord*c/65536) px); skipped when all four CoC bytes of the pixel's aligned 4-group are 0.
//   normalise by sum.x, alpha = min(c/256*k*16, 1), F = min(255, floor(256 * 255/256 * alpha * sum/sum.x)) (clamp compares
//   as a signed word), out = min(255, F + ((B * (256 - F0)) >> 8)).
// Float steps: the SPU helpers' sequence (fm, fm, fm per sample, fa per tap, rec = fi(s0, frest(s0)), fm x3, cfltu 165), exact
// against gpost_s15 (tolerance 0); job_011f9c80 @0x5780 (unpack), @0x51F0..0x5668 (gather, normalise). Group alignment is relative to the
// tile origin (ASSUMPTION: tiles start on multiples of 4 pixels). Taps reach [-6,+5]; reads clamp to the surface rectangle.
cbuffer C : register(b0)
{
    int4 Dst;   // idx2: x = base, y = pitch in pixels, z = width, w = height
    int4 S1;    // idx1: x = base of (0,0), y = pitch, z = xmin, w = ymin
    int4 L1;    // idx1: x = xmax, y = ymax
    int4 S3;    // idx3 as S1
    int4 L3;    // idx3 as L1
};
StructuredBuffer<uint>   idx1 : register(t0);
StructuredBuffer<uint>   idx3 : register(t1);
RWStructuredBuffer<uint> idx2 : register(u4);

#ifdef NEGCTL
#define ALPHA_GAIN 15.0
#else
#define ALPHA_GAIN 16.0
#endif
static const float K = 1.0039216;   // 0x3f808081, 256/255 (a literal: no asfloat in a constant initialiser for fxc)
static const int DX[36] = {-3, -3, -3, -2, -2, -2, -2, -2, -1, -1, -1, -1, -1, -1, -1, 0, 0, 0,
                           0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 3, 3, 3};
static const int DY[36] = {-1, 0, 1, -2, -1, 0, 1, 2, -3, -2, -1, 0, 1, 2, 3, -3, -2, -1,
                           1, 2, 3, -3, -2, -1, 0, 1, 2, 3, -2, -1, 0, 1, 2, -1, 0, 1};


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

// floor(a / 2^n): an arithmetic shift (HLSL/SPIR-V % is not C remainder for negative operands everywhere)
int fdiv(int a, int n) { return a >> n; }
uint coc_at(int x, int y) { return idx3[S3.x + clamp(y, S3.w, L3.y) * S3.y + clamp(x, S3.z, L3.x)] & 255u; }

float4 dof_colour(int x, int y, uint coc)
{
    uint w = idx1[S1.x + clamp(y, S1.w, L1.y) * S1.y + clamp(x, S1.z, L1.x)];
    uint m = w & 255u;
    uint4 ch = uint4(255u, (w >> 8) & 255u, (w >> 16) & 255u, w >> 24);
    ch += (m * ch) >> 4;
    precise float weight = (float)coc * (1.0 / 256.0) * K;
    precise float4 c = float4(ch) * (1.0 / 256.0) * K;
    precise float4 r = nf4(c * weight);
    return r;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    ZERO = id.x >> 31;
    int x = (int)id.x, y = (int)id.y;
    if (x >= Dst.z || y >= Dst.w) return;
    uint coc = coc_at(x, y);
    int g = x & ~3;
    uint gather = coc_at(g, y) | coc_at(g + 1, y) | coc_at(g + 2, y) | coc_at(g + 3, y);

    precise float4 sum = dof_colour(x, y, coc);
    if (gather != 0u)
    {
        for (int block = 0; block < 36; block += 6)
        {
            for (int k = block + 5; k >= block; --k)
            {
                int sx = x + fdiv(DX[k] * (int)coc, 7);
                int sy = y + fdiv(DY[k] * (int)coc, 7);
                sum += dof_colour(sx, sy, coc_at(sx, sy));
            }
        }
    }
    precise float alpha = clamp((float)coc * (1.0 / 256.0) * K * ALPHA_GAIN, 0.0, 1.0);
    uint4 front = uint4(0, 0, 0, 0);
    if (sum.x > 0.0)
    {
        precise float4 q = floor(sum * spu_rec(sum.x) * alpha * (255.0 / 256.0) * 256.0);
        // saturate before the cast: float to uint of an out-of-range value is undefined in SPIR-V
        uint4 u = uint4(clamp(q, 0.0, 4.0e9));
        front = uint4(((u.x > 255u && u.x <= 0x7fffffffu) ? 255u : (u.x & 255u)),
                      ((u.y > 255u && u.y <= 0x7fffffffu) ? 255u : (u.y & 255u)),
                      ((u.z > 255u && u.z <= 0x7fffffffu) ? 255u : (u.z & 255u)),
                      ((u.w > 255u && u.w <= 0x7fffffffu) ? 255u : (u.w & 255u)));
    }
    uint i = (uint)(Dst.x + y * Dst.y + x);
    uint o = idx2[i];
    uint4 b = uint4(o & 255u, (o >> 8) & 255u, (o >> 16) & 255u, o >> 24);
    uint under = 256u - front.x;
    uint4 r = min(front + ((b * under) >> 8), 255u);
    idx2[i] = r.x | (r.y << 8) | (r.z << 16) | (r.w << 24);
}
