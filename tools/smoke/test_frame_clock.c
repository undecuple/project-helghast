/* Host test for KZ3 patch 2234 (KZ3_FRAME_CLOCK): the vclock schedule (port/kz3/kz3_fclock.h) and the walker wake
 * protocol (libs/video/rsx_walker_wake.h in the patched toolkit). No GPU, no game. Built and run by
 * tools/smoke/test_frame_clock.sh, which also runs the negative controls.
 *
 *   t sched      T1a: exact integer deadlines over 1e6 ticks (qpf 10 MHz, 60/120/240 Hz), backlog rules, limit change
 *   t realtime   T1b: three vclock loops in parallel threads (60/120/240 Hz, KZ3_FC_RT_SECS s, default 10) with 200-800 us
 *                of injected work per tick, each round kz3fc_round (the function main.cpp's vclock thread runs) and a
 *                sleep to the time it returns (clock_nanosleep TIMER_ABSTIME): tick count within 0.5 % of rate x
 *                seconds AND median lateness under 1 ms (the count alone cannot tell late ticks: catch-up fires them).
 *                The shell's control mutates kz3fc_round to sleep one period after the work and must FAIL.
 *   t wake       T2a: KZ3_FC_HANDOFFS (default 300000) hand-offs from three producer threads (SPU PUT order, PPU store
 *                order, put publish) to one consumer in rsx_ww_wait with no timeout and no vblank kick; lines armed
 *                before the start; ready() is the shipped rsx_ww_ready_rule. A consumer blocked for 2 s while ready()
 *                holds is a missed wake (FAIL).
 *   t firstarm   T2b: the first-arm race forced on every line's first use: the producer tests the mark (not armed yet),
 *                the walker arms and sleeps, then the store lands and reaches no watch. Only the 2 ms vblank kick can
 *                wake the consumer: every hand-off must complete, backstop_found must count at least half the forced
 *                ones. KZ3_FC_NO_VBLANK=1 (the shell's control) removes the kick and must FAIL (missed wake).
 *   t rules      T2c: the shipped decisions: rsx_ww_ready_rule and rsx_ww_end_parked_rule over a table, the put watch's
 *                one-kick-per-value rule, and the timed wake at a queued fence's publication slot (no kick at all).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "rsx_walker_wake.h"
#include "kz3_fclock.h"

_Static_assert(RSX_WW_VBLANK == 4, "port/kz3/main.cpp passes 4 (KZ3_WW_VBLANK) for RSX_WW_VBLANK");

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { fprintf(stderr, "[test_frame_clock] FAIL %s:%d: ", __FILE__, __LINE__); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); g_fail = 1; } } while (0)

static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
static void spin_ns(uint64_t ns) { const uint64_t e = now_ns() + ns; while (now_ns() < e) {} }
static __thread uint64_t t_rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(void) { t_rng ^= t_rng << 13; t_rng ^= t_rng >> 7; t_rng ^= t_rng << 17; return (uint32_t)(t_rng >> 11); }

/* ---------------- T1a: schedule on a fake clock ---------------- */
static unsigned g_ticks;
static void count_tick(void* a, int64_t now, int64_t dl) { (void)a; (void)now; (void)dl; g_ticks++; }

