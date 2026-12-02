/* See kz3_psarc_par.h. Plain C++17 threads; the only shared mutable state of a call is the batch descriptor below. */
#include "kz3_psarc_par.h"
#include <stdlib.h>
#include <string.h>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

extern "C" int kz3_psarc_par_workers_for(const char* env, int cores)
{
    if (!env || !*env) env = "1";                                   /* default on: unset or empty = auto */
    if (!strcmp(env, "0")) return 0;                                /* KZ3_PSARC_PAR=0 turns it off */
    int n = atoi(env);
    if (n < 0) n = 0;
    if (n == 1 || (n == 0 && strcmp(env, "0") != 0)) {            /* "1" or any non-number: auto */
        int w = cores - 2;
        if (w > 4) w = 4;
        return w < 2 ? 2 : w;
    }
    return n > 16 ? 16 : n;
}

extern "C" int kz3_psarc_par_workers(void)
{
    static int w = -1;
    if (w < 0) {
        unsigned c = std::thread::hardware_concurrency();
        w = kz3_psarc_par_workers_for(getenv("KZ3_PSARC_PAR"), c ? (int)c : 2);
    }
    return w;
}

namespace {

struct Batch {
    const uint8_t* in = nullptr;          /* the batch's stored bytes */
    const uint32_t* csz = nullptr;        /* per block stored size */
    const uint64_t* in_off = nullptr;     /* per block offset into `in` */
    uint32_t first = 0, n = 0;            /* index of its first block in the entry, count */
};

struct Pool {
    uint32_t block_size; uint64_t size; kz3_inflate_fn inflate; uint8_t* out;
    std::mutex m;
    std::condition_variable cv_work, cv_done;
    Batch b;
    uint64_t gen = 0;                     /* bumped for every published batch */
    uint32_t next = 0, pending = 0;
    bool stop = false;
    std::atomic<bool> anomaly{false};

    void work()
    {
        uint64_t seen = 0;
        for (;;) {
            std::unique_lock<std::mutex> lk(m);
            cv_work.wait(lk, [&] { return stop || gen != seen; });
            if (stop) return;
            seen = gen;
            for (;;) {
                if (next >= b.n) break;
                const uint32_t k = next++;
                const Batch cur = b;
                lk.unlock();
                if (!anomaly.load(std::memory_order_relaxed)) decode(cur, k);
                lk.lock();
                if (--pending == 0) cv_done.notify_all();
            }
        }
    }
    void decode(const Batch& c, uint32_t k)
    {
        const uint32_t idx = c.first + k;
        const uint64_t pos = (uint64_t)idx * block_size;
        uint64_t want = size - pos;
        if (want > block_size) want = block_size;
        const uint32_t cs = c.csz[k];
        const uint8_t* src = c.in + c.in_off[k];
        if (cs == want) { memcpy(out + pos, src, cs); return; }                 /* stored */
        const int n = inflate((char*)out + pos, (int)want, (const char*)src, (int)cs);
        if (n != (int)want) anomaly.store(true, std::memory_order_relaxed);   /* failure or short block: serial semantics */
    }
    void wait_idle()
    {
        std::unique_lock<std::mutex> lk(m);
        cv_done.wait(lk, [&] { return pending == 0; });
    }
    void publish(const Batch& nb)
    {
        std::lock_guard<std::mutex> lk(m);
        b = nb; next = 0; pending = nb.n; gen++;
        cv_work.notify_all();
    }
};

}  // namespace

extern "C" int kz3_psarc_par_read(void* sf, uint64_t offset, const uint32_t* blocks, size_t nblocks, uint32_t first_block,
                                  uint32_t block_size, uint64_t size, kz3_inflate_fn inflate, int workers, uint8_t* out)
{
    kz3_sf* f = (kz3_sf*)sf;
    if (workers < 2 || block_size == 0 || size == 0) return KZ3_PSARC_PAR_FALLBACK;
    const uint64_t nblk64 = (size + block_size - 1) / block_size;
    if (nblk64 < 2 || nblk64 > 0xFFFFFFF0u) return KZ3_PSARC_PAR_FALLBACK;
    const uint32_t nblk = (uint32_t)nblk64;
    if ((uint64_t)first_block + nblk > nblocks) return KZ3_PSARC_PAR_ERROR;       /* serial: b >= blocks.size() fails */
    std::vector<uint32_t> csz(nblk);
    for (uint32_t i = 0; i < nblk; i++) {
        csz[i] = blocks[first_block + i] ? blocks[first_block + i] : block_size;
        if (csz[i] > block_size) return KZ3_PSARC_PAR_FALLBACK;                   /* serial resizes its buffer: keep its walk */
    }
    if (kz3_sf_seek(f, (int64_t)offset) != 0) return KZ3_PSARC_PAR_ERROR;
    if ((int)nblk < workers) workers = (int)nblk;

    Pool p;
    p.block_size = block_size; p.size = size; p.inflate = inflate; p.out = out;
    std::vector<std::thread> th;
    for (int i = 0; i < workers; i++) th.emplace_back([&p] { p.work(); });

    /* Batches of up to ~8 MiB stored: the caller reads batch k+1 while the workers inflate batch k. */
    const size_t kBatchBytes = (size_t)8 << 20;
    std::vector<uint8_t> buf[2];
    std::vector<uint64_t> offs[2];
    int rc = KZ3_PSARC_PAR_OK;
    uint32_t i = 0;
    int cur = 0;
    while (i < nblk) {
        uint32_t j = i;
        size_t bytes = 0;
        while (j < nblk && (j == i || bytes + csz[j] <= kBatchBytes)) { bytes += csz[j]; j++; }
        cur ^= 1;                                                                /* batch k-2 used this buffer; it was drained below */
        buf[cur].resize(bytes);
        offs[cur].resize(j - i);
        size_t o = 0;
        for (uint32_t k = i; k < j; k++) { offs[cur][k - i] = o; o += csz[k]; }
        if (kz3_sf_read(f, buf[cur].data(), bytes) != bytes) { rc = KZ3_PSARC_PAR_ERROR; break; }   /* overlaps batch k-1's inflate */
        p.wait_idle();                                                           /* batch k-1 done before k is published */
        Batch nb; nb.in = buf[cur].data(); nb.csz = csz.data() + i; nb.in_off = offs[cur].data(); nb.first = i; nb.n = j - i;
        p.publish(nb);
        i = j;
    }
    p.wait_idle();
    { std::lock_guard<std::mutex> lk(p.m); p.stop = true; p.cv_work.notify_all(); }
    for (auto& t : th) t.join();
    if (rc != KZ3_PSARC_PAR_OK) return rc;
    return p.anomaly.load() ? KZ3_PSARC_PAR_FALLBACK : KZ3_PSARC_PAR_OK;
}
