/* Host test for KZ3 patch 2233 (KZ3_OQ_SPLIT): the occlusion-query segment state machine of rsx_oq_seg.h against the RSX ZPASS counter.
 *
 * Model: a walker that calls rsx_oq_seg.h the way rsx_live_draw.c does (draw path: the chunk cut before the draw records, then the lazy
 * open when ZPASS is on; sink_report: ZPASS off, CLEAR, GET_REPORT; the no-wait submit: rsx_oqs_split, submit, rsx_oqs_reopen after the
 * reset; the flush / write-back / ring-wrap cuts: close, then submit) against a mock GPU:
 *   - every draw has a random sample count (zero allowed) and adds it to every open query (segment, witness, chained-twin heaps);
 *   - the D3D12 rule: a submit (Close) with an open query fails the test; Begin on an open index fails; End of a query not open fails;
 *   - the Vulkan rule (vk_rule, runs without a whole witness or chained twin: 0, 1, 1n, 2n): at most one occlusion query of any heap is
 *     active at every Begin (VUID-vkCmdBeginQuery-queryPool-01922; the null probe's validity rests on it);
 *   - resolve_sum adds the heap entries of [first, first + n) (the GPU sum and the readback copy see the same value); an entry that is open,
 *     or whose index now holds another serial, fails;
 *   - predicated draws run only when pred[slot] != 0, a NEVER slot skips, an ALWAYS slot draws.
 * Oracle: the RSX counter. CLEAR zeroes it, every draw that runs while ZPASS is on adds its samples, a type-1 GET_REPORT returns it.
 * Checks per report: the value read back (u32 clamp) equals the oracle; pred[slot] != 0 exactly when the oracle is != 0; NEVER exactly
 * when no draw was recorded under ZPASS since the CLEAR (a draw predicated off is recorded with 0 samples); ALWAYS only for another report type, a reused index (mode 1/2), or more than
 * one segment (checked against the segments the mock saw begin) unless (mode 1/2) every segment but the last was closed by a split the
 * walker made: MULTI exactly then, so a window the split did not touch gets mode 0's class; mode 0 never submits with an open query and never splits.
 * Runs: 0, 1, 1n, 2w, 2c, 2wc, 2n (the KZ3_OQ_SPLIT letters: w whole witness, c chained twin per segment begun / ended inside the segment's
 * Begin / End as the runtime primitives do, n zero-draw null probe at each split boundary). Every report whose witness ended whole (w) or
 * whose segments have twins (c) feeds the rsx_oqs_tally sum/whole (sw), sum/chained (sc), chained/whole (cw), single and multi-segment
 * windows apart; every tally must be all-equal, every null probe 0, every run's rsx_oqs_verdict PASS. The in-list split keeps the
 * unsubmitted count (nothing is submitted: a later idle submit must still send the recorded draws) and splits at mode 1's cadence: every
 * mode 1/2 run uses one seed and must give the same segment count and the same report class / segment-count sequence.
 * Unit vectors: rsx_oqs_tally_add on (10,7) (7,10) (0,5) (5,0) (x,x) (2^34,1) (2^33+5,5), field by field; rsx_oqs_verdict on each rule row.
 * Model controls (each must FAIL; the .sh greps the verdict): -DCTL_INLIST_ZERO (the walker zeroes the count at an in-list split, patch
 * 2233's first version); -DCTL_BOUNDARY_OVER (every query begun right after a split -- next segment, its twin, the null probe -- starts at
 * +L, 1-500: sw over, sc equal, cw over, null nz, combined verdict LEAK); -DCTL_WHOLE_UNDER (the whole witness loses L samples of the first
 * draw after a split: 2wc and combined verdict AMBIGUOUS_NEED_NATIVE); -DCTL_LAZY_OVER (vkd3d's lazy Begin: the next segment and its twin
 * start at +L, the null probe recorded at the D3D12 boundary reads 0: sw over, sc equal, null nz = 0, combined verdict AMBIGUOUS_NEED_NATIVE,
 * never a PASS or a whole-witness blame: the null probe cannot rule a lazy-Begin over-count out).
 * Unit vectors also for rsx_oqs_vfeed (the drain's feed, distinct sum / chained / whole), rsx_oqs_null_add and rsx_oqs_wit_parse (19 letter
 * strings, including 2 alone = 2w, n dropped beside w / c, mode 1 n only, an unknown letter = no verify).
 * Readback: the values go through a ring of NRB entries stamped at the next submit and drained at flushes (full ring: dropped, counted).
 * Build with -DNQ=64 -DNRB=16 for index wrap and reuse, and with the real sizes (8192 / 4096). Seed printed; argv[1] overrides it. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rsx_oq_seg.h"

#ifndef NQ
#define NQ 8192u
#endif
#ifndef NRB
#define NRB 4096u
#endif
#define WN 1024u
#define NN 1024u
#define SLOTS 16u
#define SEQS 100000u

static unsigned long long fails;
static const char* first_fail;
#define CHECK(c) do { if (!(c)) { if (!fails++) first_fail = #c; if (fails <= 5) fprintf(stderr, "FAIL %s:%d: %s (mode %d%s seq %u ev %u)\n", __FILE__, __LINE__, #c, g_mode, g_wname, g_seq, g_ev); } } while (0)
static int g_mode, g_wit, g_vk; static const char* g_wname = ""; static unsigned g_seq, g_ev;

static uint64_t rng;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 16); }

/* ---- model controls: the boundary state right after a split (a separate generator: the walker's random stream stays the same) ---- */
static uint64_t g_bo;      /* CTL_BOUNDARY_OVER: what a query begun now starts at */
static uint64_t g_lo;      /* CTL_LAZY_OVER: what the next segment and its twin start at (vkd3d's lazy Begin); the null probe does not see it */
static uint64_t g_wu;      /* CTL_WHOLE_UNDER: samples the whole witness loses of the next draw */
static uint64_t g_lc;
static __attribute__((unused)) uint64_t ctl_L(void) { g_lc = g_lc * 6364136223846793005ull + 1442695040888963407ull; return 1u + (g_lc >> 33) % 500u; }

