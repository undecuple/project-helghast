// S8 Modulate (ovl229), in place on idx4: out_c = min(255, (v_c * (K_c & 0xFFFF)) >> 8), K_c = floor(256 * k_c) saturated to
// 32 bits, k = four floats from vp+0x460. Exact against gpost_s8, which the real SPU module confirms (oracle: the SPU
// multiplies 16 x 16 bits, so only the low half of K counts: k = 1e6 gives 0x4000). K = 0 for a negative k, a zero exponent
// and an exponent-255 word with a non-zero mantissa; K = 0xFFFFFFFF from k >= 2^24. Integer arithmetic only.
cbuffer C : register(b0)
{
    int4  Dst;   // x = base, y = pitch in pixels, z = width, w = height
    uint4 K;     // the four k floats, host-order bits
};
RWStructuredBuffer<uint> idx4 : register(u4);

#ifdef NEGCTL
#define SHIFT 7u
#else
#define SHIFT 8u
#endif

uint gain(uint bits)
{
    uint e = (bits >> 23) & 255u;
    uint m = bits & 0x7fffffu;
    if ((bits >> 31) != 0u || e == 0u || (e == 255u && m != 0u)) return 0u;
    if (e >= 151u) return 0xffffu;                       // K = 0xFFFFFFFF (saturated), low half 0xFFFF
    uint mant = 0x800000u | m;
    int shift = (int)e - 142;
    uint k = shift >= 0 ? (mant << (uint)shift) : (shift <= -24 ? 0u : (mant >> (uint)(-shift)));
    return k & 0xffffu;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    int x = (int)id.x, y = (int)id.y;
    if (x >= Dst.z || y >= Dst.w) return;
    uint i = (uint)(Dst.x + y * Dst.y + x);
    uint w = idx4[i];
    uint r = 0u;
    for (uint c = 0u; c < 4u; ++c)
    {
        uint v = (w >> (8u * c)) & 255u;
        r |= min((v * gain(K[c])) >> SHIFT, 255u) << (8u * c);
    }
    idx4[i] = r;
}
