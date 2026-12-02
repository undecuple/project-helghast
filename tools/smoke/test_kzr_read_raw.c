/* Host test for KZ3 patch 2226 (KZR_READ_STRICT): a pending write is visible to the vertex fetch plan.
 * The real fetch plan (rsx_vertex_compact.c) reads vertex bytes from fake guest memory through the provider that
 * rsx_read_strict_pick() hands it. The pending write is a real 2185 queue entry (rsx_wb_defer.h) whose store copies a readback slot
 * into guest memory, as the walker's does. The draining provider is the shape of ld_fetch_guest_ptr: rsx_wbd_touch, then the raw read.
 *   strict on : the plan's vertex is the stored one, the store ran once, the queue is empty;
 *   strict off: the plan's vertex is the stale one and the entry is still pending (documents the 2185 gap the switch closes);
 *   a pending store elsewhere is not drained (no needless wait); the env rule (unset/""/"0" off, else on).
 * No game data, no GPU. cc ... test_kzr_read_raw.c rsx_vertex_compact.c ; ./t */
#include <stdio.h>
#include <string.h>
#include "rsx_vertex_compact.h"
#include "rsx_vertex_formats.h"
#include "rsx_wb_defer.h"
#include "rsx_read_strict.h"

/* rsx_vertex_compact.c links these three; the plan here is set up by hand (as test_vtx_batch.c does) */
u32 rsx_dsp_vertex_data_base_offset(const rsx_dispatch* rsx) { (void)rsx; return 0; }
void rsx_dsp_get_vertex_attr(const rsx_dispatch* rsx, u32 index, rsx_dsp_vertex_attr* out) { (void)rsx; (void)index; memset(out, 0, sizeof(*out)); }
void rsx_dsp_vertex_default(const rsx_dispatch* rsx, u32 attr, float out[4]) { (void)rsx; (void)attr; out[0] = out[1] = out[2] = 0; out[3] = 1; }

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

#define VOFF 0x100u
static uint8_t guest[2][0x1000];
static uint8_t slotbuf[RSX_WBD_SLOTS][16];
static rsx_wbd D;
static unsigned nstore, nwait;

static void put_be(uint8_t* p, float f)
{
    uint32_t u; memcpy(&u, &f, 4);
    p[0] = (uint8_t)(u >> 24); p[1] = (uint8_t)(u >> 16); p[2] = (uint8_t)(u >> 8); p[3] = (uint8_t)u;
}
static void put_vec(uint8_t* p, float a, float b, float c, float d) { put_be(p, a); put_be(p + 4, b); put_be(p + 8, c); put_be(p + 12, d); }

static int fake_wait(void* ctx, uint64_t fence, uint64_t* blocked) { (void)ctx; (void)fence; *blocked = 0; nwait++; return 1; }
static void fake_store(void* ctx, rsx_wbd_ent* e)
{
    (void)ctx; nstore++;
    memcpy(&guest[e->wloc][e->woff], slotbuf[e->slot], e->wsize);
}

/* the raw host provider: no drain */
static const uint8_t* raw_ptr(void* user, uint32_t loc, uint32_t off, uint32_t n)
{
    (void)user; (void)n;
    return &guest[loc][off];
}
/* the draining provider, the shape of ld_fetch_guest_ptr -> guest_ptr(): drain a pending store that covers the span, then the raw read */
static const uint8_t* draining_ptr(void* user, uint32_t loc, uint32_t off, uint32_t n)
{
    if (D.n) rsx_wbd_touch(&D, loc, off, n, RSX_WBD_R_TOUCH, fake_wait, fake_store, NULL);
    return raw_ptr(user, loc, off, n);
}

/* queue one pending surface store of the 16 bytes {1,2,3,4} at (loc 0, woff) */
static void push_pending(uint32_t woff)
{
    const int s = rsx_wbd_slot_take(&D);
    CHECK(s >= 0);
    put_vec(slotbuf[s], 1.f, 2.f, 3.f, 4.f);
    rsx_wbd_ent e; memset(&e, 0, sizeof e);
    e.kind = RSX_WBD_SURF; e.slot = s; e.fence = 1; e.wloc = 0; e.woff = woff; e.wsize = 16;
    CHECK(rsx_wbd_push(&D, &e));
}

static void reset(void)
{
    memset(guest, 0, sizeof guest); memset(slotbuf, 0, sizeof slotbuf);
    rsx_wbd_init(&D); nstore = nwait = 0;
    put_vec(&guest[0][VOFF], 9.f, 9.f, 9.f, 9.f);   /* the stale vertex */
}

/* One plan over one float4 attribute at VOFF, handed the provider the pick returns; fetch vertex 0 and its first float. */
static float fetch_x(int strict)
{
    rsx_vertex_fetch_plan plan;
    memset(&plan, 0, sizeof plan);
    rsx_vertex_layout_plan_init(&plan.layout, 1u);   /* attr 0 */
    plan.guest_ptr = (rsx_vertex_guest_ptr_fn)rsx_read_strict_pick(strict, (rsx_rs_ptr_fn)raw_ptr, (rsx_rs_ptr_fn)draining_ptr);
    plan.guest_user = NULL;
    rsx_vertex_fetch_attr* f = &plan.attr[0];
    f->desc.type = RSX_VTX_TYPE_FLOAT; f->desc.size = 4; f->desc.stride = 16; f->desc.offset = VOFF; f->desc.location = 0;
    f->elem_size = 16; f->stride = 16;
    rsx_vertex_ref ref = { 0, 0 };
    rsx_vertex_fetch_plan_prepare(&plan, &ref, 1);   /* the plan's contiguous read happens here, as in ld_draw_prepare */
    float out[4] = { -1, -1, -1, -1 };
    CHECK(rsx_vertex_fetch_one(&plan, &ref, (u8*)out));
    return out[0];
}

int main(void)
{
    /* env rule */
    CHECK(!rsx_read_strict_env_on(NULL));
    CHECK(!rsx_read_strict_env_on(""));
    CHECK(!rsx_read_strict_env_on("0"));
    CHECK(rsx_read_strict_env_on("1"));
    CHECK(rsx_read_strict_env_on("strict"));

    /* strict on: the pending write is visible to the fetch plan */
    reset(); push_pending(VOFF);
    CHECK(D.n == 1);
    CHECK(fetch_x(1) == 1.0f);
    CHECK(nstore == 1 && nwait == 1 && D.n == 0);

    /* strict off: today's behaviour, the stale vertex, the entry still pending (the gap) */
    reset(); push_pending(VOFF);
    CHECK(fetch_x(0) == 9.0f);
    CHECK(nstore == 0 && D.n == 1);

    /* strict on, the pending store covers other bytes: nothing is drained */
    reset(); push_pending(0x800);
    CHECK(fetch_x(1) == 9.0f);
    CHECK(nstore == 0 && D.n == 1);

    /* strict on, partial overlap (the store starts inside the vertex): drained */
    reset(); push_pending(VOFF + 8);
    (void)fetch_x(1);
    CHECK(nstore == 1 && D.n == 0);

    /* strict on, nothing pending: the plain read */
    reset();
    CHECK(fetch_x(1) == 9.0f);
    CHECK(nstore == 0);

    if (fails) { fprintf(stderr, "[test_kzr_read_raw] %d failure(s)\n", fails); return 1; }
    printf("[test_kzr_read_raw] PASS\n");
    return 0;
}
