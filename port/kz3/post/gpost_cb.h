#ifndef KZ3_POST_GPOST_CB_H
#define KZ3_POST_GPOST_CB_H
/* Constant-buffer layouts of the E3-6 compute shaders (port/kz3/post/shaders, one .hlsl per step), as C structs.
 * Every member is a 16-byte vector, so the HLSL cbuffer packing and the Vulkan std140 layout agree
 * and no field straddles a register. Pixels are 32-bit words holding the four guest bytes
 * (byte 0 = lowest byte on a little-endian host). Pitches and bases are in pixels, not bytes.
 * API-neutral: nothing here knows D3D12 or Vulkan. */
#include <stdint.h>

typedef struct {
    int32_t x, y, z, w;
} gpost_i4;
typedef struct {
    uint32_t x, y, z, w;
} gpost_u4;

/* One staged surface: `base` is the pixel index of the tile's (0,0); the valid rectangle, relative to
 * that origin, is [xmin,xmax] x [ymin,ymax] (the staged halo, or the whole image). Reads clamp to it. */
typedef struct {
    int32_t base, pitch, xmin, ymin, xmax, ymax;
} gpost_surf;

static inline gpost_i4 gpost_surf_a(gpost_surf s)
{
    return (gpost_i4){s.base, s.pitch, s.xmin, s.ymin};
}
static inline gpost_i4 gpost_surf_b(gpost_surf s)
{
    return (gpost_i4){s.xmax, s.ymax, 0, 0};
}
/* Destination: width and height of the written tile in z and w. */
static inline gpost_i4 gpost_dst(int32_t base, int32_t pitch, int32_t w, int32_t h)
{
    return (gpost_i4){base, pitch, w, h};
}

typedef struct {
    gpost_i4 dst, src;
    gpost_u4 p;
} gpost_cb_s6; /* p = p0, p1, gain (gpost_s6_gain) bits */
typedef struct {
    gpost_i4 dst;
    gpost_u4 f;
} gpost_cb_zero; /* S9, S14: f.x = final feature word */
typedef struct {
    gpost_i4 dst;
    gpost_u4 k;
} gpost_cb_modulate; /* S8: four k float bits */
typedef struct {
    gpost_i4 dst, src;
    gpost_u4 p;
} gpost_cb_blur; /* S7, S11: p.x = 0 H, 1 V; src is dst-sized, origin base */
typedef struct {
    gpost_i4 dst, src, lim;
} gpost_cb_upsample; /* S10, S12 (src = gpost_surf_a, lim = gpost_surf_b) */
typedef struct {
    gpost_i4 dst, src, lim;
} gpost_cb_s13; /* idx2 in place, idx1 as src/lim */
typedef struct {
    gpost_i4 dst, s1, l1, s3, l3;
} gpost_cb_s15; /* idx2 in place, idx1, idx3 */

/* The shaders use 8x8 thread groups over the written tile. */
static inline uint32_t gpost_groups(int32_t n)
{
    return (uint32_t)((n + 7) / 8);
}

_Static_assert(sizeof(gpost_cb_s15) == 80, "cbuffer layout");
_Static_assert(sizeof(gpost_cb_blur) == 48, "cbuffer layout");
#endif
