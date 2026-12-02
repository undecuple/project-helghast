/* Host test for KZ3 patch 2224: the seal list (oq_close first), the B1 fill edge and the seal assert, libs/video/rsx_vd_seal.h plus the occlusion-query
 * chunk tracker of rsx_draw_packet.h. No game data, no GPU. tools/smoke/test_vd_seal.sh builds this plain and with one mutant per guarded condition
 * (-DLDF_MUTANT_*, -DLDV_MUTANT_*, -DLDP_MUTANT_OQ_SPLIT_OK) and requires every mutant to FAIL.
 *
 * The driver is a model of ld_vd_fill / ld_vbd_submit / ld_flush_body written against the same functions the live renderer calls (ldf_append,
 * ldf_seal_check, ldv_seal_begin/step, ldp_oqt_*).
 *   1. fill edge: decide -> bytes -> append, with a seal landing between decide and commit (the design's "submit between decision and commit"): the entry is
 *      not in the table yet, so the seal sees only complete entries (seal_bad 0, edge_bad 0).
 *   2. a wrong driver that appends before the bytes (the order B1 forbids) is counted by ldf_append (edge_bad) and by the seal check (seal_bad).
 *   3. an entry whose bytes were written after the seal (stage_seq > seal seq) is counted by the seal check.
 *   4. seal list: every seal kind starts with oq_close (closes_first == seals, not_first 0); a driver that does another step first is counted.
 *   5. an occlusion query ends in the chunk it began in when the seal closes it first; a driver that resets the list (new chunk) before oq_close splits it
 *      and ldp_oqt counts it.
 */
#include "rsx_draw_packet.h"
#include "rsx_vd_seal.h"
#include <stdio.h>
#include <stdlib.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("[test_vd_seal] FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint32_t xs = 424243;
static uint32_t rnd(void) { xs ^= xs << 13; xs ^= xs >> 17; xs ^= xs << 5; return xs; }

#define CAP 64u
typedef struct { ldf_entry cp[CAP]; uint32_t n; uint64_t seq, done; ldf_stats st; } vd_t;

/* the right order: decide (seq), bytes (done), commit (append with the stage seq) */
static void fill_ok(vd_t* v, int seal_between)
{
    const uint64_t seq = ++v->seq;                       /* decide */
    if (seal_between) { ldf_seal_check(v->cp, v->n, v->seq, &v->st); v->n = 0; }
    v->done = seq;                                        /* bytes */
    ldf_append(v->cp, &v->n, CAP, 1, 2, 3, v->done >= seq ? seq : 0, &v->st);   /* commit */
}
/* the forbidden order: the entry is appended at decide, its bytes come later */
static void fill_early(vd_t* v, int seal_between)
{
    const uint64_t seq = ++v->seq;
    ldf_append(v->cp, &v->n, CAP, 1, 2, 3, v->done >= seq ? seq : 0, &v->st);   /* appended before the bytes: stage_seq 0 */
    if (seal_between) { ldf_seal_check(v->cp, v->n, v->seq, &v->st); v->n = 0; }
    v->done = seq;
}

static void test_fill_edge(void)
{
    vd_t v; memset(&v, 0, sizeof v);
    for (int i = 0; i < 2000; i++) {
        fill_ok(&v, (int)(rnd() % 3 == 0));
        if (rnd() % 5 == 0) { ldf_seal_check(v.cp, v.n, v.seq, &v.st); v.n = 0; }
        if (v.n + 2 >= CAP) { ldf_seal_check(v.cp, v.n, v.seq, &v.st); v.n = 0; }
    }
    CHECK(v.st.edge_bad == 0 && v.st.seal_bad == 0, "the right order was flagged: edge_bad=%llu seal_bad=%llu", (unsigned long long)v.st.edge_bad, (unsigned long long)v.st.seal_bad);
    CHECK(v.st.appends == 2000, "appends %llu", (unsigned long long)v.st.appends);

    vd_t w; memset(&w, 0, sizeof w);
    for (int i = 0; i < 100; i++) { fill_early(&w, 1); }
    CHECK(w.st.edge_bad == 100, "an append before the bytes was not counted at the edge (edge_bad=%llu, want 100)", (unsigned long long)w.st.edge_bad);
    CHECK(w.st.seal_bad == 100, "a seal between an early append and its bytes was not counted (seal_bad=%llu, want 100)", (unsigned long long)w.st.seal_bad);
    printf("[test_vd_seal] fill edge: right order clean over 2000 fills (seals between decision and commit included); 100 early appends counted at edge and seal\n");
}

