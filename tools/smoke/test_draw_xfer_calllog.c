/* Host test for KZ3 patch 2224: the transfer ops of libs/video/rsx_draw_packet.h (RES_BARRIER, COPY_TEX, COPY_RES, COPY_BUF, DISPATCH), ldp_xs_op and
 * the be_null hashes. No game data, no GPU, no D3D12: a mock backend records every call.
 * tools/smoke/test_draw_xfer_calllog.sh builds this file plain and with one mutant per guarded condition (-DLDP_MUTANT_*) and requires every mutant to FAIL.
 *
 * What is checked
 *   1. call log: for random sequences shaped like the real sites (feedback copy, depth snapshot, window copy, 1:1 blit, readback with a footprint, buffer
 *      copy) the packet path (ops recorded in the legacy call order, replayed by ldp_emit) logs exactly what the backend functions called directly log.
 *   2. overflow: a sequence longer than the packet holds is replayed in several packets and still logs the serial order (ldp_xs_op never loses an op).
 *   3. be_null: the op-stream hash is deterministic, and differs when a barrier state, a copy box, a footprint field or a dispatch size differs.
 *   4. payload index: an op whose payload index is outside the packet is counted (bad_xf) and not replayed.
 */
#include "rsx_draw_packet.h"
#include <stdio.h>
#include <stdlib.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("[test_draw_xfer_calllog] FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

typedef struct { uint32_t kind; uint64_t h; } mrec;
typedef struct { mrec r[4096]; uint32_t n; } mlog;
static void mput(void* u, uint32_t k, uint64_t h) { mlog* l = (mlog*)u; if (l->n < 4096) { l->r[l->n].kind = k; l->r[l->n].h = h; } l->n++; }
static uint64_t hx(uint64_t h, uint64_t v) { return (h ^ v) * 1099511628211ull; }
static uint64_t hloc(uint64_t h, const ldp_loc* l)
{ h = hx(h, l->res); h = hx(h, l->footprint); h = hx(h, l->sub); h = hx(h, l->off); h = hx(h, l->fmt); h = hx(h, l->w); h = hx(h, l->h); h = hx(h, l->d); return hx(h, l->pitch); }
static void m_res_barrier(void* u, const ldp_xfer* x)
{ uint64_t h = 7; h = hx(h, x->n_bar); for (uint32_t i = 0; i < x->n_bar; i++) { h = hx(h, x->bar[i].res); h = hx(h, x->bar[i].before); h = hx(h, x->bar[i].after); h = hx(h, x->bar[i].uav); } mput(u, LDP_OP_RES_BARRIER, h); }
static void m_copy_tex(void* u, const ldp_xfer* x)
{ uint64_t h = hloc(hloc(7, &x->dst), &x->src); h = hx(h, x->dx); h = hx(h, x->dy); h = hx(h, x->dz); h = hx(h, x->has_box); if (x->has_box) for (int i = 0; i < 6; i++) h = hx(h, x->box[i]); mput(u, LDP_OP_COPY_TEX, h); }
static void m_copy_res(void* u, const ldp_xfer* x) { mput(u, LDP_OP_COPY_RES, hx(hx(7, x->dres), x->sres)); }
static void m_copy_buf(void* u, const ldp_xfer* x) { uint64_t h = hx(hx(hx(hx(hx(7, x->dres), x->sres), x->doff), x->soff), x->n); mput(u, LDP_OP_COPY_BUF, h); }
static void m_dispatch(void* u, const ldp_xfer* x) { uint64_t h = hx(hx(hx(hx(hx(7, x->pso), x->rootsig), x->t0), x->t1), x->c[0]); h = hx(hx(hx(hx(h, x->c[1]), x->gx), x->gy), x->gz); mput(u, LDP_OP_DISPATCH, h); }
static void mock_init(ldp_backend* be, mlog* l)
{
    memset(be, 0, sizeof *be); memset(l, 0, sizeof *l); be->user = l;
    be->res_barrier = m_res_barrier; be->copy_tex = m_copy_tex; be->copy_res = m_copy_res; be->copy_buf = m_copy_buf; be->dispatch = m_dispatch;
}

