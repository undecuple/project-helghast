// S11 Blur flag 0x2000 on the idx5 snapshot (MotionBlur velocity/strength side buffer), one separable
// pass per dispatch (dir 0 = H, 1 = V); the host runs H, V, H, V ("run twice"). Byte 0 (strength):
// [2 12 15 20 15 12 2] >> 6 (sum 78/64, clamp 255). Bytes 1-3: [1 6 15 20 15 6 1] >> 6. Floor after
// every pass. Exact. ASSUMPTION (G9): clamp-to-edge borders; the clamp is applied after each pass.
cbuffer C : register(b0)
{
    int4  Dst;   // x = base, y = pitch in pixels, z = width, w = height
    int4  Src;   // x = base, y = pitch in pixels, z = width, w = height (same size as Dst)
    uint4 P;     // x = direction
};
StructuredBuffer<uint>   src : register(t0);
RWStructuredBuffer<uint> dst : register(u4);

#ifdef NEGCTL
#define W0C 14
#else
#define W0C 15
#endif
static const int W0[7] = {2, 12, W0C, 20, W0C, 12, 2};
static const int W1[7] = {1, 6, 15, 20, 15, 6, 1};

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
        uint4 v = uint4(w & 255u, (w >> 8) & 255u, (w >> 16) & 255u, w >> 24);
        acc += v * uint4((uint)W0[k + 3], (uint)W1[k + 3], (uint)W1[k + 3], (uint)W1[k + 3]);
    }
    uint4 r = min(acc >> 6, 255u);
    dst[Dst.x + y * Dst.y + x] = r.x | (r.y << 8) | (r.z << 16) | (r.w << 24);
}
