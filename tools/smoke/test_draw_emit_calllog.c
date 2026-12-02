/* Host test for KZ3 patch 2223: libs/video/rsx_draw_packet.h, the draw packet, the backend vtable, be_null and the emit-side helpers.
 * No game data, no GPU, no D3D12: a mock backend records every call. tools/smoke/test_draw_emit_calllog.sh builds this file plain and with
 * one mutant per guarded condition (-DLDP_MUTANT_*, -DTEST_LATCH_EARLY) and requires every mutant to FAIL.
 *
 * What is checked
 *   1. call log: for a matrix of draw scenarios the packet path (a prepare model builds the ops in the legacy order, ldp_emit replays them) logs
 *      exactly what the serial path logs (the backend functions called directly, in the order sink_end_impl's legacy tail calls the list).
 *   2. be_null: the op-stream hash is deterministic, differs when an op or a value differs, and logs the same ops as the mock.
 *   3. view_gen: a packet stamped at another generation than the live one is counted (stale_view_gen); equal generations count 0.
 *   4. occlusion query chunks: BeginQuery and EndQuery in one chunk pass; an End in another chunk is counted as split.
 *   5. per-list caps: a packet for list 1 takes list 1's depth-bounds / per-face-stencil caps, not list 0's.
 *   6. cursor latch: offsets latched at commit, advanced by the packet's bytes (none for a device-cache hit); a draw dropped before commit
 *      leaves the cursors where they were.
 *   7. private view ring: one copy per (slot, view_gen), a new generation copies again, a wrap drops every cached index, reserve keeps a packet
 *      from wrapping in the middle.
 */
#include "rsx_draw_packet.h"
#include <stdio.h>
#include <stdlib.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("[test_draw_emit_calllog] FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---- mock backend: logs (kind, a, b, c, x) per call ---- */
typedef struct { uint32_t kind, a, b, c; uint64_t x; } mrec;
typedef struct { mrec r[512]; uint32_t n; } mlog;
static void mput(void* u, uint32_t k, uint32_t a, uint32_t b, uint32_t c, uint64_t x)
{ mlog* l = (mlog*)u; if (l->n < 512) { l->r[l->n].kind = k; l->r[l->n].a = a; l->r[l->n].b = b; l->r[l->n].c = c; l->r[l->n].x = x; } l->n++; }
static void m_barrier(void* u, uint32_t s, int f, int t) { mput(u, LDP_OP_BARRIER, s, (uint32_t)f, (uint32_t)t, 0); }
static void m_clear_rtv(void* u, const ldp_op* o) { mput(u, LDP_OP_CLEAR_RTV, o->view.src, o->view.gen, o->n_rect, o->view.h); }
static void m_clear_dsv(void* u, const ldp_op* o) { mput(u, LDP_OP_CLEAR_DSV, o->view.src, o->view.gen, o->flags, o->view.h); }
static void m_bind_rt(void* u, const ldp_packet* p)
{
    uint64_t h = 0;
    for (uint32_t i = 0; i < p->n_mrt; i++) h = h * 131 + p->rtv[i].h + p->rtv[i].src;
    if (p->have_dsv) h = h * 131 + p->dsv.h;
    mput(u, LDP_OP_BIND_RT, p->n_mrt, (uint32_t)p->have_dsv, p->view_gen, h);
}
static void m_bind_state(void* u, const ldp_packet* p, const ldp_list_caps* c)
{   /* the values the D3D12 backend would apply: depth bounds and the per-face reference only where the packet's list can */
    const uint32_t db = (uint32_t)(p->db_on && c->depth_bounds), pf = (uint32_t)(p->stencil_back != p->stencil_front && c->per_face_stencil);
    mput(u, LDP_OP_BIND_STATE, db | (pf << 1) | ((uint32_t)p->have_vtex << 2) | ((uint32_t)p->have_vg << 3) | ((uint32_t)p->have_ps_cb << 4),
         p->stencil_front, p->stencil_back, p->pso ^ p->cb_va ^ p->srv_table ^ p->smp_table ^ p->vb_va);
}
static void m_oq_pred_state(void* u, int cd) { mput(u, LDP_OP_OQ_PRED_STATE, (uint32_t)cd, 0, 0, 0); }
static void m_oq_resolve(void* u, uint32_t s, uint32_t i) { mput(u, LDP_OP_OQ_RESOLVE, s, i, 0, 0); }
static void m_oq_set_pred(void* u, uint32_t i) { mput(u, LDP_OP_OQ_SET_PRED, i, 0, 0, 0); }
static void m_oq_begin(void* u, uint32_t s) { mput(u, LDP_OP_OQ_BEGIN, s, 0, 0, 0); }
static void m_draw(void* u, const ldp_packet* p) { mput(u, LDP_OP_DRAW, p->n_tri, (uint32_t)p->indexed, p->ib_size, p->ib_va); }
static void m_oq_pred_clear(void* u) { mput(u, LDP_OP_OQ_PRED_CLEAR, 0, 0, 0, 0); }
static void m_oq_end(void* u, uint32_t s) { mput(u, LDP_OP_OQ_END, s, 0, 0, 0); }
static void mock_init(ldp_backend* be, mlog* l)
{
    memset(be, 0, sizeof *be); memset(l, 0, sizeof *l); be->user = l;
    be->barrier = m_barrier; be->clear_rtv = m_clear_rtv; be->clear_dsv = m_clear_dsv; be->bind_rt = m_bind_rt; be->bind_state = m_bind_state;
    be->oq_pred_state = m_oq_pred_state; be->oq_resolve = m_oq_resolve; be->oq_set_pred = m_oq_set_pred; be->oq_begin = m_oq_begin;
    be->draw = m_draw; be->oq_pred_clear = m_oq_pred_clear; be->oq_end = m_oq_end;
    be->lists[0].depth_bounds = 0; be->lists[0].per_face_stencil = 0;
    be->lists[1].depth_bounds = 1; be->lists[1].per_face_stencil = 1;   /* a second list with the caps list 0 lacks (M9) */
}

