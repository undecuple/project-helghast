/* kz3_fclock.h: the vblank schedule of KZ3_FRAME_CLOCK=1 (patch 2234), pure C, shared by port/kz3/main.cpp (the vclock
 * thread) and tools/smoke/test_frame_clock.c. No OS calls: the caller passes QPC ticks and its frequency.
 *
 * Tick k of a run is due at t0 + k * qpf / (2 * limit), computed from the absolute k in integers, so lateness and
 * rounding never accumulate (the old loop added a whole-millisecond tick to a GetTickCount64 grid: 62.5 Hz for 30).
 * The backlog rules are today's (port/kz3/main.cpp frame_clock): fire every due tick, at most 240 in one go, then
 * resync to now; with KZ3_VBLANK_CATCHUP=0, a backlog over 250 ms is dropped (re-anchored to now) before firing.
 * A limit change re-anchors at the next due tick. Single thread (the vclock thread); the reporter reads on the same
 * thread. */
#ifndef KZ3_FCLOCK_H
#define KZ3_FCLOCK_H
#include <stdint.h>
#include <string.h>

#define KZ3FC_MAX_BURST 240
#define KZ3FC_DROP_MS   250
#define KZ3FC_HB 64   /* lateness histogram: 0-3 us exact, then four buckets per octave */

typedef struct kz3fc {
    int64_t qpf;        /* ticks per second */
    int64_t t0;         /* anchor: tick 0 of the current run */
    uint64_t k;         /* next tick to fire, counted from t0 */
    int limit;          /* frame rate limit (30 / 60 / 120); vblanks per second = 2 * limit */
    int catchup;        /* 1 = today's default (fire up to 240 then resync), 0 = drop a backlog over 250 ms */
    /* counters of the current report window */
    uint64_t fired, fired_catchup, dropped, resyncs;
    uint64_t late_h[KZ3FC_HB], late_n, late_max_us;
} kz3fc;

static inline void kz3fc_init(kz3fc* s, int64_t qpf, int64_t now, int limit, int catchup)
{
    memset(s, 0, sizeof *s);
    s->qpf = qpf; s->t0 = now; s->k = 0; s->limit = limit > 0 ? limit : 30; s->catchup = catchup;
}

/* The due time of tick k of the current run. */
static inline int64_t kz3fc_deadline(const kz3fc* s, uint64_t k)
{
    return s->t0 + (int64_t)((k * (uint64_t)s->qpf) / (2u * (uint64_t)s->limit));   /*ABSOLUTE*/
}
static inline int64_t kz3fc_next(const kz3fc* s) { return kz3fc_deadline(s, s->k); }

static inline int kz3fc_hbucket(uint64_t us)
{
    if (us < 4) return (int)us;
    int oct = 63; while (!((us >> oct) & 1u)) oct--;
    const int b = 4 + (oct - 2) * 4 + (int)((us >> (oct - 2)) & 3u);
    return b < KZ3FC_HB ? b : KZ3FC_HB - 1;
}
static inline uint64_t kz3fc_hbound(int b)
{
    if (b < 4) return (uint64_t)b;
    const int oct = (b - 4) / 4 + 2, sub = (b - 4) % 4;
    return ((uint64_t)(4 + sub + 1) << (oct - 2)) - 1;
}
static inline uint64_t kz3fc_late_pct(const kz3fc* s, double p)
{
    if (!s->late_n) return 0;
    uint64_t want = (uint64_t)((double)s->late_n * p + 0.5); if (!want) want = 1;
    uint64_t c = 0;
    for (int b = 0; b < KZ3FC_HB; b++) { c += s->late_h[b]; if (c >= want) return kz3fc_hbound(b); }
    return s->late_max_us;
}

/* A new limit takes effect from the next due tick (no burst, no gap). */
static inline void kz3fc_set_limit(kz3fc* s, int limit)
{
    if (limit <= 0 || limit == s->limit) return;
    s->t0 = kz3fc_next(s); s->k = 0; s->limit = limit;
}

/* Fire every tick due at `now` under the backlog rules; tick(arg, now, deadline) runs once per tick. Returns the
 * number fired. now is read once by the caller (the ticks themselves are short: counters and a kick). */
static inline unsigned kz3fc_fire_due(kz3fc* s, int64_t now, void (*tick)(void*, int64_t, int64_t), void* arg)
{
    if (!s->catchup && now - kz3fc_next(s) > (int64_t)KZ3FC_DROP_MS * s->qpf / 1000) {
        /* count the ticks dropped: those due up to now */
        const uint64_t due = (uint64_t)((now - s->t0) * 2 * (int64_t)s->limit / s->qpf) + 1u;
        s->dropped += due > s->k ? due - s->k : 0;
        s->t0 = now; s->k = 0;
    }
    unsigned fired = 0;
    while (kz3fc_next(s) <= now && fired < KZ3FC_MAX_BURST) {
        const int64_t dl = kz3fc_next(s), late = now - dl;
        const uint64_t us = (uint64_t)(late * 1000000 / s->qpf);
        s->late_h[kz3fc_hbucket(us)]++; s->late_n++; if (us > s->late_max_us) s->late_max_us = us;
        if (fired) s->fired_catchup++;
        if (tick) tick(arg, now, dl);
        s->k++; fired++;
    }
    s->fired += fired;
    if (fired >= KZ3FC_MAX_BURST && kz3fc_next(s) <= now) { s->t0 = now; s->k = 0; s->resyncs++; }   /* fell too far behind */
    return fired;
}

/* One round of the vclock thread (port/kz3/main.cpp kz3_vclock_main; the host test's T1b runs this same function):
 * apply the limit, fire every tick due at now() under the backlog rules, and return the absolute time to sleep until.
 * The target is the next deadline of the schedule, never "now + one period" after the work (that drifts late by the
 * work's length every tick: the host test's negative control). fired may be NULL. */
static inline int64_t kz3fc_round(kz3fc* s, int limit, int64_t (*now)(void*), void* now_arg,
                                  void (*tick)(void*, int64_t, int64_t), void* arg, unsigned* fired)
{
    kz3fc_set_limit(s, limit);
    const unsigned n = kz3fc_fire_due(s, now(now_arg), tick, arg);
    if (fired) *fired = n;
    return kz3fc_next(s);   /*SLEEP_UNTIL*/
}

static inline void kz3fc_window_reset(kz3fc* s)
{
    s->fired = s->fired_catchup = s->dropped = s->resyncs = 0;
    memset(s->late_h, 0, sizeof s->late_h); s->late_n = 0; s->late_max_us = 0;
}

#endif
