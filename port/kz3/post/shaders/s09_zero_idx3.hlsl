// S9 Zero idx3: clears the private idx3 copy unless the frame is far DoF (feature word bit 0x10000)
// or no post feature is on (mask 0x1019F). Exact.
cbuffer C : register(b0)
{
    int4  Dst;   // x = base, y = pitch in pixels, z = width, w = height
    uint4 F;     // x = final renderer feature word S
};
RWStructuredBuffer<uint> idx3 : register(u4);

#ifdef NEGCTL
#define EXCL 0x20000u
#else
#define EXCL 0x10000u
#endif

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    int x = (int)id.x, y = (int)id.y;
    if (x >= Dst.z || y >= Dst.w) return;
    if ((F.x & 0x1019fu) == 0u || (F.x & EXCL) != 0u) return;
    idx3[Dst.x + y * Dst.y + x] = 0u;
}
