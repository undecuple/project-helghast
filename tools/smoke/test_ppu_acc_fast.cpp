// Host test for KZ3 patch 2236 part C: the lifted code's inline guest accessors (ppu_lifter.py HEADER_PREAMBLE,
// written to ppu_recomp.h by test_ppu_acc_fast.sh) after they became always_inline with cold out-of-line stubs, and
// the raw stores' inline SPU reservation bitmap test. A fake 1 MB guest memory, the runtime's out-of-line vm_read* /
// vm_write* / ppu_st_coh replaced by trackers, a bitmap with chosen 128-byte lines reserved.
//   - every store width (vm_write8..64, VM_RAW_ST 16/32/64, vm_raw_st16) to a reserved line reaches its tracker with
//     the exact address and value and leaves guest memory untouched;
//   - the same stores to a free line land in memory (big-endian / raw bytes) and reach no tracker;
//   - with g_barrier_sync_watch or g_null_sweep_hi set every vm_write*_mm is slow; with vm_inline_ok = 0 every load
//     and store is slow; out-of-range addresses and the gcm poll word are slow loads;
//   - the [ppu-acc] counters count exactly the slow accesses (single thread) while ppu_cost_on is set, and nothing
//     while it is clear (KZ3_PPU_COST_LOG off: no shared write on the slow paths); spu_coh_is_reserved is never
//     called any more.
// Built twice by test_ppu_acc_fast.sh: with -DKZ3_PPU_ACC_FAST=1 (the patch-2236 arm) and without (the default arm,
// the accessors of before the patch: the same memory and tracker results through spu_coh_is_reserved, no counter
// ever moves). Every check runs twice per build, with ppu_cost_on = 0 and then 1.
// Exit 0 = pass, 1 = a failed check.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ppu_recomp.h"

alignas(64) static uint8_t g_mem[0x100000 + 64];
static unsigned char g_bits[(0x100000 >> 7) / 8];
extern "C" {
uint8_t* vm_base = g_mem;
int vm_inline_ok = 1, vm_inline_st_ok = 1;
uint32_t ppu_vm_size = 0x100000, ppu_hle_inject_base = 0x80000;   // poll word = 0x82008
uint32_t g_barrier_sync_watch = 0, g_null_sweep_hi = 0;
const unsigned char* g_spu_coh_bits = nullptr;
unsigned char g_ppu_vm_page[65536];
unsigned long long ppu_acc_slow_ld = 0, ppu_acc_slow_st = 0, ppu_acc_coh_st = 0;
int ppu_cost_on = 0;
}
#if defined(KZ3_PPU_ACC_FAST) && KZ3_PPU_ACC_FAST
static const int k_fast = 1;
#else
static const int k_fast = 0;
#endif
// the counter step one slow access must add: only the fast arm counts, and only while ppu_cost_on is set
static uint64_t step(void) { return (uint64_t)(k_fast && ppu_cost_on); }
// trackers: what reached the out-of-line paths
static int n_ld, n_st, n_coh, n_isres;
static uint64_t last_a, last_v; static int last_w;
static uint8_t coh_bytes[16]; static uint32_t coh_ea, coh_n;
extern "C" {
uint8_t  (vm_read8 )(uint64_t a) { n_ld++; last_a = a; last_w = 1; return 0x11; }
uint16_t (vm_read16)(uint64_t a) { n_ld++; last_a = a; last_w = 2; return 0x2222; }
uint32_t (vm_read32)(uint64_t a) { n_ld++; last_a = a; last_w = 4; return 0x33333333u; }
uint64_t (vm_read64)(uint64_t a) { n_ld++; last_a = a; last_w = 8; return 0x4444444444444444ull; }
void (vm_write8 )(uint64_t a, uint8_t  v) { n_st++; last_a = a; last_v = v; last_w = 1; }
void (vm_write16)(uint64_t a, uint16_t v) { n_st++; last_a = a; last_v = v; last_w = 2; }
void (vm_write32)(uint64_t a, uint32_t v) { n_st++; last_a = a; last_v = v; last_w = 4; }
void (vm_write64)(uint64_t a, uint64_t v) { n_st++; last_a = a; last_v = v; last_w = 8; }
void ppu_st_coh(uint32_t ea, const void* src, uint32_t n) { n_coh++; coh_ea = ea; coh_n = n; memcpy(coh_bytes, src, n < 16 ? n : 16); }
int spu_coh_is_reserved(uint32_t ea)   // the runtime's answer (spu_coherency.c); the fast arm must no longer call it
{ n_isres++; const unsigned char* b = g_spu_coh_bits; const uint32_t l = ea >> 7; return b ? (b[l >> 3] >> (l & 7)) & 1 : 0; }
}