static void t_sched(void)
{
    const int64_t qpf = 10000000;
    const int limits[3] = { 30, 60, 120 };
    for (int li = 0; li < 3; li++) {
        kz3fc s; kz3fc_init(&s, qpf, 123456789, limits[li], 1);
        const unsigned __int128 hz = 2u * (unsigned)limits[li];
        int64_t prev = 0; int bad = 0;
        for (uint64_t k = 0; k <= 1000000; k++) {
            const int64_t want = 123456789 + (int64_t)(((unsigned __int128)k * (unsigned __int128)qpf) / hz);
            const int64_t got = kz3fc_deadline(&s, k);
            if (got != want && bad++ < 3) CHECK(0, "limit %d tick %llu: deadline %lld, want %lld", limits[li], (unsigned long long)k, (long long)got, (long long)want);
            if (k && (got - prev < qpf / (int64_t)hz || got - prev > qpf / (int64_t)hz + 1) && bad++ < 3)
                CHECK(0, "limit %d tick %llu: spacing %lld", limits[li], (unsigned long long)k, (long long)(got - prev));
            prev = got;
        }
        /* tick 1e6 lands at exactly 1e6 / rate seconds: no accumulated drift */
        CHECK(kz3fc_deadline(&s, (uint64_t)hz * 1000) == 123456789 + 1000 * qpf, "limit %d: 1000 s of ticks drifted", limits[li]);
        /* firing on time: one tick per call, none late */
        g_ticks = 0;
        for (int i = 0; i < 1000; i++) CHECK(kz3fc_fire_due(&s, kz3fc_next(&s), count_tick, NULL) == 1, "on-time call did not fire one tick");
        CHECK(g_ticks == 1000 && s.fired_catchup == 0 && s.late_max_us == 0, "on-time ticks: %u fired, %llu catch-up", g_ticks, (unsigned long long)s.fired_catchup);
    }
    { /* catch-up on: a 300 ms stall at 240/s fires the 72 owed ticks at once, no resync */
        kz3fc s; kz3fc_init(&s, qpf, 0, 120, 1);
        kz3fc_fire_due(&s, 0, count_tick, NULL);
        const int64_t now = 300 * qpf / 1000;
        g_ticks = 0;
        const unsigned n = kz3fc_fire_due(&s, now, count_tick, NULL);
        CHECK(n == 72 && s.resyncs == 0 && s.fired_catchup == 71, "300 ms stall, catch-up: fired %u (want 72), resync %llu", n, (unsigned long long)s.resyncs);
        CHECK(kz3fc_next(&s) > now, "after catch-up the next tick is not in the future");
        /* a 2 s stall owes 480: 240 fire, then resync to now */
        const int64_t now2 = now + 2 * qpf;
        const unsigned n2 = kz3fc_fire_due(&s, now2, count_tick, NULL);
        CHECK(n2 == 240 && s.resyncs == 1 && kz3fc_next(&s) == now2, "2 s stall: fired %u (want 240), resync %llu", n2, (unsigned long long)s.resyncs);
        CHECK(kz3fc_fire_due(&s, now2, count_tick, NULL) == 1, "after the resync the tick at now does not fire");
    }
    { /* catch-up off (KZ3_VBLANK_CATCHUP=0): a backlog over 250 ms is dropped, one tick fires at now */
        kz3fc s; kz3fc_init(&s, qpf, 0, 120, 0);
        kz3fc_fire_due(&s, 0, count_tick, NULL);
        const int64_t now = 300 * qpf / 1000;
        const unsigned n = kz3fc_fire_due(&s, now, count_tick, NULL);
        CHECK(n == 1 && s.dropped == 72 && kz3fc_next(&s) > now, "300 ms stall, drop: fired %u (want 1), dropped %llu (want 72)", n, (unsigned long long)s.dropped);
        /* 200 ms is under the drop line: all 48 owed fire */
        const int64_t now2 = kz3fc_next(&s) - qpf / 240 + 200 * qpf / 1000;
        const unsigned n2 = kz3fc_fire_due(&s, now2, count_tick, NULL);
        CHECK(n2 == 48, "200 ms stall, drop rule: fired %u (want 48)", n2);
    }
    { /* a limit change takes effect at the next due tick: no gap, no burst */
        kz3fc s; kz3fc_init(&s, qpf, 0, 30, 1);
        for (int i = 0; i < 10; i++) kz3fc_fire_due(&s, kz3fc_next(&s), count_tick, NULL);
        const int64_t due = kz3fc_next(&s);
        kz3fc_set_limit(&s, 60);
        CHECK(kz3fc_next(&s) == due, "limit change moved the next due tick");
        kz3fc_fire_due(&s, due, count_tick, NULL);
        CHECK(kz3fc_next(&s) - due == qpf / 120, "after 30 -> 60 the spacing is %lld (want %lld)", (long long)(kz3fc_next(&s) - due), (long long)(qpf / 120));
    }
    if (!g_fail) printf("[test_frame_clock] T1a schedule (exact deadlines x 3 rates x 1e6 ticks, backlog rules, limit change): PASS\n");
}