/* ---- a draw scenario: what sink_end_impl's tail decides ---- */
typedef struct {
    uint32_t n_surf, surf[3]; int implicit_dsv_clear; uint32_t zslot;
    uint32_t n_mrt, mrt[4]; int have_dsv;
    uint64_t pso, cb_va, srv, smp; int have_vtex, have_vg, have_ps_cb;
    int db_on; uint32_t stf, stb;
    int have_vb; uint64_t vb_va; int indexed; uint64_t ib_va; uint32_t ib_size, n_tri;
    int oq;                  /* 0 none, 1 begin query, 2 resolve + predicate, 3 skipped (the draw is dropped) */
    uint32_t oq_serial, oq_slot;
    uint32_t list_id, chunk;
} scn_t;

static void fill_bind(ldp_packet* p, const scn_t* s, uint32_t gen)
{
    p->n_mrt = s->n_mrt;
    for (uint32_t i = 0; i < s->n_mrt; i++) { p->rtv[i].src = 2 + s->mrt[i]; p->rtv[i].gen = gen; p->rtv[i].h = 0x1000 + 8u * (2 + s->mrt[i]); }
    p->have_dsv = s->have_dsv;
    if (s->have_dsv) { p->dsv.src = s->zslot; p->dsv.gen = gen; p->dsv.h = 0x9000 + 8u * s->zslot; }
    p->pso = s->pso; p->cb_va = s->cb_va; p->srv_table = s->srv; p->smp_table = s->smp; p->have_vtex = s->have_vtex; p->have_vg = s->have_vg;
    p->have_ps_cb = s->have_ps_cb; p->db_on = s->db_on; p->stencil_front = s->stf; p->stencil_back = s->stb;
    p->have_vb = s->have_vb; p->vb_va = s->vb_va; p->indexed = s->indexed; p->ib_va = s->ib_va; p->ib_size = s->ib_size; p->n_tri = s->n_tri;
}