static void test_stage_after_seal(void)
{
    vd_t v; memset(&v, 0, sizeof v);
    v.seq = 10;
    ldf_append(v.cp, &v.n, CAP, 1, 2, 3, 10, &v.st);   /* staged at seq 10, sealed at 10: fine */
    ldf_append(v.cp, &v.n, CAP, 4, 5, 6, 12, &v.st);   /* staged at seq 12: after the seal at 10 */
    const uint32_t bad = ldf_seal_check(v.cp, v.n, 10, &v.st);
    CHECK(bad == 1, "an entry staged after the seal was not counted exactly once (bad=%u)", bad);
    printf("[test_vd_seal] seal check: a copy entry staged after the seal is counted\n");
}

/* the seal funnel model: steps in the given order */
static void seal_run(ldv_seal_log* l, int kind, const int* steps, int n)
{ ldv_seal_begin(l, kind); for (int i = 0; i < n; i++) ldv_seal_step(l, steps[i]); }
static void test_seal_order(void)
{
    ldv_seal_log l; memset(&l, 0, sizeof l);
    const int good[3] = { LDV_STEP_OQ_CLOSE, LDV_STEP_FILL_CHECK, LDV_STEP_CLOSE };
    for (int k = 0; k < LDV_SEAL_KINDS; k++) for (int r = 0; r < 20; r++) seal_run(&l, k, good, 3);
    CHECK(l.closes_first == (uint64_t)LDV_SEAL_KINDS * 20 && l.not_first == 0, "oq_close first: closes_first=%llu not_first=%llu", (unsigned long long)l.closes_first, (unsigned long long)l.not_first);
    uint64_t total = 0; for (int k = 0; k < LDV_SEAL_KINDS; k++) total += l.n[k];
    CHECK(total == (uint64_t)LDV_SEAL_KINDS * 20, "per-kind counts %llu", (unsigned long long)total);
    const int bad[3] = { LDV_STEP_FILL_CHECK, LDV_STEP_OQ_CLOSE, LDV_STEP_CLOSE };
    seal_run(&l, LDV_SEAL_FLUSH, bad, 3);
    CHECK(l.not_first == 1, "a seal that checked the fills before oq_close was not counted (not_first=%llu)", (unsigned long long)l.not_first);
    printf("[test_vd_seal] seal list: %d kinds, oq_close first every time; a seal with another first step is counted\n", LDV_SEAL_KINDS);
}

/* query chunks: the seal closes the open query (EndQuery in its chunk) and only then resets the list (chunk++) */
static void test_oq_chunk(void)
{
    ldp_oqt t; memset(&t, 0, sizeof t);
    uint32_t chunk = 1;
    for (int i = 0; i < 200; i++) {
        ldp_oqt_begin(&t, chunk, (uint32_t)i);
        ldp_oqt_end(&t, chunk); chunk++;                              /* oq_close first, then the list reset */
    }
    CHECK(t.split == 0 && t.begins == 200 && t.ends == 200, "closing first split a query: split=%llu begins=%llu ends=%llu", (unsigned long long)t.split, (unsigned long long)t.begins, (unsigned long long)t.ends);
    ldp_oqt u; memset(&u, 0, sizeof u); chunk = 1;
    for (int i = 0; i < 50; i++) { ldp_oqt_begin(&u, chunk, (uint32_t)i); chunk++; ldp_oqt_end(&u, chunk); }   /* the wrong order: reset, then close */
    CHECK(u.split == 50, "a reset before the close was not counted as a split query (split=%llu, want 50)", (unsigned long long)u.split);
    printf("[test_vd_seal] queries: the close-first order keeps Begin and End in one chunk; reset-then-close is counted as split\n");
}

int main(void)
{
    test_fill_edge(); test_stage_after_seal(); test_seal_order(); test_oq_chunk();
    if (fails) { printf("[test_vd_seal] %d failure(s)\n", fails); return 1; }
    printf("[test_vd_seal] all checks passed\n");
    return 0;
}