/* one transfer step: kind + payload, as a site would issue it */
typedef struct { int kind; ldp_xfer x; } step;
static uint32_t xs = 99991;
static uint32_t rnd(void) { xs ^= xs << 13; xs ^= xs >> 17; xs ^= xs << 5; return xs; }
static void rand_loc(ldp_loc* l)
{
    memset(l, 0, sizeof *l); l->res = 0x1000u + 16u * (rnd() % 50);
    if (rnd() & 1) { l->footprint = 1; l->off = rnd() % 4096; l->fmt = 1 + rnd() % 90; l->w = 1 + rnd() % 2048; l->h = 1 + rnd() % 1080; l->d = 1; l->pitch = 256u * (1 + rnd() % 32); }
    else l->sub = rnd() % 8;
}
static void rand_step(step* s)
{
    memset(s, 0, sizeof *s);
    switch (rnd() % 5) {
    case 0: s->kind = LDP_OP_RES_BARRIER; s->x.n_bar = 1 + rnd() % 2;
        for (uint32_t i = 0; i < s->x.n_bar; i++) { s->x.bar[i].res = 0x2000u + 16u * (rnd() % 50); s->x.bar[i].uav = (uint8_t)((rnd() % 5) == 0);
            if (!s->x.bar[i].uav) { s->x.bar[i].before = (uint8_t)(1 + rnd() % 8); s->x.bar[i].after = (uint8_t)(1 + rnd() % 8); } }
        break;
    case 1: s->kind = LDP_OP_COPY_TEX; rand_loc(&s->x.dst); rand_loc(&s->x.src); s->x.dx = rnd() % 64; s->x.dy = rnd() % 64; s->x.dz = 0;
        s->x.has_box = rnd() & 1; for (int i = 0; i < 6; i++) s->x.box[i] = rnd() % 2048; break;
    case 2: s->kind = LDP_OP_COPY_RES; s->x.dres = 0x3000u + rnd() % 64; s->x.sres = 0x3100u + rnd() % 64; break;
    case 3: s->kind = LDP_OP_COPY_BUF; s->x.dres = 0x4000u + rnd() % 64; s->x.sres = 0x4100u + rnd() % 64; s->x.doff = rnd() % 4096; s->x.soff = rnd() % 4096; s->x.n = 1 + rnd() % 65536; break;
    default: s->kind = LDP_OP_DISPATCH; s->x.pso = 0x5000u + rnd() % 8; s->x.rootsig = 0x5100u + rnd() % 8; s->x.t0 = rnd(); s->x.t1 = rnd(); s->x.c[0] = rnd() % 4096; s->x.c[1] = rnd() % 4096;
        s->x.gx = 1 + rnd() % 256; s->x.gy = 1 + rnd() % 256; s->x.gz = 1; break;
    }
}
static void serial_one(const ldp_backend* be, const step* s)
{
    switch (s->kind) {
    case LDP_OP_RES_BARRIER: be->res_barrier(be->user, &s->x); break;
    case LDP_OP_COPY_TEX:    be->copy_tex(be->user, &s->x); break;
    case LDP_OP_COPY_RES:    be->copy_res(be->user, &s->x); break;
    case LDP_OP_COPY_BUF:    be->copy_buf(be->user, &s->x); break;
    default:                 be->dispatch(be->user, &s->x); break;
    }
}
static int logs_equal(const mlog* a, const mlog* b)
{
    if (a->n != b->n) return 0;
    for (uint32_t i = 0; i < a->n && i < 4096; i++) if (a->r[i].kind != b->r[i].kind || a->r[i].h != b->r[i].h) return 0;
    return 1;
}

/* the packet path as the live recorders do it: ldp_xs_op per step, one ldp_emit at the end of the sequence */
static void packet_run(const ldp_backend* be, const step* st, uint32_t n, ldp_emit_stats* es)
{
    static ldp_packet pk; uint64_t seq = 0;
    ldp_reset(&pk, ++seq, 0, 1, 1);
    for (uint32_t i = 0; i < n; i++) {
        ldp_xfer* x = ldp_xs_op(be, &pk, st[i].kind, 1, es, &seq);
        if (!x) continue;                      /* only the XS_NO_FLUSH mutant gets here */
        *x = st[i].x;
    }
    ldp_emit(be, &pk, 1, es);
}

static void test_calllog(void)
{
    int seqs = 0;
    for (int it = 0; it < 2000; it++) {
        const uint32_t n = 1 + rnd() % 6;       /* the real sites issue 3 to 6 steps */
        step st[6]; for (uint32_t i = 0; i < n; i++) rand_step(&st[i]);
        ldp_backend bp, bs; mlog lp, ls; mock_init(&bp, &lp); mock_init(&bs, &ls);
        ldp_emit_stats es; memset(&es, 0, sizeof es);
        packet_run(&bp, st, n, &es);
        for (uint32_t i = 0; i < n; i++) serial_one(&bs, &st[i]);
        CHECK(logs_equal(&lp, &ls), "call log differs for a %u-step sequence (packet %u calls, serial %u)", n, lp.n, ls.n);
        CHECK(es.bad_xf == 0, "bad_xf %llu", (unsigned long long)es.bad_xf);
        seqs++;
    }
    printf("[test_draw_xfer_calllog] calllog: %d sequences\n", seqs);
}