/* ---- mock GPU ---- */
typedef struct { uint64_t val, serial; int active, used; } mq;
static mq heap[NQ], wheap[WN], cheap[NQ], nheap[NN];
static int n_active;
static mq* act[8];   /* the open queries of every heap */
static void act_add(mq* q) { CHECK(n_active < 8); if (n_active < 8) act[n_active++] = q; }
static void act_del(mq* q) { for (int i = 0; i < n_active; i++) if (act[i] == q) { act[i] = act[--n_active]; return; } }
static void q_begin(mq* q, uint64_t s, uint64_t init)
{
    if (g_vk) CHECK(n_active == 0);   /* vk_rule: one active occlusion query at a time */
    CHECK(!q->active); if (q->active) return;
    q->active = 1; q->used = 1; q->val = init; q->serial = s; act_add(q);
}
static void q_end(mq* q, uint64_t s) { CHECK(q->active && q->serial == s); if (q->active) { q->active = 0; act_del(q); } }
/* the runtime's ldq_begin / ldb_oq_begin: the segment, then its W_CHAIN twin; ldq_end / ldb_oq_end: the twin first */
static void m_begin(void* u, uint64_t s)
{
    (void)u;
    q_begin(&heap[s % NQ], s, g_bo + g_lo);
    if (g_wit & RSX_OQS_W_CHAIN) q_begin(&cheap[s % NQ], s, g_bo + g_lo);
}
static void m_end(void* u, uint64_t s)
{
    (void)u;
    if (g_wit & RSX_OQS_W_CHAIN) q_end(&cheap[s % NQ], s);
    q_end(&heap[s % NQ], s);
}
static void m_wbegin(void* u, uint64_t s) { (void)u; q_begin(&wheap[s % WN], s, 0); }
static void m_wend(void* u, uint64_t s) { (void)u; q_end(&wheap[s % WN], s); }
static rsx_oqs_nullstat g_null;
static void m_nprobe(void* u, uint64_t s)   /* ldq_nprobe: Begin, End, no draw between; read back through the drain's rsx_oqs_null_add */
{
    (void)u;
    mq* q = &nheap[s % NN];
    q_begin(q, s, g_bo); q_end(q, s);   /* a real empty query where it is recorded (vkd3d: disable_query on a reset query) */
    rsx_oqs_null_add(&g_null, q->val);
}
static void m_draw(uint64_t samples)
{
    for (int i = 0; i < n_active; i++) {
        uint64_t add = samples;
        if (g_wu && act[i] >= wheap && act[i] < wheap + WN) add -= samples < g_wu ? samples : g_wu;
        act[i]->val += add;
    }
    g_wu = 0;
}
static uint64_t m_resolve_sum(const mq* h, uint32_t nq, uint64_t first, uint32_t n)
{
    uint64_t s = 0;
    for (uint32_t k = 0; k < n; k++) {
        const mq* q = &h[(first + k) % nq];
        CHECK(!q->active); CHECK(q->used && q->serial == first + k);
        s += q->val;
    }
    return s;
}

/* ---- the walker ---- */
typedef struct {
    rsx_oqs_seg sg; rsx_oqs_be be;
    int zpass; uint32_t unsub, K;
    uint64_t counter; uint32_t counted_draws;   /* oracle */
    uint64_t begins_since_clear;                /* mode-0 reference: segments the mock saw begin since the CLEAR */
    uint64_t first_ref;                         /* the serial of the first begin since the CLEAR */
    struct { int cls; uint64_t pred, want; int used; } slot[SLOTS];
    struct { uint64_t got, want; int stamped; } rb[NRB]; uint64_t rb_head, rb_tail, rb_unsub;
    uint64_t submits, refused, splits, rb_dropped, compared, multi, single, never, always_reuse, always_multi, rb_checked;
    uint32_t rec;                               /* draws recorded since the last submit (the list's real content) */
    uint64_t split_closes;                      /* segments the walker closed by a split since the CLEAR */
    uint64_t cls_hash;                          /* the report class / segment-count sequence (every mode 1/2 run must match) */
    rsx_oqs_tally t_sw[3], t_sc[3], t_cw[3];    /* [0] single, [1] multi, [2] all (the runtime's ld_oqs_vdrain) */
} W;
static W w;
static void be_begin(void* u, uint64_t s) { m_begin(u, s); if (!w.begins_since_clear++) w.first_ref = s; }

