// S10 Upsample add, idx4 -> private idx3 (saturating add onto the post-S9 bytes).
// 2x filter (9 3 3 1) >> 4 with one floor after the sum, in every byte including byte 0. The source
// neighbour is q-1 for even and q+1 for odd output coordinates, per axis. An odd output height repeats
// the previous filtered row in the last row (before the add). Exact. Source reads clamp to the surface
// rectangle (Src.z/Src.w/Lim hold the valid range relative to the tile origin, so a staged halo is used
// as is and the image border replicates).
cbuffer C : register(b0)
{
    int4 Dst;   // x = base, y = pitch in pixels, z = width (multiple of 8), w = height (>= 2)
    int4 Src;   // x = base of source (0,0), y = pitch in pixels, z = xmin, w = ymin (relative to the tile origin)
    int4 Lim;   // x = xmax, y = ymax
};
StructuredBuffer<uint>   src : register(t0);
RWStructuredBuffer<uint> dst : register(u4);

#ifdef NEGCTL
#define W9 8u
#else
#define W9 9u
#endif

uint4 unpack(uint w) { return uint4(w & 255u, (w >> 8) & 255u, (w >> 16) & 255u, w >> 24); }
uint4 fetch(int x, int y)
{
    return unpack(src[Src.x + clamp(y, Src.w, Lim.y) * Src.y + clamp(x, Src.z, Lim.x)]);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    int x = (int)id.x, y = (int)id.y;
    if (x >= Dst.z || y >= Dst.w) return;
    int fy = ((Dst.w & 1) != 0 && y == Dst.w - 1) ? y - 1 : y;
    int qy = fy >> 1;
    int ny = qy + (((fy & 1) != 0) ? 1 : -1);
    int qx = x >> 1;
    int nx = qx + (((x & 1) != 0) ? 1 : -1);
    uint4 f = (W9 * fetch(qx, qy) + 3u * fetch(nx, qy) + 3u * fetch(qx, ny) + fetch(nx, ny)) >> 4;
    uint i = (uint)(Dst.x + y * Dst.y + x);
    uint4 r = min(unpack(dst[i]) + f, 255u);
    dst[i] = r.x | (r.y << 8) | (r.z << 16) | (r.w << 24);
}
