// S14 Zero idx2: runs under mask 0x1019F with exclusion 0x1, i.e. only when MotionBlur is off.
// Exact.
cbuffer C : register(b0)
{
    int4  Dst;   // x = base, y = pitch in pixels, z = width, w = height
    uint4 F;     // x = final renderer feature word S
};
RWStructuredBuffer<uint> idx2 : register(u4);

#ifdef NEGCTL
#define EXCL 0x2u
#else
#define EXCL 0x1u
#endif

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    int x = (int)id.x, y = (int)id.y;
    if (x >= Dst.z || y >= Dst.w) return;
    if ((F.x & 0x1019fu) == 0u || (F.x & EXCL) != 0u) return;
    idx2[Dst.x + y * Dst.y + x] = 0u;
}