static void submit(void) { CHECK(n_active == 0); w.submits++; w.unsub = 0; w.rec = 0; rsx_oqs_list_reset(&w.sg); for (; w.rb_unsub < w.rb_head; w.rb_unsub++) w.rb[w.rb_unsub % NRB].stamped = 1; }
static void rb_drain(void)
{
    for (; w.rb_tail < w.rb_unsub; w.rb_tail++) { const uint32_t k = (uint32_t)(w.rb_tail % NRB); CHECK(w.rb[k].got == w.rb[k].want); w.rb_checked++; }
}
static void rb_push(uint64_t got, uint64_t want)
{
    if (w.rb_head - w.rb_tail >= NRB) { w.rb_dropped++; return; }
    const uint64_t h = w.rb_head++;
    w.rb[h % NRB].got = got > 0xFFFFFFFFull ? 0xFFFFFFFFu : got; w.rb[h % NRB].want = want > 0xFFFFFFFFull ? 0xFFFFFFFFu : want; w.rb[h % NRB].stamped = 0;
}
/* ld_submit_nowait_body (+ ld_oqs_split_decide); threshold: the calling site's (the chunk cut: K; idle / write-back: 0) */
static void submit_body_in(uint32_t threshold)
{
    /* "nothing unsubmitted" must hold up to the one draw recorded right after a chunk cut (the runtime counts before the cut) */
    if (!w.unsub) { CHECK(w.rec <= 1); return; }
    if (g_mode == 2 && (threshold || w.sg.open) && !rsx_oqs_inlist_due(&w.sg, w.unsub, threshold)) { w.refused++; return; }   /* mode 1 would not split / cut here */
    const int was_open = w.sg.open;
#ifdef CTL_BOUNDARY_OVER
    if (was_open && g_mode) g_bo = ctl_L();
#endif
#ifdef CTL_WHOLE_UNDER
    if (was_open && g_mode) g_wu = ctl_L();
#endif
#ifdef CTL_LAZY_OVER
    if (was_open && g_mode) g_lo = ctl_L();
#endif
    const int d = rsx_oqs_split(&w.sg, &w.be, w.zpass);
    if (d == RSX_OQS_S_SPLIT || d == RSX_OQS_S_INLIST) { CHECK(was_open); w.split_closes++; }
    if (d == RSX_OQS_S_REFUSE) { CHECK(g_mode == 0); w.refused++; return; }
#ifdef CTL_INLIST_ZERO
    if (d == RSX_OQS_S_INLIST) { CHECK(g_mode == 2); w.unsub = 0; return; }
#else
    if (d == RSX_OQS_S_INLIST) { CHECK(g_mode == 2); w.sg.inlist_mark = w.unsub; return; }
#endif
    if (d == RSX_OQS_S_SPLIT) { CHECK(g_mode == 1); w.splits++; }
    submit();
    if (d == RSX_OQS_S_SPLIT) rsx_oqs_reopen(&w.sg, &w.be, w.zpass);
}
static void submit_body(uint32_t threshold) { submit_body_in(threshold); g_bo = g_lo = 0; }
/* ld_seal + a submit (flush / wbd chunk / ring wrap) */
static void seal_submit(int cause)
{
    rsx_oqs_close(&w.sg, &w.be, cause);
    if (cause == RSX_OQS_C_WBD) { w.unsub = 1; submit_body(0); }
    else submit();
    if (cause == RSX_OQS_C_FLUSH) rb_drain();
}
static void ev_draw(void)
{
    if (w.K && ++w.unsub > w.K) submit_body(w.K);   /* sink_end_impl: the cut before the draw records */
    int run = 1;
    if (rnd() % 4 == 0) {   /* conditional rendering on a reported slot */
        const uint32_t s = rnd() % SLOTS;
        if (w.slot[s].used) {
            const int c = w.slot[s].cls;
            if (c == RSX_OQS_R_NEVER) return;   /* skipped on the CPU: not recorded */
            if (c == RSX_OQS_R_SINGLE || c == RSX_OQS_R_MULTI) { run = w.slot[s].pred != 0; CHECK(run == (w.slot[s].want != 0)); }
        }
    }
    if (w.zpass) rsx_oqs_open(&w.sg, &w.be);
    rsx_oqs_draw(&w.sg);
    w.rec++;
    const uint64_t samples = run ? (rnd() % 3 == 0 ? 0 : rnd() % 100000u) : 0;
    m_draw(samples);
    if (w.zpass) { w.counter += samples; w.counted_draws++; }   /* a predicated-off draw is recorded (0 samples): not NEVER */
}
/* mode 2: the runtime's verify entry (ld_oqs_vpush) and drain (ld_oqs_vdrain) for a SINGLE / MULTI report */
static void verify(uint64_t first, uint32_t n, uint64_t sum)
{
    const int hw = (g_wit & RSX_OQS_W_WHOLE) && w.sg.w_rep, hc = (g_wit & RSX_OQS_W_CHAIN) != 0;
    if (!hw && !hc) return;
    uint64_t whole = 0, ch = 0;
    if (hw) { const mq* q = &wheap[w.sg.w_last % WN]; CHECK(!q->active && q->serial == w.sg.w_last); whole = q->val; w.compared++; }
    if (hc) ch = m_resolve_sum(cheap, NQ, first, n);
    const int m = n > 1u;
    rsx_oqs_vfeed(w.t_sw, w.t_sc, w.t_cw, m, hw, hc, sum, ch, whole);   /* the runtime drain's own feed */
}
static void ev_report(uint32_t type)
{
    const uint32_t s = rnd() % SLOTS;
    uint64_t first; uint32_t n;
    const int c = rsx_oqs_report(&w.sg, &w.be, type, NQ, &first, &n);
    const uint64_t want = w.counter;
    w.slot[s].used = 1; w.slot[s].cls = c; w.slot[s].want = want; w.slot[s].pred = 0;
    w.cls_hash = (w.cls_hash ^ (uint64_t)(c * 131 + (int)n) ^ (w.begins_since_clear << 20)) * 0x100000001B3ull;
    const int only_splits = g_mode != 0 && w.begins_since_clear == w.split_closes + 1;   /* every extra segment came from a split */
    switch (c) {
    case RSX_OQS_R_ALWAYS_TYPE: CHECK(type != 1u); break;
    case RSX_OQS_R_ALWAYS_MULTI: CHECK(type == 1u && w.begins_since_clear > 1 && !only_splits); w.always_multi++; break;
    case RSX_OQS_R_ALWAYS_REUSE: CHECK(g_mode != 0 && type == 1u && w.begins_since_clear > 1 && only_splits && w.first_ref + NQ <= w.sg.serial); w.always_reuse++; break;
    case RSX_OQS_R_NEVER: CHECK(type == 1u); CHECK(w.counted_draws == 0); CHECK(w.begins_since_clear == 0); CHECK(want == 0); w.never++; break;
    case RSX_OQS_R_SINGLE: case RSX_OQS_R_MULTI: {
        CHECK(type == 1u); CHECK(w.counted_draws > 0);
        if (c == RSX_OQS_R_SINGLE) { CHECK(w.begins_since_clear == 1); w.single++; }
        else { CHECK(g_mode != 0 && w.begins_since_clear > 1 && only_splits && w.first_ref + NQ > w.sg.serial); w.multi++; }
        const uint64_t v = m_resolve_sum(heap, NQ, first, n);   /* SINGLE: resolve; MULTI: resolve into segbuf + GPU sum into pred */
        w.slot[s].pred = v;
        CHECK((v > 0xFFFFFFFFull ? 0xFFFFFFFFu : v) == (want > 0xFFFFFFFFull ? 0xFFFFFFFFu : want));
        CHECK((v != 0) == (want != 0));
        rb_push(v, want);
        if (g_mode == 2) verify(first, n, v);
        break; }
    default: CHECK(0);
    }
    if (g_mode == 0) CHECK(c != RSX_OQS_R_MULTI && c != RSX_OQS_R_ALWAYS_REUSE);
}
static void ev_clear(void) { rsx_oqs_clear(&w.sg, &w.be); w.counter = 0; w.counted_draws = 0; w.begins_since_clear = 0; w.split_closes = 0; }

