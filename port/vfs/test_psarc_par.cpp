// Host test + microbench for port/vfs/kz3_psarc_par.{h,cpp} (RE-08). Synthetic data from test_psarc_par_gen.py, no game data.
//   test_psarc_par DIR            byte-identical serial vs parallel for every case, error paths, worker-count parsing
//   test_psarc_par DIR --bench    throughput serial vs 2/4/8 workers on the "bench" case
#include <chrono>
#include <thread>
#include <string>
#include <vector>
#include <stdio.h>
#include <string.h>
#define STB_IMAGE_IMPLEMENTATION
#include "../../third_party/ps3recomp/libs/codec/stb_image.h"
#include "kz3_psarc_par.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("[FAIL] "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static int inflate_fn(char* o, int ol, const char* i, int il) { return stbi_zlib_decode_buffer(o, ol, i, il); }
static std::vector<uint8_t> slurp(const std::string& p)
{
    std::vector<uint8_t> v; FILE* f = fopen(p.c_str(), "rb"); if (!f) return v;
    uint8_t b[65536]; size_t n; while ((n = fread(b, 1, sizeof b, f)) > 0) v.insert(v.end(), b, b + n);
    fclose(f); return v;
}
struct Case { std::string name; uint32_t first; uint64_t size, off; };
static const uint32_t BS = 65536;

// The serial walk of port/kz3/psarc_vfs.cpp read_entry, verbatim in behaviour.
static bool serial(kz3_sf* f, const std::vector<uint32_t>& blocks, const Case& c, std::vector<uint8_t>& out)
{
    out.clear(); out.reserve((size_t)c.size);
    if (kz3_sf_seek(f, (int64_t)c.off) != 0) return false;
    std::vector<uint8_t> in(BS), blk(BS);
    uint32_t b = c.first;
    while (out.size() < c.size) {
        if (b >= blocks.size()) return false;
        uint32_t cs = blocks[b] ? blocks[b] : BS;
        uint64_t want = c.size - out.size(); if (want > BS) want = BS;
        if (cs > in.size()) in.resize(cs);
        if (kz3_sf_read(f, in.data(), cs) != cs) return false;
        if (cs == want) out.insert(out.end(), in.begin(), in.begin() + cs);
        else {
            int n = stbi_zlib_decode_buffer((char*)blk.data(), (int)want, (const char*)in.data(), (int)cs);
            if (n < 0) out.insert(out.end(), in.begin(), in.begin() + cs);
            else out.insert(out.end(), blk.begin(), blk.begin() + n);
        }
        b++;
    }
    out.resize((size_t)c.size);
    return true;
}
// The caller side of the switch, as in psarc_vfs.cpp read_entry.
static bool par(kz3_sf* f, const std::vector<uint32_t>& blocks, const Case& c, int w, std::vector<uint8_t>& out, int* rc = nullptr)
{
    out.assign((size_t)c.size, 0xA5);   // poisoned: an untouched byte would show
    int r = kz3_psarc_par_read(f, c.off, blocks.data(), blocks.size(), c.first, BS, c.size, inflate_fn, w, out.data());
    if (rc) *rc = r;
    if (r == KZ3_PSARC_PAR_OK) return true;
    if (r == KZ3_PSARC_PAR_ERROR) return false;
    return serial(f, blocks, c, out);
}