static int g_fail, g_n;
static void check(const char* what, int ok) { g_n++; if (!ok) { g_fail++; printf("  FAIL %s\n", what); } }
static void reserve(uint32_t ea) { g_bits[(ea >> 7) >> 3] |= (unsigned char)(1u << ((ea >> 7) & 7)); }
static void reset_trackers(void) { n_ld = n_st = n_coh = 0; last_a = last_v = 0; last_w = 0; coh_ea = coh_n = 0; }
static int untouched(uint32_t ea, uint32_t n) { for (uint32_t i = 0; i < n; i++) if (g_mem[ea + i] != 0x5A) return 0; return 1; }
static uint64_t be(uint32_t ea, int w) { uint64_t v = 0; for (int i = 0; i < w; i++) v = v << 8 | g_mem[ea + i]; return v; }

static const uint32_t RES = 0x40080, FREE = 0x40200;   // a reserved line, a free one (inline range 0x10000..0x100000)

static void stores_mm(uint32_t base, int reserved, const char* tag)
{
    char nm[160];
    const ppu_mm m = ppu_mm_take();
    const struct { int w; uint32_t off; uint64_t v; } c[] = {{1, 0x01, 0xA1}, {2, 0x02, 0xB2C3}, {2, 0x05, 0xB4C5}, {4, 0x08, 0xD1D2D3D4u},
                                                            {4, 0x0D, 0xE1E2E3E4u}, {8, 0x10, 0x0102030405060708ull}, {8, 0x1B, 0x1112131415161718ull}};
    for (auto& k : c) {
        memset(g_mem, 0x5A, sizeof g_mem); reset_trackers();
        const uint64_t st0 = ppu_acc_slow_st;
        const uint64_t a = base + k.off;
        switch (k.w) {
        case 1: vm_write8_mm(&m, a, (uint8_t)k.v); break;
        case 2: vm_write16_mm(&m, a, (uint16_t)k.v); break;
        case 4: vm_write32_mm(&m, a, (uint32_t)k.v); break;
        default: vm_write64_mm(&m, a, k.v); break;
        }
        snprintf(nm, sizeof nm, "vm_write%d_mm %s +0x%X", 8 * k.w, tag, k.off);
        if (reserved) {
            check(nm, n_st == 1 && last_a == a && last_v == k.v && last_w == k.w && untouched(base, 128) && ppu_acc_slow_st == st0 + step());
        } else {
            check(nm, n_st == 0 && be((uint32_t)a, k.w) == k.v && ppu_acc_slow_st == st0);
        }
    }
}

template <typename T> static void raw_one(uint32_t a, T v, int reserved, const char* tag)
{
    char nm[160];
    memset(g_mem, 0x5A, sizeof g_mem); reset_trackers();
    const uint64_t c0 = ppu_acc_coh_st;
    VM_RAW_ST(T, a, v);
    snprintf(nm, sizeof nm, "VM_RAW_ST %zu %s @0x%X", 8 * sizeof(T), tag, a);
    if (reserved) check(nm, n_coh == 1 && coh_ea == a && coh_n == sizeof(T) && !memcmp(coh_bytes, &v, sizeof(T)) && untouched(a & ~127u, 128) && ppu_acc_coh_st == c0 + step());
    else check(nm, n_coh == 0 && !memcmp(g_mem + a, &v, sizeof(T)) && ppu_acc_coh_st == c0);
}
static void raw_stores(uint32_t base, int reserved, const char* tag)
{
    raw_one<uint16_t>(base + 0x22, 0xBEEF, reserved, tag);
    raw_one<uint32_t>(base + 0x24, 0xCAFEF00Du, reserved, tag);
    raw_one<uint32_t>(base + 0x29, 0x01234567u, reserved, tag);   // unaligned
    raw_one<uint64_t>(base + 0x30, 0x8877665544332211ull, reserved, tag);
    uint8_t q[16]; for (int i = 0; i < 16; i++) q[i] = (uint8_t)(0xC0 + i);
    memset(g_mem, 0x5A, sizeof g_mem); reset_trackers();
    const uint64_t c0 = ppu_acc_coh_st;
    vm_raw_st16(base + 0x40, q);
    char nm[160]; snprintf(nm, sizeof nm, "vm_raw_st16 %s", tag);
    if (reserved) check(nm, n_coh == 1 && coh_ea == base + 0x40 && coh_n == 16 && !memcmp(coh_bytes, q, 16) && untouched(base, 128) && ppu_acc_coh_st == c0 + step());
    else check(nm, n_coh == 0 && !memcmp(g_mem + base + 0x40, q, 16) && ppu_acc_coh_st == c0);
}