static const char* tally_s(const rsx_oqs_tally* t, char* b, size_t cap)
{
    snprintf(b, cap, "%llu/%llu/%llu(s %llu/%llu/%llu m %llu/%llu/%llu max_abs=%llu flip=%llu)", (unsigned long long)t[2].eq,
             (unsigned long long)t[2].over, (unsigned long long)t[2].under, (unsigned long long)t[0].eq, (unsigned long long)t[0].over,
             (unsigned long long)t[0].under, (unsigned long long)t[1].eq, (unsigned long long)t[1].over, (unsigned long long)t[1].under,
             (unsigned long long)t[2].max_abs, (unsigned long long)t[2].flip);
    return b;
}

typedef struct { int mode, wit; const char* name; } run_cfg;
static const run_cfg RUNS[] = {
    { 0, 0, "0" }, { 1, 0, "1" }, { 1, RSX_OQS_W_NULL, "1n" }, { 2, RSX_OQS_W_WHOLE, "2w" }, { 2, RSX_OQS_W_CHAIN, "2c" },
    { 2, RSX_OQS_W_WHOLE | RSX_OQS_W_CHAIN, "2wc" }, { 2, RSX_OQS_W_NULL, "2n" } };
#define NRUNS (sizeof RUNS / sizeof RUNS[0])
static uint64_t seg_of[NRUNS], hash_of[NRUNS];
static rsx_oqs_tally keep_sw[NRUNS], keep_sc[NRUNS], keep_cw[NRUNS];
static uint64_t keep_null_n[NRUNS], keep_null_nz[NRUNS];