static void test_overflow(void)
{
    for (uint32_t n = LDP_MAX_XF - 1; n <= 3 * LDP_MAX_XF + 2; n++) {
        step st[3 * LDP_MAX_XF + 3]; for (uint32_t i = 0; i < n; i++) rand_step(&st[i]);
        ldp_backend bp, bs; mlog lp, ls; mock_init(&bp, &lp); mock_init(&bs, &ls);
        ldp_emit_stats es; memset(&es, 0, sizeof es);
        packet_run(&bp, st, n, &es);
        for (uint32_t i = 0; i < n; i++) serial_one(&bs, &st[i]);
        CHECK(logs_equal(&lp, &ls), "overflow: %u steps (cap %d) logged %u calls, serial %u", n, LDP_MAX_XF, lp.n, ls.n);
    }
    printf("[test_draw_xfer_calllog] overflow: sequences of %d..%d steps replay in order\n", LDP_MAX_XF - 1, 3 * LDP_MAX_XF + 2);
}

static uint64_t null_hash(const step* st, uint32_t n)
{
    ldp_backend be; ldp_null z; ldp_be_null_init(&be, &z);
    ldp_emit_stats es; memset(&es, 0, sizeof es);
    packet_run(&be, st, n, &es);
    return z.hash;
}
static void test_null(void)
{
    step st[5]; memset(st, 0, sizeof st);
    st[0].kind = LDP_OP_RES_BARRIER; st[0].x.n_bar = 2; st[0].x.bar[0].res = 0x10; st[0].x.bar[0].before = LDP_U_RENDER_TARGET; st[0].x.bar[0].after = LDP_U_COPY_SOURCE;
    st[0].x.bar[1].res = 0x20; st[0].x.bar[1].before = LDP_U_SHADER_READ; st[0].x.bar[1].after = LDP_U_COPY_DEST;
    st[1].kind = LDP_OP_COPY_TEX; st[1].x.dst.res = 0x20; st[1].x.src.res = 0x10; st[1].x.has_box = 1; st[1].x.box[3] = 64; st[1].x.box[4] = 32; st[1].x.box[5] = 1;
    st[2].kind = LDP_OP_COPY_TEX; st[2].x.dst.res = 0x30; st[2].x.dst.footprint = 1; st[2].x.dst.fmt = 28; st[2].x.dst.w = 4; st[2].x.dst.h = 2; st[2].x.dst.d = 1; st[2].x.dst.pitch = 256; st[2].x.src.res = 0x10;
    st[3].kind = LDP_OP_DISPATCH; st[3].x.pso = 5; st[3].x.rootsig = 6; st[3].x.gx = 80; st[3].x.gy = 45; st[3].x.gz = 1; st[3].x.c[0] = 640; st[3].x.c[1] = 360;
    st[4].kind = LDP_OP_COPY_BUF; st[4].x.dres = 1; st[4].x.sres = 2; st[4].x.n = 4096;
    const uint64_t h0 = null_hash(st, 5);
    CHECK(h0 == null_hash(st, 5), "be_null hash is not deterministic");
    step m;
    m = st[0]; st[0].x.bar[1].after = LDP_U_SHADER_READ; CHECK(null_hash(st, 5) != h0, "be_null ignores a barrier state"); st[0] = m;
    m = st[1]; st[1].x.box[3] = 65; CHECK(null_hash(st, 5) != h0, "be_null ignores a copy box"); st[1] = m;
    m = st[2]; st[2].x.dst.pitch = 512; CHECK(null_hash(st, 5) != h0, "be_null ignores a footprint pitch"); st[2] = m;
    m = st[3]; st[3].x.gx = 81; CHECK(null_hash(st, 5) != h0, "be_null ignores a dispatch size"); st[3] = m;
    m = st[4]; st[4].x.soff = 8; CHECK(null_hash(st, 5) != h0, "be_null ignores a buffer offset"); st[4] = m;
    CHECK(null_hash(st, 4) != h0, "be_null: a dropped op does not change the hash");
    printf("[test_draw_xfer_calllog] be_null: hash deterministic, sensitive to state, box, footprint, dispatch and buffer fields\n");
}

static void test_bad_index(void)
{
    ldp_backend be; mlog l; mock_init(&be, &l);
    ldp_packet pk; ldp_reset(&pk, 1, 0, 1, 1);
    ldp_op* o = ldp_add(&pk, LDP_OP_COPY_RES); o->a = 5;     /* no payload 5 in an empty xf[] */
    ldp_emit_stats es; memset(&es, 0, sizeof es);
    ldp_emit(&be, &pk, 1, &es);
    CHECK(es.bad_xf == 1 && l.n == 0, "an op with a payload index outside the packet was replayed (bad_xf=%llu calls=%u)", (unsigned long long)es.bad_xf, l.n);
    printf("[test_draw_xfer_calllog] bad payload index counted, not replayed\n");
}

int main(void)
{
    test_calllog(); test_overflow(); test_null(); test_bad_index();
    if (fails) { printf("[test_draw_xfer_calllog] %d failure(s)\n", fails); return 1; }
    printf("[test_draw_xfer_calllog] all checks passed\n");
    return 0;
}