/* the prepare model: ops in the order sink_end_impl's tail records them */
static void prepare_model(ldp_packet* p, const scn_t* s, uint32_t gen)
{
    ldp_reset(p, 1, s->list_id, s->chunk, gen);
    for (uint32_t k = 0; k < s->n_surf; k++) ldp_add_barrier(p, s->surf[k], LDP_U_RENDER_TARGET, LDP_U_SHADER_READ);
    if (s->implicit_dsv_clear) { ldp_op* o = ldp_add(p, LDP_OP_CLEAR_DSV); o->view.src = s->zslot; o->view.gen = gen; o->view.h = 0x9000 + 8u * s->zslot; o->flags = 3; o->f[0] = 1.0f; }
    fill_bind(p, s, gen);
    ldp_add(p, LDP_OP_BIND_RT);
    ldp_add(p, LDP_OP_BIND_STATE);
    if (s->oq == 2) { ldp_op* o = ldp_add(p, LDP_OP_OQ_PRED_STATE); o->flag = 1; o = ldp_add(p, LDP_OP_OQ_RESOLVE); o->a = s->oq_serial; o->b = s->oq_slot;
                      o = ldp_add(p, LDP_OP_OQ_PRED_STATE); o->flag = 0; o = ldp_add(p, LDP_OP_OQ_SET_PRED); o->b = s->oq_slot; }
    if (s->oq == 1) { ldp_op* o = ldp_add(p, LDP_OP_OQ_BEGIN); o->a = s->oq_serial; }
    if (s->oq != 3) ldp_add(p, LDP_OP_DRAW);
    if (s->oq == 2) ldp_add(p, LDP_OP_OQ_PRED_CLEAR);
    /* the return transitions are a second packet in the product; here they follow in the same log */
}
/* the serial path: the backend called directly in the legacy order (what the else branches in sink_end_impl do) */
static void serial_run(const ldp_backend* be, const scn_t* s, uint32_t gen)
{
    ldp_packet ref; ldp_reset(&ref, 1, s->list_id, s->chunk, gen); fill_bind(&ref, s, gen);
    for (uint32_t k = 0; k < s->n_surf; k++) be->barrier(be->user, s->surf[k], LDP_U_RENDER_TARGET, LDP_U_SHADER_READ);
    if (s->implicit_dsv_clear) { ldp_op o; memset(&o, 0, sizeof o); o.view.src = s->zslot; o.view.gen = gen; o.view.h = 0x9000 + 8u * s->zslot; o.flags = 3; o.f[0] = 1.0f; be->clear_dsv(be->user, &o); }
    be->bind_rt(be->user, &ref);
    be->bind_state(be->user, &ref, &be->lists[s->list_id]);
    if (s->oq == 2) { be->oq_pred_state(be->user, 1); be->oq_resolve(be->user, s->oq_serial, s->oq_slot); be->oq_pred_state(be->user, 0); be->oq_set_pred(be->user, s->oq_slot); }
    if (s->oq == 1) be->oq_begin(be->user, s->oq_serial);
    if (s->oq != 3) be->draw(be->user, &ref);
    if (s->oq == 2) be->oq_pred_clear(be->user);
}
static void post_barriers(const ldp_backend* be, const scn_t* s, int via_packet, uint32_t gen)
{
    if (!s->n_surf) return;
    if (via_packet) { ldp_packet p; ldp_reset(&p, 2, s->list_id, s->chunk, gen);
                      for (uint32_t k = 0; k < s->n_surf; k++) ldp_add_barrier(&p, s->surf[k], LDP_U_SHADER_READ, LDP_U_RENDER_TARGET);
                      ldp_emit(be, &p, gen, NULL); }
    else for (uint32_t k = 0; k < s->n_surf; k++) be->barrier(be->user, s->surf[k], LDP_U_SHADER_READ, LDP_U_RENDER_TARGET);
}
static int logs_equal(const mlog* a, const mlog* b)
{
    if (a->n != b->n) return 0;
    for (uint32_t i = 0; i < a->n && i < 512; i++)
        if (a->r[i].kind != b->r[i].kind || a->r[i].a != b->r[i].a || a->r[i].b != b->r[i].b || a->r[i].c != b->r[i].c || a->r[i].x != b->r[i].x) return 0;
    return 1;
}

static uint32_t xs = 12345;
static uint32_t rnd(void) { xs ^= xs << 13; xs ^= xs >> 17; xs ^= xs << 5; return xs; }