static void run_mode(unsigned r, unsigned seqs)
{
    const run_cfg* rc = &RUNS[r];
    g_mode = rc->mode; g_wit = rc->wit; g_wname = rc->name;
    g_vk = !(rc->wit & (RSX_OQS_W_WHOLE | RSX_OQS_W_CHAIN));   /* no second query by design: one active query at a time */
    memset(&w, 0, sizeof w); memset(heap, 0, sizeof heap); memset(wheap, 0, sizeof wheap); memset(cheap, 0, sizeof cheap); memset(nheap, 0, sizeof nheap);
    n_active = 0; memset(&g_null, 0, sizeof g_null); g_bo = g_lo = g_wu = 0; g_lc = 0x2233u;
    rsx_oqs_init(&w.sg, g_mode);
    CHECK(w.sg.wit == (g_mode == 2 ? RSX_OQS_W_WHOLE : 0));   /* KZ3_OQ_SPLIT=2 alone = 2w */
    w.sg.wit = rc->wit;
    w.be.u = NULL; w.be.begin = be_begin; w.be.end = m_end; w.be.wbegin = m_wbegin; w.be.wend = m_wend; w.be.nprobe = m_nprobe;
    for (g_seq = 0; g_seq < seqs; g_seq++) {
        w.K = 1u + rnd() % 8u;
        const int quiet = rnd() % 8u == 0;   /* a long CLEAR window cut only by splits: many segments, the query index wraps (NQ=64: reuse) */
        const uint32_t len = quiet ? 200u + rnd() % 600u : 16u + rnd() % 200u;
        for (g_ev = 0; g_ev < len; g_ev++) {
            const uint32_t q = rnd() % 1000u;
            if (quiet && ((q >= 560 && q < 680) || (q >= 760 && q < 880) || q >= 940)) {   /* quiet: only splits cut it (N-Q1 windows long enough to reuse an index) */
                if (q < 562) ev_clear(); else if (q >= 760 && q < 880 && rnd() % 32u == 0) ev_report(1u); else ev_draw();
                continue;
            }
            if (q < 560) ev_draw();
            else if (q < 640) { if (!quiet || q < 562) ev_clear(); else ev_draw(); }
            else if (q < 680) { if (w.zpass) rsx_oqs_close(&w.sg, &w.be, RSX_OQS_C_ZPOFF); w.zpass = 0; }
            else if (q < 760) w.zpass = 1;
            else if (q < 880) ev_report(rnd() % 8 ? 1u : 2u + rnd() % 3u);
            else if (q < 940) submit_body(0);   /* idle / park submit */
            else if (q < 960) seal_submit(RSX_OQS_C_FLUSH);
            else if (q < 980) seal_submit(RSX_OQS_C_WBD);
            else seal_submit(RSX_OQS_C_RING);
        }
        seal_submit(RSX_OQS_C_FLUSH);   /* the present flush */
    }
    CHECK(n_active == 0);
    const rsx_oqs_seg* s = &w.sg;
    CHECK(s->n_segments == s->serial);
    const int mode = g_mode, wt = g_wit;
    if (mode == 0) { CHECK(w.splits == 0 && s->splits == 0 && s->inlist == 0); CHECK(w.refused > 0); CHECK(w.multi == 0); }
    if (mode == 1) { CHECK(w.splits > 0 && s->reopen > 0 && w.refused == 0); CHECK(w.multi > 0); }
    if (mode == 2) CHECK(s->inlist > 0);
    if (wt & RSX_OQS_W_WHOLE) { CHECK(w.compared > 0); CHECK(s->w_cut > 0); CHECK(w.t_sw[0].n > 0 && w.t_sw[1].n > 0); }
    else CHECK(w.compared == 0 && s->w_cut == 0 && s->w_serial == 0);   /* no whole witness unless asked for */
    if (wt & RSX_OQS_W_CHAIN) CHECK(w.t_sc[0].n > 0 && w.t_sc[1].n > 0);
    if ((wt & RSX_OQS_W_WHOLE) && (wt & RSX_OQS_W_CHAIN)) CHECK(w.t_cw[0].n > 0 && w.t_cw[1].n > 0);
    if (wt & RSX_OQS_W_NULL) { CHECK(s->nprobes > 0 && g_null.n == s->nprobes); CHECK(s->nprobes == (mode == 1 ? s->splits : s->inlist)); }
    else CHECK(s->nprobes == 0 && g_null.n == 0);
    CHECK(rsx_oqs_tally_clean(&w.t_sw[2]) && rsx_oqs_tally_clean(&w.t_sc[2]) && rsx_oqs_tally_clean(&w.t_cw[2]));
    CHECK(g_null.nz == 0);
    const int v = rsx_oqs_verdict(&w.t_sw[2], &w.t_sc[2], &w.t_cw[2], g_null.n, g_null.nz);
    CHECK(v == (wt ? RSX_OQS_V_PASS : RSX_OQS_V_NO_DATA));
    CHECK(w.always_multi > 0);   /* windows with non-split extra segments occur in every mode */
    seg_of[r] = s->n_segments; hash_of[r] = w.cls_hash;
    keep_sw[r] = w.t_sw[2]; keep_sc[r] = w.t_sc[2]; keep_cw[r] = w.t_cw[2]; keep_null_n[r] = g_null.n; keep_null_nz[r] = g_null.nz;
    CHECK(w.single > 0 && w.never > 0 && w.rb_checked > 0);
    if (NQ <= 64u && mode) CHECK(w.always_reuse > 0);
    char b1[160], b2[160], b3[160];
    printf("[test_oq_split] NQ=%u NRB=%u mode %s: %u sequences, segments=%llu submits=%llu refused=%llu splits=%llu inlist=%llu reopen=%llu "
           "single=%llu multi=%llu always_multi=%llu never=%llu reuse=%llu rb_checked=%llu rb_dropped=%llu witness_compared=%llu w_cut=%llu "
           "| sw=%s sc=%s cw=%s | null n=%llu nz=%llu max=%llu | verdict=%s\n",
           NQ, NRB, rc->name, seqs, (unsigned long long)s->n_segments, (unsigned long long)w.submits, (unsigned long long)w.refused,
           (unsigned long long)w.splits, (unsigned long long)s->inlist, (unsigned long long)s->reopen, (unsigned long long)w.single,
           (unsigned long long)w.multi, (unsigned long long)w.always_multi, (unsigned long long)w.never, (unsigned long long)w.always_reuse, (unsigned long long)w.rb_checked,
           (unsigned long long)w.rb_dropped, (unsigned long long)w.compared, (unsigned long long)s->w_cut,
           tally_s(w.t_sw, b1, sizeof b1), tally_s(w.t_sc, b2, sizeof b2), tally_s(w.t_cw, b3, sizeof b3),
           (unsigned long long)g_null.n, (unsigned long long)g_null.nz, (unsigned long long)g_null.max, rsx_oqs_verdict_name(v));
}