int main(int argc, char** argv)
{
    if (argc < 2) return 2;
    const std::string d = argv[1];
    const bool bench = argc > 2 && !strcmp(argv[2], "--bench");
    std::vector<uint8_t> tb = slurp(d + "/blocks.u32");
    std::vector<uint32_t> blocks(tb.size() / 4);
    memcpy(blocks.data(), tb.data(), tb.size());
    std::vector<Case> cases;
    { FILE* f = fopen((d + "/cases.tsv").c_str(), "r"); char nm[256], ex[16]; unsigned fb; unsigned long long sz, off;
      while (f && fscanf(f, "%255s %u %llu %llu %15s", nm, &fb, &sz, &off, ex) == 5) cases.push_back({nm, fb, sz, off});
      if (f) fclose(f); }
    kz3_sf* f = kz3_sf_open((d + "/arc.bin").c_str());
    if (!f || cases.empty()) { printf("[FAIL] no data\n"); return 1; }

    if (bench) {
        const Case* bc = nullptr; for (auto& c : cases) if (c.name == "bench") bc = &c;
        if (!bc) { printf("no bench case\n"); return 1; }
        std::vector<uint8_t> o;
        printf("bench: %llu MB entry, %u blocks, host threads %u\n", (unsigned long long)(bc->size >> 20), (unsigned)((bc->size + BS - 1) / BS), std::thread::hardware_concurrency());
        for (int w : {1, 2, 3, 4, 6, 8}) {
            double best = 1e9;
            for (int rep = 0; rep < 3; rep++) {
                auto t0 = std::chrono::steady_clock::now();
                bool ok = w == 1 ? serial(f, blocks, *bc, o) : par(f, blocks, *bc, w, o);
                double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                if (!ok) { printf("failed\n"); return 1; }
                if (ms < best) best = ms;
            }
            printf("workers %d: %.0f ms  %.0f MB/s of output\n", w, best, (bc->size / 1048576.0) / (best / 1000.0));
        }
        return 0;
    }

    // worker-count parsing
    CHECK(kz3_psarc_par_workers_for(nullptr, 20) == 4, "unset = default on (auto)");
    CHECK(kz3_psarc_par_workers_for("", 20) == 4, "empty = default on (auto)");
    CHECK(kz3_psarc_par_workers_for("0", 20) == 0, "0");
    CHECK(kz3_psarc_par_workers_for("1", 20) == 4, "auto on 20 cores");
    CHECK(kz3_psarc_par_workers_for("1", 4) == 2, "auto on 4 cores");
    CHECK(kz3_psarc_par_workers_for("1", 6) == 4, "auto on 6 cores");
    CHECK(kz3_psarc_par_workers_for("1", 2) == 2, "auto floor 2");
    CHECK(kz3_psarc_par_workers_for("3", 20) == 3, "explicit 3");
    CHECK(kz3_psarc_par_workers_for("99", 20) == 16, "cap 16");
    CHECK(kz3_psarc_par_workers_for("yes", 20) == 4, "non-number = auto");

    for (auto& c : cases) {
        std::vector<uint8_t> want = slurp(d + "/" + c.name + ".raw"), s;
        bool sok = serial(f, blocks, c, s);
        for (int w : {2, 3, 4, 8, 16}) {
            std::vector<uint8_t> p; int rc = -9;
            bool pok = par(f, blocks, c, w, p, &rc);
            CHECK(pok == sok && p == s, "%s: parallel (%d workers) differs from serial (rc %d)", c.name.c_str(), w, rc);
        }
        const bool anomalous = c.name == "corrupt_block" || c.name == "short_inflate";
        if (!anomalous) CHECK(sok && s == want, "%s: serial != expected raw", c.name.c_str());
        // the clean cases must really have taken the parallel path (not silently fallen back)
        if (!anomalous && c.size > BS) { std::vector<uint8_t> p; int rc = -9; par(f, blocks, c, 4, p, &rc); CHECK(rc == KZ3_PSARC_PAR_OK, "%s: rc %d, expected the parallel path", c.name.c_str(), rc); }
        if (anomalous) { std::vector<uint8_t> p; int rc = -9; par(f, blocks, c, 4, p, &rc); CHECK(rc == KZ3_PSARC_PAR_FALLBACK, "%s: rc %d, expected the fallback", c.name.c_str(), rc); }
        printf("[%s] %s: %llu bytes, serial ok=%d\n", fails ? "..." : "ok", c.name.c_str(), (unsigned long long)c.size, sok);
    }

    // error paths: both sides must fail the same way
    {
        Case c = cases[2];                                   // ragged
        std::vector<uint32_t> shortt(blocks.begin(), blocks.begin() + c.first + 3);   // table ends inside the entry
        std::vector<uint8_t> s, p; int rc = 0;
        CHECK(!serial(f, shortt, c, s), "serial must fail on a short table");
        CHECK(!par(f, shortt, c, 4, p, &rc) && rc == KZ3_PSARC_PAR_ERROR, "parallel: short table rc %d", rc);
        Case past = c; past.off = 1ull << 40;                // seek past the file end: reads come back short
        CHECK(!serial(f, blocks, past, s), "serial must fail on reads past the end");
        CHECK(!par(f, blocks, past, 4, p, &rc) && rc == KZ3_PSARC_PAR_ERROR, "parallel: read past end rc %d", rc);
        Case trunc = cases.back(); trunc.size += 20 * (uint64_t)BS;   // asks for more blocks than the file holds
        std::vector<uint32_t> tab2 = blocks; tab2.resize(trunc.first + 40, 1000);
        bool a = serial(f, tab2, trunc, s), b = par(f, tab2, trunc, 4, p, &rc);
        CHECK(a == b && !a, "truncated archive: serial %d parallel %d", a, b);
        std::vector<uint32_t> big = blocks; big[c.first + 2] = BS + 4096;        // stored size above block_size: serial walk kept
        CHECK(par(f, big, c, 4, p, &rc) == serial(f, big, c, s) && p == s && rc == KZ3_PSARC_PAR_FALLBACK, "csize > block_size");
        // workers < 2 and a one-block entry never touch the file
        CHECK(kz3_psarc_par_read(nullptr, 0, blocks.data(), blocks.size(), 0, BS, 3 * BS, inflate_fn, 1, nullptr) == KZ3_PSARC_PAR_FALLBACK, "1 worker");
        CHECK(kz3_psarc_par_read(nullptr, 0, blocks.data(), blocks.size(), 0, BS, 100, inflate_fn, 4, nullptr) == KZ3_PSARC_PAR_FALLBACK, "1 block");
    }
    // repeated runs with the pool racing against itself (TSan food): identical bytes every time
    {
        const Case& c = cases[3]; std::vector<uint8_t> s, p; serial(f, blocks, c, s);
        for (int i = 0; i < 200; i++) { par(f, blocks, c, 1 + i % 8 + 1, p); if (p != s) { CHECK(false, "stress %d differs", i); break; } }
    }
    kz3_sf_close(f);
    printf(fails ? "test_psarc_par: %d FAILED\n" : "test_psarc_par: all passed\n", fails);
    return fails != 0;
}
