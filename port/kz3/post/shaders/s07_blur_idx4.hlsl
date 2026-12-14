// S7 Blur flag 0x4000 on idx4 (DoF near CoC): one separable 7-tap pass per dispatch (dir 0 = HBlur,
// 1 = VBlur; the host runs H idx4 -> temp, then V temp -> idx4). Weights [2 12 30 40 30 12 2] >> 6 on
// every channel (gain 2), floor, clamp to 255 after each pass. Exact.
// ASSUMPTION (G9): image borders clamp to the edge pixel, and the clamp is applied after each pass.
cbuffer C : register(b0)
{
    int4  Dst;   // x = base, y = pitch in pixels, z = width, w = height
    int4  Src;   // x = base, y = pitch in pixels, z = width, w = height (same size as Dst)
    uint4 P;     // x = direction
};
StructuredBuffer<uint>   src : register(t0);
RWStructuredBuffer<uint> dst : register(u4);

#ifdef NEGCTL
#define WC 31
#else
#define WC 30
#endif
static const int W[7] = {2, 12, WC, 40, WC, 12, 2};   // the NEGCTL build moves the 30 taps only

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    int x = (int)id.x, y = (int)id.y;
    if (x >= Dst.z || y >= Dst.w) return;
    uint4 acc = uint4(0, 0, 0, 0);
    for (int k = -3; k <= 3; ++k)
    {
        int sx = P.x == 0u ? clamp(x + k, 0, Src.z - 1) : x;
        int sy = P.x == 0u ? y : clamp(y + k, 0, Src.w - 1);
        uint w = src[Src.x + sy * Src.y + sx];
        acc += uint4(w & 255u, (w >> 8) & 255u, (w >> 16) & 255u, w >> 24) * (uint)W[k + 3];
    }
    uint4 r = min(acc >> 6, 255u);
    dst[Dst.x + y * Dst.y + x] = r.x | (r.y << 8) | (r.z << 16) | (r.w << 24);
}