/* ---- unit vectors ---- */
static void tally_unit(uint64_t a, uint64_t ref, uint64_t eq, uint64_t over, uint64_t under, uint64_t flip, uint64_t max_abs, uint64_t max_ppm, int hh, int hb)
{
    rsx_oqs_tally t; memset(&t, 0, sizeof t);
    rsx_oqs_tally_add(&t, a, ref);
    rsx_oqs_tally e; memset(&e, 0, sizeof e);
    e.n = 1; e.eq = eq; e.over = over; e.under = under; e.flip = flip; e.max_abs = max_abs; e.max_ppm = max_ppm;
    if (hb >= 0) e.hist[hh][hb] = 1;
    const int ok = !memcmp(&t, &e, sizeof t);
    if (!ok) fprintf(stderr, "  tally (%llu,%llu): eq=%llu over=%llu under=%llu flip=%llu max_abs=%llu max_ppm=%llu\n", (unsigned long long)a,
                     (unsigned long long)ref, (unsigned long long)t.eq, (unsigned long long)t.over, (unsigned long long)t.under,
                     (unsigned long long)t.flip, (unsigned long long)t.max_abs, (unsigned long long)t.max_ppm);
    CHECK(ok);
}
static void units(void)
{
    g_mode = -1; g_wname = " units"; g_seq = g_ev = 0;
    tally_unit(10, 7, 0, 1, 0, 0, 3, 428571, 0, 2);
    tally_unit(7, 10, 0, 0, 1, 0, 3, 300000, 1, 2);
    tally_unit(0, 5, 0, 0, 1, 1, 5, 1000000, 1, 3);
    tally_unit(5, 0, 0, 1, 0, 1, 5, 5000000, 0, 3);
    tally_unit(123456, 123456, 1, 0, 0, 0, 0, 0, 0, -1);
    tally_unit(1ull << 34, 1, 0, 1, 0, 0, (1ull << 34) - 1u, ((1ull << 34) - 1u) * 1000000u, 0, 15);
    tally_unit((1ull << 33) + 5u, 5, 0, 1, 0, 0, 1ull << 33, (1ull << 33) * 1000000u / 5u, 0, 15);
    {   /* bucket edges: 1 -> 1, 16383 -> 14, 16384 -> 15 (>= 2^14) */
        rsx_oqs_tally t; memset(&t, 0, sizeof t);
        rsx_oqs_tally_add(&t, 101, 100); rsx_oqs_tally_add(&t, 16483, 100); rsx_oqs_tally_add(&t, 16484, 100);
        CHECK(t.hist[0][1] == 1 && t.hist[0][14] == 1 && t.hist[0][15] == 1 && t.over == 3 && t.max_abs == 16384);
    }
    /* the decision rule, row by row */
    rsx_oqs_tally clean, bad, none; memset(&clean, 0, sizeof clean); memset(&bad, 0, sizeof bad); memset(&none, 0, sizeof none);
    rsx_oqs_tally_add(&clean, 7, 7); rsx_oqs_tally_add(&bad, 8, 7); rsx_oqs_tally_add(&bad, 7, 7);
    CHECK(rsx_oqs_verdict(&none, &none, &none, 0, 0) == RSX_OQS_V_NO_DATA);
    CHECK(rsx_oqs_verdict(&clean, &clean, &clean, 0, 0) == RSX_OQS_V_PASS);
    CHECK(rsx_oqs_verdict(&none, &none, &none, 10, 0) == RSX_OQS_V_PASS);                       /* 2n / 1n clean */
    CHECK(rsx_oqs_verdict(&none, &none, &none, 10, 1) == RSX_OQS_V_LEAK);                       /* 2n / 1n: the boundary leaks */
    CHECK(rsx_oqs_verdict(&bad, &clean, &bad, 10, 3) == RSX_OQS_V_LEAK);                        /* a leak wins over everything */
    CHECK(rsx_oqs_verdict(&none, &bad, &none, 0, 0) == RSX_OQS_V_OVERLAP_UNRELIABLE);           /* 2c: chained != sum */
    CHECK(rsx_oqs_verdict(&bad, &bad, &bad, 0, 0) == RSX_OQS_V_OVERLAP_UNRELIABLE);
    CHECK(rsx_oqs_verdict(&bad, &clean, &bad, 0, 0) == RSX_OQS_V_AMBIGUOUS_NEED_NATIVE);        /* 2wc: chained == sum != whole */
    CHECK(rsx_oqs_verdict(&bad, &none, &none, 0, 0) == RSX_OQS_V_AMBIGUOUS_NEED_NATIVE);        /* 2w (s124h): mismatch, nothing else */
    CHECK(rsx_oqs_verdict(&bad, &clean, &bad, 10, 0) == RSX_OQS_V_AMBIGUOUS_NEED_NATIVE);       /* a clean null run does not settle it */
    CHECK(rsx_oqs_verdict(&bad, &none, &none, 10, 0) == RSX_OQS_V_AMBIGUOUS_NEED_NATIVE);
    CHECK(rsx_oqs_verdict(&bad, &bad, &clean, 0, 0) == RSX_OQS_V_SEG_PATH_BUG);                 /* chained == whole != sum */
    CHECK(!strcmp(rsx_oqs_verdict_name(RSX_OQS_V_AMBIGUOUS_NEED_NATIVE), "AMBIGUOUS_NEED_NATIVE"));
    /* the drain feed: distinct sum / chained / whole so a swapped or missing tally shows field by field */
    {
        rsx_oqs_tally sw[3], sc[3], cw[3], z; memset(sw, 0, sizeof sw); memset(sc, 0, sizeof sc); memset(cw, 0, sizeof cw); memset(&z, 0, sizeof z);
        rsx_oqs_vfeed(sw, sc, cw, 1, 1, 1, 10, 7, 12);   /* multi, w + c: sw 10 vs 12 under, sc 10 vs 7 over, cw 7 vs 12 under */
        CHECK(!memcmp(&sw[0], &z, sizeof z) && !memcmp(&sc[0], &z, sizeof z) && !memcmp(&cw[0], &z, sizeof z));
        CHECK(sw[1].n == 1 && sw[1].under == 1 && sw[1].max_abs == 2 && !memcmp(&sw[1], &sw[2], sizeof z));
        CHECK(sc[1].n == 1 && sc[1].over == 1 && sc[1].max_abs == 3 && !memcmp(&sc[1], &sc[2], sizeof z));
        CHECK(cw[1].n == 1 && cw[1].under == 1 && cw[1].max_abs == 5 && !memcmp(&cw[1], &cw[2], sizeof z));
        rsx_oqs_vfeed(sw, sc, cw, 0, 1, 0, 9, 99, 9);    /* single, w only: sw[0] equal; sc / cw untouched */
        CHECK(sw[0].n == 1 && sw[0].eq == 1 && sw[2].n == 2 && sc[2].n == 1 && cw[2].n == 1 && sc[0].n == 0 && cw[0].n == 0);
        rsx_oqs_vfeed(sw, sc, cw, 0, 0, 1, 4, 4, 77);    /* single, c only: sc[0] equal; sw / cw untouched */
        CHECK(sc[0].n == 1 && sc[0].eq == 1 && sw[2].n == 2 && cw[2].n == 1 && sc[2].n == 2);
        rsx_oqs_vfeed(sw, sc, cw, 5, 0, 0, 1, 2, 3);     /* no witness: nothing */
        CHECK(sw[2].n == 2 && sc[2].n == 2 && cw[2].n == 1);
    }
    {   /* null probes */
        rsx_oqs_nullstat t; memset(&t, 0, sizeof t);
        rsx_oqs_null_add(&t, 0); CHECK(t.n == 1 && t.nz == 0 && t.sum == 0 && t.max == 0);
        rsx_oqs_null_add(&t, 5); rsx_oqs_null_add(&t, 3); CHECK(t.n == 3 && t.nz == 2 && t.sum == 8 && t.max == 5);
    }
    {   /* KZ3_OQ_SPLIT letters (mode = the digit's mode, as ld_oqs_mode_env gives it) */
        static const struct { int mode; const char* e; int wt, note; } V[] = {
            { 0, "0", 0, 0 }, { 0, "0w", 0, 0 }, { 2, NULL, 0, 0 }, { 1, "1", 0, 0 }, { 1, "1n", RSX_OQS_W_NULL, 0 },
            { 1, "1w", 0, RSX_OQS_WN_MODE1 }, { 1, "1wn", RSX_OQS_W_NULL, RSX_OQS_WN_MODE1 },
            { 2, "2", RSX_OQS_W_WHOLE, 0 }, { 2, "2w", RSX_OQS_W_WHOLE, 0 }, { 2, "2c", RSX_OQS_W_CHAIN, 0 },
            { 2, "2wc", RSX_OQS_W_WHOLE | RSX_OQS_W_CHAIN, 0 }, { 2, "2cw", RSX_OQS_W_WHOLE | RSX_OQS_W_CHAIN, 0 }, { 2, "2n", RSX_OQS_W_NULL, 0 },
            { 2, "2wn", RSX_OQS_W_WHOLE, RSX_OQS_WN_NDROP }, { 2, "2cn", RSX_OQS_W_CHAIN, RSX_OQS_WN_NDROP },
            { 2, "2W", 0, RSX_OQS_WN_BAD }, { 2, "2 ", 0, RSX_OQS_WN_BAD }, { 2, "20", 0, RSX_OQS_WN_BAD }, { 2, "2wx", 0, RSX_OQS_WN_BAD } };
        for (unsigned i = 0; i < sizeof V / sizeof V[0]; i++) {
            int note = -1; const int wt = rsx_oqs_wit_parse(V[i].mode, V[i].e, &note);
            if (wt != V[i].wt || note != V[i].note) fprintf(stderr, "  wit_parse(%d, \"%s\") = %d note %d, want %d note %d\n", V[i].mode,
                                                            V[i].e ? V[i].e : "(null)", wt, note, V[i].wt, V[i].note);
            CHECK(wt == V[i].wt && note == V[i].note);
        }
    }
    printf("[test_oq_split] unit vectors: tally (10,7) (7,10) (0,5) (5,0) (x,x) (2^34,1) (2^33+5,5) + bucket edges, verdict 13 rows, vfeed 4, null 3, "
           "letters 19: %s\n", fails ? "FAIL" : "ok");
}