static void test_calllog(void)
{
    int scenarios = 0;
    for (int it = 0; it < 4096; it++) {
        scn_t s; memset(&s, 0, sizeof s);
        s.n_surf = rnd() % 4; for (uint32_t i = 0; i < 3; i++) s.surf[i] = rnd() % 60;
        s.have_dsv = (int)(rnd() & 1); s.zslot = rnd() % 5; s.implicit_dsv_clear = s.have_dsv && (rnd() & 1);
        s.n_mrt = 1 + rnd() % 4; for (uint32_t i = 0; i < 4; i++) s.mrt[i] = rnd() % 60;
        s.pso = 0x7000 + rnd() % 9; s.cb_va = 0x10000 + 256u * (rnd() % 99); s.srv = 0x2000 + rnd() % 16; s.smp = 0x3000 + rnd() % 16;
        s.have_vtex = (int)(rnd() & 1); s.have_vg = (int)(rnd() & 1); s.have_ps_cb = (int)(rnd() & 1);
        s.db_on = (int)(rnd() & 1); s.stf = rnd() % 255; s.stb = (rnd() & 1) ? s.stf : rnd() % 255;
        s.have_vb = (int)(rnd() & 1); s.vb_va = 0x500000 + 16u * (rnd() % 999);
        s.indexed = (int)(rnd() & 1); s.ib_va = 0x600000 + 4u * (rnd() % 999); s.ib_size = 12 * (1 + rnd() % 9); s.n_tri = 3 * (1 + rnd() % 30);
        s.oq = (int)(rnd() % 4); s.oq_serial = rnd() % 4096; s.oq_slot = rnd() % 64;
        s.list_id = rnd() % 2; s.chunk = 1 + rnd() % 7;
        const uint32_t gen = 1 + rnd() % 5;
        ldp_backend be; mlog lp, ls; mock_init(&be, &lp);
        ldp_packet* p = (ldp_packet*)malloc(sizeof *p);
        prepare_model(p, &s, gen);
        ldp_emit_stats st; memset(&st, 0, sizeof st);
        ldp_emit(&be, p, gen, &st); post_barriers(&be, &s, 1, gen);
        ldp_backend be2; mock_init(&be2, &ls);
        serial_run(&be2, &s, gen); post_barriers(&be2, &s, 0, gen);
        if (!logs_equal(&lp, &ls)) {
            CHECK(0, "scenario %d (list %u oq %d surf %u): packet log (%u calls) != serial log (%u calls)", it, s.list_id, s.oq, s.n_surf, lp.n, ls.n);
            free(p); break;
        }
        CHECK(st.stale_view_gen == 0, "scenario %d: stale_view_gen %llu with equal generations", it, (unsigned long long)st.stale_view_gen);
        free(p); scenarios++;
    }
    printf("[test_draw_emit_calllog] call log: %d scenarios, packet path == serial path\n", scenarios);
}

static void test_null(void)
{
    scn_t s; memset(&s, 0, sizeof s);
    s.n_surf = 2; s.surf[0] = 3; s.surf[1] = 9; s.n_mrt = 2; s.mrt[0] = 4; s.mrt[1] = 5; s.pso = 0x77; s.cb_va = 0x1000; s.n_tri = 30; s.indexed = 1; s.ib_va = 0x2000; s.ib_size = 120;
    s.oq = 1; s.oq_serial = 17; s.have_dsv = 1; s.zslot = 2; s.implicit_dsv_clear = 1; s.list_id = 0;
    ldp_backend b1, b2, b3; ldp_null n1, n2, n3; ldp_be_null_init(&b1, &n1); ldp_be_null_init(&b2, &n2); ldp_be_null_init(&b3, &n3);
    ldp_packet* p = (ldp_packet*)malloc(sizeof *p);
    prepare_model(p, &s, 3);
    ldp_emit(&b1, p, 3, NULL); ldp_emit(&b2, p, 3, NULL);
    CHECK(n1.n == n2.n && n1.hash == n2.hash && n1.hash != 0, "be_null: the same packet gave different hashes (%llx vs %llx)", (unsigned long long)n1.hash, (unsigned long long)n2.hash);
    CHECK(n1.n == 2 + 1 + 1 + 1 + 1 + 1, "be_null: %u calls, want 7 (2 barrier, dsv clear, bind_rt, bind_state, oq begin, draw)", n1.n);
    s.n_tri = 33; prepare_model(p, &s, 3); ldp_emit(&b3, p, 3, NULL);
    CHECK(n3.n == n1.n && n3.hash != n1.hash, "be_null: a different vertex count did not change the op-stream hash");
    free(p);
    printf("[test_draw_emit_calllog] be_null: hash deterministic, value-sensitive, %u calls\n", n1.n);
}