/* ---------------- T1b: real-time loops ---------------- */
typedef struct { int limit; double secs; unsigned ticks; double rate; uint64_t late_p50, late_p99, late_max; } rt_arg;
static void rt_tick(void* a, int64_t now, int64_t dl) { (void)now; (void)dl; ((rt_arg*)a)->ticks++; spin_ns(200000 + rnd() % 600001); }
static int64_t rt_now(void* a) { (void)a; return (int64_t)now_ns(); }
static void* rt_main(void* p)
{
    rt_arg* a = (rt_arg*)p;
    t_rng ^= (uint64_t)a->limit * 0x2545F4914F6CDD1Dull;
    const int64_t t0 = (int64_t)now_ns(), end = t0 + (int64_t)(a->secs * 1e9);
    kz3fc s; kz3fc_init(&s, 1000000000, t0, a->limit, 1);
    for (;;) {   /* main.cpp kz3_vclock_main: kz3fc_round, then sleep to the time it returned */
        if ((int64_t)now_ns() >= end) break;
        int64_t until = kz3fc_round(&s, a->limit, rt_now, NULL, rt_tick, a, NULL);
        if (until > end) until = end;
        struct timespec ts = { (time_t)(until / 1000000000), (long)(until % 1000000000) };
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {}
    }
    a->rate = 2.0 * a->limit;
    a->late_p50 = kz3fc_late_pct(&s, 0.50); a->late_p99 = kz3fc_late_pct(&s, 0.99); a->late_max = s.late_max_us;
    return NULL;
}
static void t_realtime(void)
{
    const char* e = getenv("KZ3_FC_RT_SECS");
    const double secs = e ? atof(e) : 10.0;
    rt_arg a[3] = { { 30, secs, 0, 0, 0, 0, 0 }, { 60, secs, 0, 0, 0, 0, 0 }, { 120, secs, 0, 0, 0, 0, 0 } };
    pthread_t th[3];
    for (int i = 0; i < 3; i++) pthread_create(&th[i], NULL, rt_main, &a[i]);
    for (int i = 0; i < 3; i++) pthread_join(th[i], NULL);
    int ok = 1;
    for (int i = 0; i < 3; i++) {
        const double want = a[i].rate * secs, err = ((double)a[i].ticks - want) / want;
        printf("[test_frame_clock] T1b %3.0f Hz: %u ticks in %.1f s (want %.0f, %+.2f %%), late_us p50/p99/max %llu/%llu/%llu\n",
               a[i].rate, a[i].ticks, secs, want, err * 100, (unsigned long long)a[i].late_p50, (unsigned long long)a[i].late_p99,
               (unsigned long long)a[i].late_max);
        if (err > 0.005 || err < -0.005) ok = 0;
        CHECK(a[i].late_p50 < 1000, "%.0f Hz: median tick lateness %llu us (want < 1000)", a[i].rate, (unsigned long long)a[i].late_p50);
        if (a[i].late_p50 >= 1000) ok = 0;
    }
    CHECK(ok, "real-time tick count off by more than 0.5 %% or ticks late");
    if (ok) printf("[test_frame_clock] T1b real-time kz3fc_round with 200-800 us of work per tick, count and lateness: PASS\n");
}

/* ---------------- T2: wake protocol ---------------- */
#define NLMAX 2048           /* park lines (8 in the stress, 2048 fresh ones in first-arm); line NLMAX is the control register (put) line */
#define NL NLMAX
static uint32_t g_nl = 8;
static _Atomic uint32_t g_word[NL + 1];
static _Atomic int g_marked[NL + 1];
static pthread_mutex_t g_ll = PTHREAD_MUTEX_INITIALIZER;   /* the lock-line lock */
static rsx_ww W;
static _Atomic uint32_t g_getoff;    /* consumer: the walker's get (put hand-offs) */
static _Atomic int g_parked;         /* consumer: the last pass ended on the park */
static _Atomic uint64_t g_req;       /* hand-off request: h << 20 | kind << 16 | line (0 = none) */
static _Atomic uint64_t g_done, g_in_wait, g_unnotified, g_cb_calls, g_tested;
static _Atomic int g_stop;

