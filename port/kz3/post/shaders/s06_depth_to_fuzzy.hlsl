// S6 DepthToFuzzy (ovl243): idx7 big-endian F32 depth -> idx4 byte 0 (near CoC); bytes 1-3 are 0.
// Bit-exact against gpost_s6 (tools/gpost/e36.c) in pure integer arithmetic: no doubles (vkd3d-shader, Wine's
// D3DCompile, cannot compile double casts or multiplies) and no float maths (D3D12 hardware does not promise SPU
// truncation). It is a port of the SPU helpers' exact lanes (spu__fma_lane, spu__fm_lane, spu__cfl_lane, spu__sf_pack):
//   t    = clamp(fma(p0, D, p1), 0, 1)     exact product and sum, truncated to a single (extended range, denormal in = 0)
//   u    = cfltu(fm(t, gain), 165)         gain = fm(fm(p2,255),1/256), built on the CPU (gpost_s6_gain)
//   byte = u & 255                          (saturating cfltu; no clamp to 255, so p2 > 1 wraps)
// Big numbers are 8 limbs of 16 bits (128 bits) in static arrays; every step is a plain loop.
// 20 pixels per SPU loop pass: the last width % 20 pixels of each row are not written.
cbuffer C : register(b0)
{
    int4  Dst;   // x = base pixel of the tile's (0,0), y = pitch in pixels, z = width, w = height
    int4  Src;   // x = base, y = pitch in pixels
    uint4 P;     // x = p0 bits, y = p1 bits, z = gain bits (host order; the shader reads idx7 as big-endian)
};
StructuredBuffer<uint>   idx7 : register(t0);
RWStructuredBuffer<uint> idx4 : register(u4);

#ifdef NEGCTL
#define CF_SCALE 7
#else
#define CF_SCALE 8
#endif

static uint GP[8];   // product
static uint GZ[8];   // addend significand
static uint GA[8];   // higher-exponent term
static uint GB[8];   // lower-exponent term
static uint GR[8];   // result

void zero8()
{
    for (int i = 0; i < 8; ++i) { GP[i] = 0u; GZ[i] = 0u; GA[i] = 0u; GB[i] = 0u; GR[i] = 0u; }
}

// GP = a * b for 24-bit a, b
void mulp(uint a, uint b)
{
    uint x0 = a & 0xffffu, x1 = a >> 16, y0 = b & 0xffffu, y1 = b >> 16;
    uint t0 = x0 * y0;
    uint t1 = x0 * y1 + x1 * y0;
    uint t2 = x1 * y1;
    GP[0] = t0 & 0xffffu;
    uint s = (t0 >> 16) + (t1 & 0xffffu);
    GP[1] = s & 0xffffu;
    s = (s >> 16) + (t1 >> 16) + t2;
    GP[2] = s & 0xffffu;
    GP[3] = s >> 16;
}

// GA = GA << d (d in 0..127)
void shl_a(int d)
{
    uint t[8];
    int q = d >> 4, r = d & 15;
    for (int i = 0; i < 8; ++i)
    {
        int j = i - q;
        uint lo = j >= 0 ? GA[max(j, 0)] : 0u; // both ternary arms are evaluated: keep the index in range
        uint lo2 = j >= 1 ? GA[max(j - 1, 0)] : 0u;
        t[i] = ((lo << r) | (lo2 >> (16 - r))) & 0xffffu;
    }
    for (int k = 0; k < 8; ++k) GA[k] = t[k];
}

// GR = GA + GB
void add_ab()
{
    uint c = 0u;
    for (int i = 0; i < 8; ++i) { uint s = GA[i] + GB[i] + c; GR[i] = s & 0xffffu; c = s >> 16; }
}

// GR = GA - GB (GA >= GB)
void sub_ab()
{
    uint c = 0u;
    for (int i = 0; i < 8; ++i) { uint s = GA[i] - GB[i] - c; GR[i] = s & 0xffffu; c = (s >> 16) & 1u; }
}

// GR = GB - GA (GB >= GA)
void sub_ba()
{
    uint c = 0u;
    for (int i = 0; i < 8; ++i) { uint s = GB[i] - GA[i] - c; GR[i] = s & 0xffffu; c = (s >> 16) & 1u; }
}

// GA > GB: 1, equal: 0, less: -1
int cmp_ab()
{
    for (int i = 7; i >= 0; --i)
    {
        if (GA[i] > GB[i]) return 1;
        if (GA[i] < GB[i]) return -1;
    }
    return 0;
}

// GA = 2 * GA - 1 (GA >= 1)
void dbl_dec_a()
{
    shl_a(1);
    uint c = 1u;
    for (int i = 0; i < 8; ++i) { uint s = GA[i] - c; GA[i] = s & 0xffffu; c = (s >> 16) & 1u; }
}