static void test_view_gen(void)
{
    scn_t s; memset(&s, 0, sizeof s); s.n_mrt = 1; s.n_tri = 3;
    ldp_backend be; mlog l; mock_init(&be, &l);
    ldp_packet* p = (ldp_packet*)malloc(sizeof *p);
    ldp_emit_stats st; memset(&st, 0, sizeof st);
    prepare_model(p, &s, 5); ldp_emit(&be, p, 5, &st);
    CHECK(st.stale_view_gen == 0, "view_gen: equal generations counted as stale");
    prepare_model(p, &s, 5); ldp_emit(&be, p, 6, &st);   /* a view recreated between prepare and emit */
    CHECK(st.stale_view_gen == 1, "view_gen: a packet stamped at 5 and emitted at 6 was not counted (stale_view_gen=%llu)", (unsigned long long)st.stale_view_gen);
    free(p);
    printf("[test_draw_emit_calllog] view_gen: stale stamp counted\n");
}

static void test_oq_chunks(void)
{
    ldp_oqt t; memset(&t, 0, sizeof t);
    ldp_oqt_begin(&t, 4, 10);
    CHECK(ldp_oqt_end(&t, 4) == 1 && t.split == 0, "oq: Begin and End in chunk 4 reported as split");
    ldp_oqt_begin(&t, 4, 11);
    CHECK(ldp_oqt_end(&t, 5) == 0 && t.split == 1, "oq: End in chunk 5 of a query begun in chunk 4 was not reported (split=%llu)", (unsigned long long)t.split);
    CHECK(ldp_oqt_end(&t, 9) == 1, "oq: an End without an open query must be a no-op");
    printf("[test_draw_emit_calllog] oq chunks: split query counted\n");
}

static void test_list_caps(void)
{
    scn_t s; memset(&s, 0, sizeof s); s.n_mrt = 1; s.n_tri = 3; s.db_on = 1; s.stf = 1; s.stb = 2;
    ldp_backend be; ldp_null z; ldp_be_null_init(&be, &z);
    be.lists[0].depth_bounds = 0; be.lists[0].per_face_stencil = 0; be.lists[1].depth_bounds = 1; be.lists[1].per_face_stencil = 1;
    ldp_packet* p = (ldp_packet*)malloc(sizeof *p);
    s.list_id = 1; prepare_model(p, &s, 1); ldp_emit(&be, p, 1, NULL);
    CHECK(z.last_caps_depth_bounds == 1 && z.last_caps_per_face == 1, "caps: a packet for list 1 saw db=%u pf=%u (want 1/1): list 0's caps were used", z.last_caps_depth_bounds, z.last_caps_per_face);
    s.list_id = 0; prepare_model(p, &s, 1); ldp_emit(&be, p, 1, NULL);
    CHECK(z.last_caps_depth_bounds == 0 && z.last_caps_per_face == 0, "caps: a packet for list 0 saw db=%u pf=%u (want 0/0)", z.last_caps_depth_bounds, z.last_caps_per_face);
    free(p);
    printf("[test_draw_emit_calllog] per-list caps: each packet sees its own list's caps\n");
}