static uint32_t rd(uint32_t ea) { return atomic_load_explicit(&g_word[ea], memory_order_relaxed); }
/* the watch callbacks of cellGcmSys.c (after the bytes landed, under the lock) */
static void watch_cb(uint32_t line)
{
    atomic_fetch_add_explicit(&g_cb_calls, 1, memory_order_relaxed);
    if (line == NL) rsx_ww_on_put_write(&W, NL, rd);
    else rsx_ww_on_park_write(&W, rd);
}
/* SPU DMA PUT order (spu_dma.h unlocked branch: copy, then re-test the mark, then notify under the lock) */
static void write_spu(uint32_t ea, uint32_t v)
{
    if (atomic_load_explicit(&g_marked[ea], memory_order_relaxed)) {
        pthread_mutex_lock(&g_ll); atomic_store_explicit(&g_word[ea], v, memory_order_relaxed); watch_cb(ea); pthread_mutex_unlock(&g_ll);
        return;
    }
    atomic_store_explicit(&g_word[ea], v, memory_order_relaxed);
    if (atomic_load_explicit(&g_marked[ea], memory_order_relaxed)) { pthread_mutex_lock(&g_ll); watch_cb(ea); pthread_mutex_unlock(&g_ll); }
    else atomic_fetch_add(&g_unnotified, 1);
}
/* PPU store order (VM_WRITE_COH: test the mark, then the locked store + notify, else a plain store) */
static void write_ppu(uint32_t ea, uint32_t v)
{
    if (atomic_load_explicit(&g_marked[ea], memory_order_relaxed)) {
        pthread_mutex_lock(&g_ll); atomic_store_explicit(&g_word[ea], v, memory_order_relaxed); watch_cb(ea); pthread_mutex_unlock(&g_ll);
    } else { atomic_store_explicit(&g_word[ea], v, memory_order_relaxed); atomic_fetch_add(&g_unnotified, 1); }
}
static void arm(uint32_t ea) { pthread_mutex_lock(&g_ll); atomic_store_explicit(&g_marked[ea], 1, memory_order_relaxed); pthread_mutex_unlock(&g_ll); }

/* gcm_ww_ready: the test's state into the shipped rule */
static int ready(void* a)
{
    (void)a;
    rsx_ww_view v; memset(&v, 0, sizeof v);
    v.end_parked = atomic_load(&g_parked);
    v.put = rd(NL); v.getoff = atomic_load(&g_getoff);
    return rsx_ww_ready_rule(&W, &v, rd);
}

static void* producer(void* p)
{
    const int kind = (int)(intptr_t)p;
    t_rng ^= (uint64_t)(kind + 1) * 0x9E3779B97F4A7C15ull;
    uint64_t last = 0;
    while (!atomic_load(&g_stop)) {
        const uint64_t r = atomic_load_explicit(&g_req, memory_order_acquire);
        if (r == last || ((r >> 16) & 15u) != (uint64_t)kind) { if (rnd() % 4 == 0) sched_yield(); continue; }
        last = r;
        if (r >> 63) {   /* T2b forced first-arm race: mark test first (not armed yet), the store after the walker sleeps */
            const uint32_t ea = (uint32_t)(r & 0xFFFFu);
            const int marked = atomic_load_explicit(&g_marked[ea], memory_order_relaxed);
            atomic_store(&g_tested, (r >> 20) & 0xFFFFFFFFFFull);
            while (!atomic_load(&g_stop) && !(atomic_load(&g_in_wait) && atomic_load(&W.ev.waiters))) sched_yield();
            spin_ns(1000000);   /* the consumer is past its ready() check, asleep */
            const uint32_t v = rd(ea) + 1u;
            if (marked) { pthread_mutex_lock(&g_ll); atomic_store_explicit(&g_word[ea], v, memory_order_relaxed); watch_cb(ea); pthread_mutex_unlock(&g_ll); }
            else { atomic_store_explicit(&g_word[ea], v, memory_order_relaxed); atomic_fetch_add(&g_unnotified, 1); }
            continue;
        }
        if (rnd() % 16 == 0) spin_ns(rnd() % 200001);           /* 0-200 us on one hand-off in 16 */
        else for (unsigned y = rnd() % 4; y; y--) sched_yield();
        const uint32_t ea = (uint32_t)(r & 0xFFFFu);
        const uint32_t v = rd(ea) + 1u;
        if (kind == 0) write_spu(ea, v);
        else write_ppu(ea, v);                                     /* kind 1: park via PPU store; kind 2: put publish */
    }
    return NULL;
}
static void* vblank(void* p)
{
    const uint64_t period = (uint64_t)(uintptr_t)p;
    while (!atomic_load(&g_stop)) { spin_ns(period); rsx_ww_kick(&W, RSX_WW_VBLANK); }
    return NULL;
}
static void* watchdog(void* p)
{
    (void)p;
    uint64_t since = 0, last_done = 0, last_prog = now_ns();
    while (!atomic_load(&g_stop)) {
        struct timespec ts = { 0, 10000000 }; nanosleep(&ts, NULL);
        const uint64_t t = now_ns(), d = atomic_load(&g_done);
        if (d != last_done) { last_done = d; last_prog = t; }
        if (atomic_load(&g_in_wait) && ready(NULL)) { if (!since) since = t; }
        else since = 0;
        if (since && t - since > 2000000000ull) {
            fprintf(stderr, "[test_frame_clock] FAIL: missed wake (consumer blocked 2 s with work ready, hand-off %llu)\n", (unsigned long long)d);
            fflush(stderr); _exit(1);
        }
        if (t - last_prog > 20000000000ull) {
            fprintf(stderr, "[test_frame_clock] FAIL: no hand-off for 20 s (at %llu)\n", (unsigned long long)d);
            fflush(stderr); _exit(1);
        }
    }
    return NULL;
}