int main(int argc, char** argv)
{
    uint64_t seed = argc > 1 ? strtoull(argv[1], NULL, 0) : 0x2233C0FFEEull;
    const unsigned seqs = argc > 2 ? (unsigned)strtoul(argv[2], NULL, 0) : SEQS;
    printf("[test_oq_split] seed=0x%llx\n", (unsigned long long)seed);
    units();
    for (unsigned r = 0; r < NRUNS; r++) { rng = seed + (uint64_t)(RUNS[r].mode ? 1 : 0) * 0x9E3779B97F4A7C15ull; run_mode(r, seqs); }   /* every mode 1/2 run: one seed */
    g_mode = 2; g_wname = " same-seed"; g_seq = g_ev = 0;
    int same = 1;
    for (unsigned r = 2; r < NRUNS; r++) { CHECK(seg_of[r] == seg_of[1]); CHECK(hash_of[r] == hash_of[1]); same &= seg_of[r] == seg_of[1] && hash_of[r] == hash_of[1]; }   /* mode 2 splits where mode 1 does */
    printf("[test_oq_split] modes 1/1n/2w/2c/2wc/2n same seed: segments %llu / %llu / %llu / %llu / %llu / %llu, class sequence %s\n",
           (unsigned long long)seg_of[1], (unsigned long long)seg_of[2], (unsigned long long)seg_of[3], (unsigned long long)seg_of[4],
           (unsigned long long)seg_of[5], (unsigned long long)seg_of[6], same ? "identical" : "DIFFERENT");
    /* the decision rule across runs, as the maintainer reads them: 2wc's tallies with the 2n run's null probes */
    const int cv = rsx_oqs_verdict(&keep_sw[5], &keep_sc[5], &keep_cw[5], keep_null_n[6], keep_null_nz[6]);
    printf("[test_oq_split] combined verdict=%s (2wc tallies + 2n null probes)\n", rsx_oqs_verdict_name(cv));
    CHECK(cv == RSX_OQS_V_PASS);
    const int cv1 = rsx_oqs_verdict(&keep_sw[5], &keep_sc[5], &keep_cw[5], keep_null_n[2], keep_null_nz[2]);
    printf("[test_oq_split] combined verdict 1n=%s (2wc tallies + 1n null probes)\n", rsx_oqs_verdict_name(cv1));
    CHECK(cv1 == RSX_OQS_V_PASS);
    if (fails) { printf("[test_oq_split] FAIL: %llu check(s), first: %s\n", fails, first_fail); return 1; }
    printf("[test_oq_split] PASS\n");
    return 0;
}