/* the prepare model for the cursor test: a draw that may be dropped before commit */
static int prepare_cursor(ldp_cursor* c, ldp_packet* p, int drop, uint64_t vbb, uint64_t ibb, int dev_hit)
{
#ifdef TEST_LATCH_EARLY   /* host-test control: the latch moved in front of the drop (the pre-2223 shape advanced late; this is the early-advance bug) */
    ldp_latch(c, p, vbb, ibb, dev_hit);
    if (drop) return 0;
    return 1;
#else
    if (drop) return 0;               /* LD_SKIP_SAMPLING, a PSO skip, !g.ready: nothing was reserved */
    ldp_latch(c, p, vbb, ibb, dev_hit);
    return 1;
#endif
}
static void test_cursor(void)
{
    ldp_cursor c = {0, 0}; ldp_packet* p = (ldp_packet*)malloc(sizeof *p); ldp_reset(p, 1, 0, 1, 1);
    prepare_cursor(&c, p, 0, 1000, 400, 0);
    CHECK(p->vb_off == 0 && p->ib_off == 0 && c.vb_used == 1000 && c.ib_used == 400, "cursor: first draw latched %u/%u, cursors %u/%u (want 0/0, 1000/400)", p->vb_off, p->ib_off, c.vb_used, c.ib_used);
    prepare_cursor(&c, p, 1, 777, 333, 0);   /* dropped: the cursors must not move */
    CHECK(c.vb_used == 1000 && c.ib_used == 400, "cursor: a draw dropped before commit moved the cursors to %u/%u", c.vb_used, c.ib_used);
    prepare_cursor(&c, p, 0, 640, 0, 0);
    CHECK(p->vb_off == 1000 && p->ib_off == 400 && c.vb_used == 1640 && c.ib_used == 400, "cursor: third draw latched %u/%u, cursors %u/%u (want 1000/400, 1640/400)", p->vb_off, p->ib_off, c.vb_used, c.ib_used);
    prepare_cursor(&c, p, 0, 5000, 1200, 1);   /* device-cache hit: no ring bytes */
    CHECK(p->vb_off == 1640 && c.vb_used == 1640 && c.ib_used == 400, "cursor: a device-cache hit consumed ring bytes (cursors %u/%u)", c.vb_used, c.ib_used);
    free(p);
    printf("[test_draw_emit_calllog] cursor latch: latched at commit, dropped draws leave the cursors\n");
}

static void test_ring(void)
{
    ldp_vring r; ldp_vring_init(&r, 8); int fresh;
    CHECK(ldp_vring_reserve(&r, 5) == 0, "ring: reserve(5) of 8 wrapped");
    uint32_t a = ldp_vring_get(&r, 10, 1, &fresh); CHECK(fresh == 1 && a == 0, "ring: first get not fresh/0 (%u,%d)", a, fresh);
    uint32_t b = ldp_vring_get(&r, 10, 1, &fresh); CHECK(fresh == 0 && b == a, "ring: the same (slot, gen) copied again (%u,%d)", b, fresh);
    uint32_t c = ldp_vring_get(&r, 10, 2, &fresh); CHECK(fresh == 1 && c != a, "ring: a new view_gen reused the old copy (%u,%d)", c, fresh);
    uint32_t d = ldp_vring_get(&r, 11, 2, &fresh); CHECK(fresh == 1 && d != c && d != a, "ring: a second slot shares an entry");
    CHECK(ldp_vring_reserve(&r, 6) == 1, "ring: reserve(6) with 3 used of 8 did not wrap (head=%u)", r.head);
    /* after the wrap the cached (10, 2) must not be served: its entry may be overwritten */
    uint32_t e = ldp_vring_get(&r, 10, 2, &fresh); CHECK(fresh == 1, "ring: a cached index survived a wrap (stale copy served, idx %u)", e);
    CHECK(r.wraps == 1, "ring: wraps=%u want 1", r.wraps);
    uint32_t cnt = 0; for (uint32_t i = 0; i < 5; i++) { (void)ldp_vring_get(&r, 20 + i, 2, &fresh); cnt += (uint32_t)fresh; }
    CHECK(cnt == 5, "ring: five distinct slots made %u fresh copies", cnt);
    printf("[test_draw_emit_calllog] view ring: dedup per (slot, gen), wrap drops the cache\n");
}

int main(void)
{
    test_calllog(); test_null(); test_view_gen(); test_oq_chunks(); test_list_caps(); test_cursor(); test_ring();
    if (fails) { printf("[test_draw_emit_calllog] FAIL (%d)\n", fails); return 1; }
    printf("[test_draw_emit_calllog] PASS\n");
    return 0;
}
