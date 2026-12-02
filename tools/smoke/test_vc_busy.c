/* Host test for KZ3 patch 2224: the busy rule of libs/video/rsx_vd_seal.h. A device-cache entry whose fill bytes are not done (busy_seq > done_seq)
 * must not be dropped or invalidated: ldv_wait_idle is the hook at ld_vc_drop and at the top of the lookup's state==2 branch. No game data, no GPU.
 * tools/smoke/test_vc_busy.sh builds this plain and with -DLDV_MUTANT_NO_BUSY_CHECK and requires the mutant to FAIL.
 *
 *   1. inline: every fill's bytes are done at its commit, so a drop or a lookup never finds a busy entry (busy_bad 0) over a random stream of fills,
 *      lookups and invalidations.
 *   2. lagging bytes (O8): with the done seq held back, a drop of a busy entry and a lookup of a busy entry are both counted (the hook a worker would wait in);
 *      once done catches up they are not.
 *   3. the lookup path: an invalidation found by the lookup of a busy entry is counted, including when the entry was only just committed.
 */
#include "rsx_vd_seal.h"
#include <stdio.h>
#include <stdlib.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("[test_vc_busy] FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint32_t xs = 777331;
static uint32_t rnd(void) { xs ^= xs << 13; xs ^= xs >> 17; xs ^= xs << 5; return xs; }

typedef struct { int state; uint64_t busy_seq; } ent;
typedef struct { ent e[32]; uint64_t seq, done; ldf_stats st; } cache_t;

static void drop(cache_t* c, ent* e) { ldv_wait_idle(e->busy_seq, c->done, &c->st); e->state = 1; }          /* ld_vc_drop */
static void lookup(cache_t* c, ent* e) { if (e->state == 2) ldv_wait_idle(e->busy_seq, c->done, &c->st); }     /* top of the state==2 branch */
static void fill_inline(cache_t* c, ent* e) { drop(c, e); const uint64_t s = ++c->seq; c->done = s; e->busy_seq = s; e->state = 2; }   /* decide, bytes, commit */
static void fill_lagging(cache_t* c, ent* e) { drop(c, e); const uint64_t s = ++c->seq; e->busy_seq = s; e->state = 2; }              /* the bytes are still pending */

static void test_inline(void)
{
    cache_t c; memset(&c, 0, sizeof c);
    for (int i = 0; i < 20000; i++) {
        ent* e = &c.e[rnd() % 32];
        switch (rnd() % 3) { case 0: fill_inline(&c, e); break; case 1: lookup(&c, e); break; default: if (e->state == 2) drop(&c, e); break; }
    }
    CHECK(c.st.busy_bad == 0, "inline fills were found busy %llu times", (unsigned long long)c.st.busy_bad);
    printf("[test_vc_busy] inline: 20000 random fills, lookups and drops, no busy entry met\n");
}

static void test_lagging(void)
{
    cache_t c; memset(&c, 0, sizeof c);
    ent* e = &c.e[3];
    fill_lagging(&c, e);                       /* seq 1 pending: done = 0 */
    lookup(&c, e);
    CHECK(c.st.busy_bad == 1, "a lookup of a busy entry was not counted (busy_bad=%llu)", (unsigned long long)c.st.busy_bad);
    drop(&c, e);
    CHECK(c.st.busy_bad == 2, "a drop of a busy entry was not counted (busy_bad=%llu)", (unsigned long long)c.st.busy_bad);
    e->state = 2;                              /* back to filled, still pending */
    c.done = e->busy_seq;                      /* the worker finished */
    lookup(&c, e); drop(&c, e);
    CHECK(c.st.busy_bad == 2, "a finished entry was counted busy (busy_bad=%llu)", (unsigned long long)c.st.busy_bad);
    /* an entry just committed after an older fill: done is ahead of an older busy_seq but behind this one */
    cache_t d; memset(&d, 0, sizeof d);
    fill_inline(&d, &d.e[0]);                  /* seq 1 done */
    fill_lagging(&d, &d.e[1]);                 /* seq 2 pending */
    lookup(&d, &d.e[0]); CHECK(d.st.busy_bad == 0, "an old finished entry was counted busy");
    lookup(&d, &d.e[1]); CHECK(d.st.busy_bad == 1, "the newer pending entry was not counted busy");
    printf("[test_vc_busy] lagging bytes: a drop or a lookup of a pending entry is counted, a finished one is not\n");
}

int main(void)
{
    test_inline(); test_lagging();
    if (fails) { printf("[test_vc_busy] %d failure(s)\n", fails); return 1; }
    printf("[test_vc_busy] all checks passed\n");
    return 0;
}