// Exact value sign * GR * 2^e2 as an SPU single: top 24 bits (truncation), saturate above, flush below
uint pack_r(uint sign, int e2)
{
    int top = -1;
    for (int i = 7; i >= 0; --i)
        if (top < 0 && GR[i] != 0u)
        {
            int b = 0;
            for (int k = 0; k < 16; ++k) if (((GR[i] >> k) & 1u) != 0u) b = k;
            top = i * 16 + b;
        }
    if (top < 0) return 0u;
    int biased = top + e2 + 127;
    if (biased > 255) return sign | 0x7fffffffu;
    if (biased < 1) return 0u;
    uint m = 0u;
    for (int j = 0; j < 24; ++j)
    {
        int bi = top - 23 + j;
        uint bit = bi >= 0 ? (GR[bi >> 4] >> (bi & 15)) & 1u : 0u;
        m |= bit << j;
    }
    return sign | ((uint)biased << 23) | (m & 0x7fffffu);
}

uint bswap(uint w)
{
    return (w >> 24) | ((w >> 8) & 0xff00u) | ((w << 8) & 0xff0000u) | (w << 24);
}

// fma lane of the SPU: x * y + z, the product exact, one truncation
uint fma_lane(uint x, uint y, uint z)
{
    uint bx = (x >> 23) & 255u, by = (y >> 23) & 255u, bz = (z >> 23) & 255u;
    uint sp = (x ^ y) & 0x80000000u, sz = z & 0x80000000u;
    if (bx == 0u || by == 0u) return bz != 0u ? (sz | (z & 0x7fffffffu)) : 0u;
    uint mx = (x & 0x7fffffu) | 0x800000u, my = (y & 0x7fffffu) | 0x800000u;
    int ep = (int)bx + (int)by - 300;
    mulp(mx, my);
    for (int i = 0; i < 8; ++i) GR[i] = GP[i];
    if (bz == 0u) return pack_r(sp, ep);
    uint mz = (z & 0x7fffffu) | 0x800000u;
    int ez = (int)bz - 150;
    GZ[0] = mz & 0xffffu;
    GZ[1] = mz >> 16;
    // term 1 has the higher exponent (the product wins a tie)
    uint s1, s2;
    int e1, e2;
    if (ep >= ez)
    {
        for (int i = 0; i < 8; ++i) { GA[i] = GP[i]; GB[i] = GZ[i]; }
        s1 = sp; s2 = sz; e1 = ep; e2 = ez;
    }
    else
    {
        for (int i = 0; i < 8; ++i) { GA[i] = GZ[i]; GB[i] = GP[i]; }
        s1 = sz; s2 = sp; e1 = ez; e2 = ep;
    }
    int d = e1 - e2;
    if (d > 79)
    {
        if (s1 == s2)
        {
            for (int i = 0; i < 8; ++i) GR[i] = GA[i];
            return pack_r(s1, e1);
        }
        dbl_dec_a();
        for (int i = 0; i < 8; ++i) GR[i] = GA[i];
        return pack_r(s1, e1 - 1);
    }
    shl_a(d);
    if (s1 == s2)
    {
        add_ab();
        return pack_r(s1, e2);
    }
    int c = cmp_ab();
    if (c == 0) return 0u;
    if (c > 0)
    {
        sub_ab();
        return pack_r(s1, e2);
    }
    sub_ba();
    return pack_r(s2, e2);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    int x = (int)id.x, y = (int)id.y;
    if (y >= Dst.w || x >= (Dst.z / 20) * 20) return;

    zero8();
    uint v = fma_lane(P.x, bswap(idx7[Src.x + y * Src.y + x]), P.y);
    // clamp to [0, 1]: a signed-magnitude compare, exponent 0 is zero
    uint t = v;
    if ((v & 0x7f800000u) == 0u || (v & 0x80000000u) != 0u) t = 0u;
    else if ((v & 0x7fffffffu) > 0x3f800000u) t = 0x3f800000u;

    uint u = 0u;
    uint bt = (t >> 23) & 255u, bg = (P.z >> 23) & 255u;
    if (bt != 0u && bg != 0u)
    {
        zero8();
        mulp((t & 0x7fffffu) | 0x800000u, (P.z & 0x7fffffu) | 0x800000u);
        for (int i = 0; i < 8; ++i) GR[i] = GP[i];
        uint f = pack_r(P.z & 0x80000000u, (int)bt + (int)bg - 300);
        uint bf = (f >> 23) & 255u;
        if (bf != 0u && (f & 0x80000000u) == 0u)
        {
            uint m = (f & 0x7fffffu) | 0x800000u;
            int sh = (int)bf - 150 + CF_SCALE;
            if (sh >= 9) u = 0xffffffffu;
            else if (sh >= 0) u = m << sh;
            else u = sh <= -24 ? 0u : m >> (-sh);
        }
    }
    idx4[Dst.x + y * Dst.y + x] = u & 255u;
}