static int t_wake(int firstarm)
{
    const char* e = getenv("KZ3_FC_HANDOFFS");
    g_nl = firstarm ? 512 : 8;
    const uint64_t n = e ? strtoull(e, NULL, 10) : (firstarm ? 3 * g_nl * 4 : 300000);   /* first-arm: every line used 4 times */
    const int no_vblank = firstarm && getenv("KZ3_FC_NO_VBLANK") && *getenv("KZ3_FC_NO_VBLANK") == '1';
    memset((void*)g_word, 0, sizeof g_word); memset((void*)g_marked, 0, sizeof g_marked);
    rsx_ww_init(&W);
    atomic_store(&g_req, 0); atomic_store(&g_done, 0); atomic_store(&g_unnotified, 0); atomic_store(&g_stop, 0); atomic_store(&g_tested, 0);
    atomic_store(&g_getoff, 0); atomic_store(&g_parked, 0);
    arm(NL);   /* the control line is armed in cellGcmInit, before the guest has the register */
    rsx_ww_publish_put(&W, 0);
    if (!firstarm) for (uint32_t l = 0; l < g_nl; l++) arm(l);
    static int armed[NLMAX]; memset(armed, 0, sizeof armed);
    pthread_t pr[3], vb, wd;
    for (int k = 0; k < 3; k++) pthread_create(&pr[k], NULL, producer, (void*)(intptr_t)k);
    if (firstarm && !no_vblank) pthread_create(&vb, NULL, vblank, (void*)(uintptr_t)2000000);
    pthread_create(&wd, NULL, watchdog, NULL);
    const uint64_t t0 = now_ns();
    uint64_t waits = 0, forced = 0;
    for (uint64_t h = 1; h <= n; h++) {
        const int kind = (int)(h % 3);
        uint32_t line;
        if (kind < 2) {   /* the walker reaches a park on line L and publishes it (gcm_walker_arm_park) */
            line = (uint32_t)((h / 3) % g_nl);
            rsx_ww_publish_park(&W, line, rd(line));
            atomic_store(&g_parked, 1);
            if (firstarm && !armed[line]) {   /* first use: the producer's mark test runs before the walker arms the line */
                atomic_store_explicit(&g_req, 1ull << 63 | h << 20 | (uint64_t)kind << 16 | line, memory_order_release);
                while (atomic_load(&g_tested) != h) sched_yield();
                armed[line] = 1; arm(line); forced++;
            } else atomic_store_explicit(&g_req, h << 20 | (uint64_t)kind << 16 | line, memory_order_release);
        } else {          /* caught up: get == put, published at the end of the pass */
            line = NL;
            rsx_ww_clear_park(&W);
            atomic_store(&g_parked, 0);
            atomic_store(&g_getoff, rd(NL));
            rsx_ww_publish_put(&W, rd(NL));
            atomic_store_explicit(&g_req, h << 20 | 2u << 16 | NL, memory_order_release);
        }
        while (!ready(NULL)) {
            atomic_store(&g_in_wait, 1);
            waits += (uint64_t)rsx_ww_wait(&W, ready, NULL, NULL, NULL);
            atomic_store(&g_in_wait, 0);
        }
        if (kind == 2) atomic_store(&g_getoff, rd(NL));
        atomic_store(&g_done, h);
    }
    const double secs = (double)(now_ns() - t0) / 1e9;
    atomic_store(&g_stop, 1);
    for (int k = 0; k < 3; k++) pthread_join(pr[k], NULL);
    if (firstarm && !no_vblank) pthread_join(vb, NULL);
    pthread_join(wd, NULL);
    const uint64_t uno = atomic_load(&g_unnotified), bs = atomic_load(&W.backstop_found), sp = atomic_load(&W.spurious);
    printf("[test_frame_clock] T2%s %llu hand-offs in %.1f s: waits %llu, ready at check %llu, spurious %llu, backstop_found %llu, "
           "kicks park %llu put %llu vblank %llu, writes that reached no watch %llu (forced %llu), callbacks %llu\n",
           firstarm ? "b first-arm" : "a stress", (unsigned long long)n, secs, (unsigned long long)waits,
           (unsigned long long)atomic_load(&W.ready_at_check), (unsigned long long)sp, (unsigned long long)bs,
           (unsigned long long)atomic_load(&W.kicks[RSX_WW_PARK_WATCH]), (unsigned long long)atomic_load(&W.kicks[RSX_WW_PUT_WATCH]),
           (unsigned long long)atomic_load(&W.kicks[RSX_WW_VBLANK]), (unsigned long long)uno, (unsigned long long)forced,
           (unsigned long long)atomic_load(&g_cb_calls));
    if (!firstarm) {
        CHECK(uno == 0, "pre-armed lines: %llu writes reached no watch", (unsigned long long)uno);
        CHECK(waits > n / 100, "the consumer almost never slept (%llu waits): the stress did not exercise the wait", (unsigned long long)waits);
        if (!g_fail) printf("[test_frame_clock] T2a no missed wake without a backstop: PASS\n");
    } else {
        CHECK(forced == g_nl && uno == forced, "first-arm race: %llu forced, %llu writes reached no watch (want %u each)",
              (unsigned long long)forced, (unsigned long long)uno, g_nl);
        CHECK(bs * 2 >= forced, "the vblank backstop found only %llu of %llu forced lost wakes", (unsigned long long)bs, (unsigned long long)forced);
        if (!g_fail) printf("[test_frame_clock] T2b forced first-arm race (once per line), the vblank kick woke the walker (backstop_found %llu of %llu), every hand-off completed: PASS\n",
                            (unsigned long long)bs, (unsigned long long)forced);
    }
    return g_fail;
}