static void all_stores_slow(const char* why)
{
    const ppu_mm m = ppu_mm_take();
    memset(g_mem, 0x5A, sizeof g_mem); reset_trackers();
    vm_write8_mm(&m, FREE, 1); vm_write16_mm(&m, FREE + 2, 2); vm_write32_mm(&m, FREE + 4, 3); vm_write64_mm(&m, FREE + 8, 4);
    char nm[160]; snprintf(nm, sizeof nm, "every store slow with %s", why);
    check(nm, n_st == 4 && untouched(FREE, 16));
}

static void run_all(void)
{
    g_spu_coh_bits = g_bits;
    reserve(RES);
    // stores: reserved line -> trackers, free line -> memory
    stores_mm(RES, 1, "reserved"); stores_mm(FREE, 0, "free");
    raw_stores(RES, 1, "reserved"); raw_stores(FREE, 0, "free");
    // before the first reservation (bitmap NULL) a "reserved" line is a free one
    g_spu_coh_bits = nullptr;
    raw_stores(RES, 0, "no bitmap"); stores_mm(RES, 0, "no bitmap");
    g_spu_coh_bits = g_bits;
    // armed diagnostics: every store slow
    g_barrier_sync_watch = 0x1234; all_stores_slow("g_barrier_sync_watch"); g_barrier_sync_watch = 0;
    g_null_sweep_hi = 0x1000; all_stores_slow("g_null_sweep_hi"); g_null_sweep_hi = 0;
    vm_inline_st_ok = 0; all_stores_slow("vm_inline_st_ok=0"); vm_inline_st_ok = 1;
    // loads: inline from memory, slow out of range / poll word / vm_inline_ok=0
    {
        memset(g_mem, 0x5A, sizeof g_mem);
        for (int i = 0; i < 16; i++) g_mem[FREE + i] = (uint8_t)(0x10 + i);
        memcpy(g_mem + RES, g_mem + FREE, 16);
        ppu_mm m = ppu_mm_take(); reset_trackers();
        const uint64_t l0 = ppu_acc_slow_ld;
        int ok = vm_read8_mm(&m, FREE) == 0x10 && vm_read16_mm(&m, FREE + 1) == 0x1112 && vm_read32_mm(&m, FREE + 4) == 0x14151617u &&
                 vm_read64_mm(&m, FREE + 8) == 0x18191A1B1C1D1E1Full && vm_read32_mm(&m, RES + 4) == 0x14151617u;   // loads ignore the bitmap
        check("inline loads (free and reserved lines)", ok && n_ld == 0 && ppu_acc_slow_ld == l0);
        ok = vm_read32_mm(&m, 0x82008) == 0x33333333u && last_a == 0x82008 && vm_read8_mm(&m, 0x8000) == 0x11 && last_a == 0x8000 &&
             vm_read64_mm(&m, 0xFFFFC) == 0x4444444444444444ull && vm_read16_mm(&m, 0xE0000000u) == 0x2222;
        check("slow loads: poll word, null page, end of mapping, raw SPU window", ok && n_ld == 4 && ppu_acc_slow_ld == l0 + 4 * step());
        vm_inline_ok = 0; m = ppu_mm_take(); reset_trackers();
        (void)vm_read8_mm(&m, FREE); (void)vm_read16_mm(&m, FREE); (void)vm_read32_mm(&m, FREE); (void)vm_read64_mm(&m, FREE);
        check("every load slow with vm_inline_ok=0", n_ld == 4);
        all_stores_slow("vm_inline_ok=0");
        vm_inline_ok = 1;
    }
}

int main(void)
{
    ppu_cost_on = 0;
    run_all();
    check("no counter moves with ppu_cost_on = 0 (KZ3_PPU_COST_LOG off)", ppu_acc_slow_ld == 0 && ppu_acc_slow_st == 0 && ppu_acc_coh_st == 0);
    ppu_cost_on = 1;
    run_all();
    if (k_fast) {
        check("spu_coh_is_reserved no longer called", n_isres == 0);
        check("counters moved with ppu_cost_on = 1", ppu_acc_slow_ld && ppu_acc_slow_st && ppu_acc_coh_st);
    } else {
        check("default arm: raw stores still ask spu_coh_is_reserved", n_isres > 0);
        check("default arm: no counter ever moves", ppu_acc_slow_ld == 0 && ppu_acc_slow_st == 0 && ppu_acc_coh_st == 0);
    }
    printf("[test_ppu_acc_fast] %s arm: %d/%d checks passed (slow_ld=%llu slow_st=%llu coh_st=%llu)\n", k_fast ? "KZ3_PPU_ACC_FAST=1" : "default", g_n - g_fail, g_n,
           ppu_acc_slow_ld, ppu_acc_slow_st, ppu_acc_coh_st);
    return g_fail ? 1 : 0;
}
