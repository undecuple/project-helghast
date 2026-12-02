/* KZ3 patch 1168 host test: no lost wakeup when kz3_ready_update skips the kernel wake for an unchanged ready byte.
 * Uses the real kz3_kwake (runtime/spu/spurs_kern_sched.h, POSIX branch) and a model of kz3_ready_update (lock, read old,
 * write, unlock, wake unless skipped) and of kz3_spu_loop (gen, select under the lock, consume or wait on gen).
 * Producers post units (value = old + 1 under the lock), and add no-op noise (store/swap/CAS of the byte's current value,
 * stores of 0 to an idle wid). A consumer that times out (WAIT_MS) while a unit has been pending for longer than
 * LOST_MS is a lost wakeup. Mode arg: 0 old behaviour, 1 skip when old == value, 2 negative control (skip every wake).
 * Build: tools/spu/test_spurs_wake_skip.sh  (ASan, TSan). */
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "spurs_kern_sched.h"

#define NW 4
#define WAIT_MS 150
#define LOST_MS 100
static kz3_kwake kw;
static pthread_mutex_t M = PTHREAD_MUTEX_INITIALIZER;
static unsigned char ready[8];
static long long pend_since[8];     /* ms when the wid went 0 -> nonzero, under M */
static atomic_long produced, consumed, lost, skipped, sent, noops;
static atomic_int stop;
static int mode, nprod = 4, ncons = 4, run_ms = 2000;

static long long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000LL + t.tv_nsec / 1000000; }

/* kz3_ready_update model: kind 0 store(value), 1 swap(value), 2 cas(compare,value), 3 post (value = old + 1 inside the lock) */
static void ready_update(int w, int kind, unsigned cmp, unsigned val)
{
    pthread_mutex_lock(&M);
    const unsigned char old = ready[w];
    if (kind == 3) val = old + 1;
    const int wr = kind != 2 || old == (unsigned char)cmp;
    if (wr) { ready[w] = (unsigned char)val; if (!old && val) pend_since[w] = now_ms(); }
    pthread_mutex_unlock(&M);
    if (!wr) return;
    if (mode == 2 || (mode == 1 && old == (unsigned char)val)) { atomic_fetch_add(&skipped, 1); return; }
    atomic_fetch_add(&sent, 1);
    kz3_kwake_signal(&kw);
}

static void* producer(void* a)
{
    unsigned seed = (unsigned)(size_t)a * 7919u + 1;
    while (!atomic_load(&stop)) {
        const int w = rand_r(&seed) % NW; const unsigned r = rand_r(&seed) % 8;
        if (r < 2) {                                   /* post a unit; production capped by backlog so the byte never wraps */
            pthread_mutex_lock(&M); const int full = ready[w] > 200; pthread_mutex_unlock(&M);
            if (!full) { atomic_fetch_add(&produced, 1); ready_update(w, 3, 0, 0); }
        } else if (r < 4) { pthread_mutex_lock(&M); unsigned c = ready[w]; pthread_mutex_unlock(&M); ready_update(w, 2, c, c); atomic_fetch_add(&noops, 1); }
        else if (r < 5)  { ready_update(5, 0, 0, 0); atomic_fetch_add(&noops, 1); }       /* idle wid, store 0 over 0 */
        else if (r < 6)  { ready_update(6, 1, 0, 0); atomic_fetch_add(&noops, 1); }       /* swap 0 over 0 */
        else if (r < 7)  { ready_update(w, 2, 255, 1); }                                    /* CAS that normally fails */
        else { struct timespec t = {0, (long)(rand_r(&seed) % 300000)}; nanosleep(&t, 0); }   /* gaps: let consumers go to sleep */
    }
    return 0;
}

static void* consumer(void* a)
{
    (void)a;
    while (!atomic_load(&stop) || consumed < produced) {
        const uint32_t gen = kz3_kwake_gen(&kw);
        int got = 0;
        pthread_mutex_lock(&M);
        for (int w = 0; w < NW; w++) if (ready[w]) { ready[w]--; if (ready[w]) pend_since[w] = now_ms(); got = 1; break; }
        pthread_mutex_unlock(&M);
        if (got) { atomic_fetch_add(&consumed, 1); continue; }
        if (!kz3_kwake_wait(&kw, gen, WAIT_MS)) {       /* timed out: is a unit stuck? */
            const long long t = now_ms();
            pthread_mutex_lock(&M);
            for (int w = 0; w < NW; w++) if (ready[w] && t - pend_since[w] > LOST_MS) { atomic_fetch_add(&lost, 1); break; }
            pthread_mutex_unlock(&M);
            if (atomic_load(&stop) && consumed >= produced) break;
        }
    }
    return 0;
}

int main(int argc, char** argv)
{
    if (argc > 1) mode = atoi(argv[1]);
    if (argc > 2) run_ms = atoi(argv[2]);
    kz3_kwake_init(&kw);
    pthread_t p[16], c[16];
    for (long i = 0; i < nprod; i++) pthread_create(&p[i], 0, producer, (void*)(i + 1));
    for (long i = 0; i < ncons; i++) pthread_create(&c[i], 0, consumer, 0);
    struct timespec t = {run_ms / 1000, (run_ms % 1000) * 1000000L}; nanosleep(&t, 0);
    atomic_store(&stop, 1);
    for (int i = 0; i < nprod; i++) pthread_join(p[i], 0);
    /* final drain: nothing may stay behind */
    const long long d0 = now_ms();
    while (consumed < produced && now_ms() - d0 < 3000) { struct timespec s = {0, 5000000}; nanosleep(&s, 0); }
    const long left = produced - consumed;
    for (int i = 0; i < ncons; i++) pthread_join(c[i], 0);
    printf("mode=%d produced=%ld consumed=%ld left=%ld lost_timeouts=%ld wakes_sent=%ld skipped=%ld noop_calls=%ld\n",
           mode, (long)produced, (long)consumed, left, (long)lost, (long)sent, (long)skipped, (long)noops);
    const int bad = left != 0 || lost != 0;
    if (mode == 2) { printf("negative control: %s\n", bad ? "detected (expected)" : "NOT detected (test is blind)"); return bad ? 0 : 1; }
    printf("%s\n", bad ? "FAIL" : "PASS");
    return bad;
}