/* ---------------- T2c: the shipped decision rules ---------------- */
static uint32_t g_tw[4];
static uint32_t trd(uint32_t ea) { return g_tw[ea]; }
static rsx_ww_view g_tv;
static int tready(void* a) { (void)a; g_tv.now_ns = now_ns(); return rsx_ww_ready_rule(&W, &g_tv, trd); }
static uint64_t tdue(void* a) { (void)a; return g_tv.ref_queued ? g_tv.ref_due_ns : 0; }
static void t_rules(void)
{
    rsx_ww_init(&W);
    rsx_ww_view v;
#define VIEW(fl, pk, hd, rq, pu, go, now, due) (memset(&v, 0, sizeof v), v.flip_pending = (fl), v.end_parked = (pk), v.end_held = (hd), \
        v.ref_queued = (rq), v.put = (pu), v.getoff = (go), v.now_ns = (now), v.ref_due_ns = (due), &v)
    g_tw[1] = 0x20000000u | 0x100;                    /* the park word: a JUMP to itself */
    rsx_ww_publish_park(&W, 1, g_tw[1]);
    CHECK(rsx_ww_ready_rule(&W, VIEW(0, 0, 0, 0, 0x200, 0x200, 0, 0), trd) == 0, "caught up: not ready");
    CHECK(rsx_ww_ready_rule(&W, VIEW(0, 0, 0, 0, 0x240, 0x200, 0, 0), trd) == 1, "put moved: ready");
    CHECK(rsx_ww_ready_rule(&W, VIEW(1, 1, 1, 0, 0x200, 0x200, 0, 0), trd) == 1, "a flip pending: ready (parked, held)");
    CHECK(rsx_ww_ready_rule(&W, VIEW(0, 1, 0, 0, 0x240, 0x100, 0, 0), trd) == 0, "parked, word unchanged, put moved: not ready");
    g_tw[1] = 0x20000400u;                            /* the guest patched the park */
    CHECK(rsx_ww_ready_rule(&W, VIEW(0, 1, 0, 0, 0x100, 0x100, 0, 0), trd) == 1, "parked, word changed: ready");
    rsx_ww_clear_park(&W);
    CHECK(rsx_ww_ready_rule(&W, VIEW(0, 1, 0, 0, 0x240, 0x100, 0, 0), trd) == 0, "parked flag with no published park: not ready");
    CHECK(rsx_ww_ready_rule(&W, VIEW(0, 0, 1, 0, 0x240, 0x200, 0, 0), trd) == 0, "held on a semaphore/report: not ready");
    CHECK(rsx_ww_ready_rule(&W, VIEW(0, 0, 0, 1, 0x200, 0x200, 5000, 4000), trd) == 1, "fence queued, slot passed: ready");
    CHECK(rsx_ww_ready_rule(&W, VIEW(0, 0, 0, 1, 0x200, 0x200, 3000, 4000), trd) == 0, "fence queued, slot ahead: not ready");
    CHECK(rsx_ww_ready_rule(&W, VIEW(0, 1, 0, 1, 0x100, 0x100, 5000, 4000), trd) == 1, "fence queued, slot passed, parked: ready");
    CHECK(rsx_ww_end_parked_rule(1, 0x100, 0x100) == 1, "ended on the park, get there: parked");
    CHECK(rsx_ww_end_parked_rule(1, 0x100, 0x000) == 0, "ended on the park, a recycle moved get: not parked");
    CHECK(rsx_ww_end_parked_rule(0, 0x100, 0x100) == 0, "ended elsewhere: not parked");
    CHECK(rsx_ww_end_parked_rule(1, RSX_WW_NONE, RSX_WW_NONE) == 0, "no published park: not parked");
    /* the put watch: one kick per new value; the walker's own line writes after publishing put stay quiet */
    rsx_ww_init(&W);
    g_tw[2] = 5; rsx_ww_publish_put(&W, 5);
    CHECK(rsx_ww_on_put_write(&W, 2, trd) == 0, "walker's own write, put == seen: no kick");
    g_tw[2] = 7;
    CHECK(rsx_ww_on_put_write(&W, 2, trd) == 1, "put 5 -> 7: kick");
    CHECK(rsx_ww_on_put_write(&W, 2, trd) == 0, "another write on the line, put still 7: no second kick");
    g_tw[2] = 8;
    CHECK(rsx_ww_on_put_write(&W, 2, trd) == 1, "put 7 -> 8: kick");
    rsx_ww_publish_put(&W, 8);
    CHECK(rsx_ww_on_put_write(&W, 2, trd) == 0, "after the walker published 8: no kick");
    CHECK(atomic_load(&W.kicks[RSX_WW_PUT_WATCH]) == 2, "put watch kicks %llu (want 2)", (unsigned long long)atomic_load(&W.kicks[RSX_WW_PUT_WATCH]));
    /* the timed wake: a queued fence, caught up, nothing kicks: the wait ends at the publication slot */
    rsx_ww_init(&W);
    memset(&g_tv, 0, sizeof g_tv);
    g_tv.ref_queued = 1; g_tv.put = g_tv.getoff = 0x200;
    const uint64_t t0 = now_ns();
    g_tv.ref_due_ns = t0 + 3000000;
    alarm(5);   /* a lost timed wake blocks forever: SIGALRM ends the test with a failure */
    const int r = rsx_ww_wait(&W, tready, tdue, NULL, now_ns);
    alarm(0);
    const uint64_t dt = now_ns() - t0;
    CHECK(r == 1 && atomic_load(&W.ref_due) == 1 && tready(NULL), "fence slot: wait %d, ref_due %llu, ready after %d",
          r, (unsigned long long)atomic_load(&W.ref_due), tready(NULL));
    CHECK(dt >= 2900000 && dt < 100000000, "fence slot: woke after %.2f ms (want 3 ms)", (double)dt / 1e6);
    if (!g_fail) printf("[test_frame_clock] T2c rules (ready rule table, end-parked after recycle, put watch once per value, fence slot wake after %.2f ms): PASS\n",
                        (double)dt / 1e6);
#undef VIEW
}

int main(int argc, char** argv)
{
    const char* what = argc > 1 ? argv[1] : "all";
    const int all = !strcmp(what, "all");
    if (all || !strcmp(what, "sched")) t_sched();
    if (all || !strcmp(what, "realtime")) t_realtime();
    if (all || !strcmp(what, "wake")) t_wake(0);
    if (all || !strcmp(what, "firstarm")) t_wake(1);
    if (all || !strcmp(what, "rules")) t_rules();
    if (g_fail) { printf("[test_frame_clock] FAIL\n"); return 1; }
    printf("[test_frame_clock] %s: PASS\n", what);
    return 0;
}
