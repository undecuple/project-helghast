/* Host test for KZ3 patch 2219 (KZ3_TEX_GEN_SKIP): see test_tex_gen_skip.sh.
 *
 * Compiles the patch's own code, extracted by the .sh from the patched tree:
 *  - rsx_tex_gen.h (the walker's decision, the page bitmap, the flip carry);
 *  - tgs_gate.inc: vm_mm_st_ok of tools/ppu_lifter.py (the lifted inline store gate);
 *  - ppu.inc: from runtime/ppu/ppu_loader.cpp the 2082 VM_STORE_NOTE gate, ppu_cas_note (stwcx/stdcx) and
 *    ppu_store_note_pages (NOTE / NOTE_ST arming, modes 0/1/2);
 *  - gcm.inc: from libs/video/cellGcmSys.c the 2219 IO note (gcm_tgs_note_io), populate_offset_table,
 *    clear_offset_table and cellGcm_ppu_note_io_span (2083 arming + the 2219 arm mark), on the real offset tables.
 * Modelled around them, one thread: guest memory (the RSX local window at EA 0xC0000000 = location 0, main memory at
 * EA 0x20000000 IO-mapped as location 1 in 1 MB pages), gcm_note_pages_ea (the 2033 EA -> location rule), the SPU
 * DMA PUT (2033 note BEFORE the copy, as spu_dma.h does, then the 2219 after-copy note), the SPU lock-line commit
 * (store, then g_spu_line_write_hook), the walker (one bind per texture per frame between the writes, the decision
 * from rsx_tgs_decide, ld_tex_hash_note's bookkeeping, ld_td_flip's carry). Race interleavings: a walker flip and
 * binds inside a PUT (between its 2033 note and its copy) and inside an IO map's note; scenario (r) puts the arming of
 * a location-1 page between a lifted store's page test and its store.
 * The oracle is the bytes: a skip must never keep a texture whose bytes differ from its cached hash ("stale"), and in
 * verify mode a clean-bitmap hash must never differ ("vmiss"). Exit 0 = PASS. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "rsx_tex_gen.h"

typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;

/* ---- the lifted code's environment for tgs_gate.inc ---- */
typedef struct ppu_mm { uint8_t* vb; int64_t ld_span, st_span; uint32_t poll; } ppu_mm;
uint32_t g_barrier_sync_watch, g_null_sweep_hi;
const unsigned char* g_spu_coh_bits;
unsigned char g_ppu_vm_page[65536];
#ifndef PPU_ACC_INL   /* patch 2236: the lifter preamble defines it above the extracted block (default arm) */
#define PPU_ACC_INL static inline
#endif
#include "tgs_gate.inc"

/* the pre-2219 gate, for the timing comparison only */
static inline int vm_mm_st_ok_old(const ppu_mm* m, uint32_t ea, uint32_t n)
{
    if (!__builtin_expect(vm_mm_in(m->st_span, ea, n), 1) ||
        __builtin_expect((g_barrier_sync_watch | g_null_sweep_hi) != 0, 0))
        return 0;
    const unsigned char* bits = g_spu_coh_bits;
    if (bits) { const uint32_t line = ea >> 7; if ((bits[line >> 3] >> (line & 7)) & 1u) return 0; }
    return 1;
}

/* ---- guest memory ---- */
#define LOCAL_EA 0xC0000000u
#define LOCAL_SZ 0x00400000u   /* 4 MB of the local window */
#define MAIN_EA  0x20000000u
#define MAIN_SZ  0x00800000u   /* 8 MB: 4 mapped 1 MB pages + room to remap into */
#define IO_PAGES 4u            /* location 1: io 0..4 MB, 1 MB pages */
static uint8_t g_local[LOCAL_SZ], g_main[MAIN_SZ];
static ppu_mm g_mm;

/* ---- the renderer's page bitmaps (ld_td_mark / ld_td_flip) ---- */
#define TD_WORDS 2048u
static uint32_t g_td[2][TD_WORDS], g_td_prev[2][TD_WORDS];
void rsx_live_draw_note_guest_write_pages(u32 location, u32 offset, u32 size)
{
    if (location < 2u) rsx_tgs_td_mark(g_td[location], offset, size);
}

/* ---- ppu_loader.cpp (ppu.inc): ppu_store_note -> gcm_ppu_note_pages_ea -> gcm_note_pages_ea ---- */
static unsigned long long g_ppu_notes;
static void note_ea(uint32_t ea, uint32_t size);
void ppu_store_note(uint32_t ea, uint32_t size) { g_ppu_notes++; note_ea(ea, size); }
#include "ppu.inc"

/* ---- cellGcmSys.c (gcm.inc) ---- */
static u16 s_io_address_table[65536];
static u16 s_ea_address_table[65536];
static void gcm_mirror_offset_entry(u32 ea_page, u32 io_page) { (void)ea_page; (void)io_page; }
#include "gcm.inc"

static uint8_t* ea_host(uint32_t ea)
{
    if (ea - LOCAL_EA < LOCAL_SZ) return g_local + (ea - LOCAL_EA);
    if (ea - MAIN_EA < MAIN_SZ) return g_main + (ea - MAIN_EA);
    fprintf(stderr, "bad ea 0x%08X\n", ea); exit(2);
}
static uint8_t* loc_host(uint32_t loc, uint32_t off)   /* NULL: location-1 offset not mapped (unreadable) */
{
    if (loc == 0) return g_local + off;
    const u16 e = s_ea_address_table[off >> 20];
    return e == 0xFFFF ? NULL : ea_host(((u32)e << 20) | (off & 0xFFFFFu));
}
/* gcm_note_pages_ea (2033): EA -> location 0 offset, or location 1 through the IO table */
static void note_ea(uint32_t ea, uint32_t size)
{
    if (ea - LOCAL_EA < LOCAL_SZ) { rsx_tgs_td_mark(g_td[0], ea - LOCAL_EA, size); return; }
    uint64_t a = ea; const uint64_t end = (uint64_t)ea + size;
    while (a < end) {
        const uint64_t next = (a | 0xFFFFFull) + 1u;
        const uint32_t n = (uint32_t)((next < end ? next : end) - a);
        const u16 io = s_io_address_table[a >> 20];
        if (io != 0xFFFF) rsx_tgs_td_mark(g_td[1], ((u32)io << 20) | ((uint32_t)a & 0xFFFFFu), n);
        a = next;
    }
}
/* ld_tgs_io_fresh */
static int io_fresh(uint32_t off, uint32_t span) { return !cellGcm_ppu_note_io_span(off, span); }

/* ---- the writers ---- */
static uint32_t rng_s = 12345u;
static uint32_t rnd(void) { rng_s ^= rng_s << 13; rng_s ^= rng_s >> 17; rng_s ^= rng_s << 5; return rng_s; }
static void fill(uint8_t* p, uint32_t n) { for (uint32_t i = 0; i < n; i++) p[i] = (uint8_t)rnd(); }

/* ---- the texture cache ---- */
static uint64_t hash_bytes(const uint8_t* p, uint32_t n)
{
    uint64_t h = 1469598103934665603ull;
    for (uint32_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
typedef struct { uint32_t loc, off, span, written, dyn, quiet; uint64_t hash; } tex_t;
#define NTEX 48
static tex_t g_tex[NTEX];
static struct { unsigned long long binds, skips, hashes, changed, wr_unchanged, stale, vmiss, verify, pin, iofresh,
                races; } st;
static int g_mode = RSX_TGS_ON;

static uint64_t tex_hash(const tex_t* t)   /* 0 = unreadable (the IO entry is unmapped) */
{
    const uint8_t* p = loc_host(t->loc, t->off);
    return p ? hash_bytes(p, t->span) : 0;
}

static void bind(int mode, tex_t* t)
{
    st.binds++;
    const int d = rsx_tgs_decide(mode, t->loc, g_td[t->loc], t->off, t->span, t->quiet, RSX_TGS_PIN_QUIET, &t->written,
                                 &t->dyn, io_fresh);
    const uint64_t now = tex_hash(t);
    if (d == RSX_TGS_D_SKIP) {
        st.skips++;
        if (now != t->hash) st.stale++;   /* the skip kept a texture whose bytes changed */
        return;
    }
    if (d == RSX_TGS_D_PIN) st.pin++;
    if (d == RSX_TGS_D_IOFRESH) st.iofresh++;
    if (d == RSX_TGS_D_VERIFY) st.verify++;
    st.hashes++;
    const int changed = now != t->hash;   /* ld_tex_hash_note: `written` is cleared even when unreadable */
    if (changed) {
        st.changed++;
        if (!t->written) {
            t->dyn |= 2u;
            if (d == RSX_TGS_D_VERIFY) st.vmiss++;
        }
        t->quiet = 0;
    } else {
        if (t->quiet < 0xFFFFu) t->quiet++;
        if (t->written) st.wr_unchanged++;
    }
    t->written = 0;
    t->hash = now;
}
static void flip(void)   /* ld_td_flip */
{
    for (int l = 0; l < 2; l++) { memcpy(g_td_prev[l], g_td[l], sizeof g_td[l]); memset(g_td[l], 0, sizeof g_td[l]); }
    for (int i = 0; i < NTEX; i++) rsx_tgs_flip_carry(g_td_prev[g_tex[i].loc], g_tex[i].off, g_tex[i].span, &g_tex[i].written);
}
/* the walker thread running while a writer is half done: a flip, then a bind of every texture */
static int g_race = 0;
static void walker_race(void)
{
    st.races++;
    flip();
    for (int i = 0; i < NTEX; i++) bind(g_mode, &g_tex[i]);
}

/* SPU DMA PUT as spu_dma.h does it: the 2033 hook before the copy, the copy, the 2219 after-copy hook */
static int g_put_after = 1;   /* 0 = the PUT path without the 2219 after-copy note (a control in main) */
static void w_spu_put(uint32_t ea, uint32_t n)
{
    note_ea(ea, n);                                 /* g_spu_guest_write_hook (2033), before the copy */
    if (g_race && !(rnd() % 16u)) walker_race();    /* the walker between the note and the copy */
    fill(ea_host(ea), n);
    if (g_put_after) note_ea(ea, n);                /* g_spu_put_after_hook (2219) */
}
static unsigned long long g_inline_fast, g_inline_slow;
static void w_ppu_store64(uint32_t ea)   /* vm_write64_mm: inline fast path or the out-of-line store + VM_STORE_NOTE */
{
    ea &= ~7u;
    if (vm_mm_st_ok(&g_mm, ea, 8)) { fill(ea_host(ea), 8); g_inline_fast++; return; }
    fill(ea_host(ea), 8); VM_STORE_NOTE(ea, 8); g_inline_slow++;
}
static void w_ppu_cas(uint32_t ea, uint32_t n)   /* successful stwcx/stdcx: store, then ppu_cas_note (ppu.inc) */
{
    ea &= ~(n - 1u); fill(ea_host(ea), n); ppu_cas_note(ea, n);
}
static unsigned long long g_llc_notes;
static void w_putllc(uint32_t ea)   /* PUTLLC / PUTLLUC / SDCRZ commit, then g_spu_line_write_hook */
{
    ea &= ~127u; fill(ea_host(ea), 128); note_ea(ea, 128); g_llc_notes++;
}
static void w_raw(uint32_t ea, uint32_t n) { fill(ea_host(ea), n); }   /* an untracked writer (control only) */
/* s_tgs_io_note (gcm.inc's pointer): the renderer's page mark, and under g_race the walker runs right after it */
static void io_note_hook(u32 location, u32 offset, u32 size)
{
    rsx_live_draw_note_guest_write_pages(location, offset, size);
    if (g_race && !(rnd() % 2u)) walker_race();
}
static void w_io_remap(uint32_t io_page, uint32_t new_ea)   /* unmap + map, cellGcmUnmapIoAddress + cellGcmMapEaIoAddress */
{
    const uint32_t old = (u32)s_ea_address_table[io_page] << 20;
    clear_offset_table(old, io_page << 20, 0x100000u);
    populate_offset_table(new_ea, io_page << 20, 0x100000u);
}

static void reset_world(uint32_t seed)
{
    rng_s = seed;
    fill(g_local, LOCAL_SZ); fill(g_main, MAIN_SZ);
    memset(g_ppu_vm_page, 0, sizeof g_ppu_vm_page);
    memset(g_td, 0, sizeof g_td); memset(g_td_prev, 0, sizeof g_td_prev);
    memset(s_io_address_table, 0xFF, sizeof s_io_address_table); memset(s_ea_address_table, 0xFF, sizeof s_ea_address_table);
    s_ppu_note_on = 1;
    s_tgs_io_note = 0;   /* the initial maps happen before the walker caches anything */
    ppu_store_note_pages(LOCAL_EA, LOCAL_SZ, s_tgs_mode ? 2 : 1);   /* cellGcm_ppu_store_note_install */
    for (uint32_t p = 0; p < IO_PAGES; p++) populate_offset_table(MAIN_EA + (p << 20), p << 20, 0x100000u);
    s_tgs_io_note = s_tgs_mode ? io_note_hook : 0;   /* cellGcm_spu_guest_write_hook_install */
    memset(&st, 0, sizeof st);
    g_mm.vb = 0; g_mm.ld_span = g_mm.st_span = (int64_t)(0xE0000000u - 0x10000u); g_mm.poll = 0;
    for (int i = 0; i < NTEX; i++) {
        tex_t* t = &g_tex[i];
        memset(t, 0, sizeof *t);
        t->loc = (uint32_t)(i & 1);
        const uint32_t lim = t->loc ? IO_PAGES << 20 : LOCAL_SZ;
        t->span = 256u + rnd() % 0x30000u;
        t->off = (rnd() % (lim - t->span)) & ~255u;
        if (t->loc && (t->off >> 20) != ((t->off + t->span - 1u) >> 20)) t->off &= ~0xFFFFFu;   /* stay in one IO page */
        t->hash = tex_hash(t);   /* hashed when cached */
    }
}

/* one random write by `api` (0..4), aimed at a texture half the time */
static void random_write(int api, int raw_ok)
{
    uint32_t ea;
    if (rnd() & 1) {
        const tex_t* t = &g_tex[rnd() % NTEX];
        const uint32_t off = t->off + rnd() % t->span;
        ea = t->loc ? (((u32)s_ea_address_table[off >> 20] << 20) | (off & 0xFFFFFu)) : LOCAL_EA + off;
    } else ea = (rnd() & 1) ? LOCAL_EA + rnd() % LOCAL_SZ : MAIN_EA + rnd() % MAIN_SZ;
    const uint32_t lim = (ea - LOCAL_EA < LOCAL_SZ) ? LOCAL_EA + LOCAL_SZ : MAIN_EA + MAIN_SZ;
    switch (api) {
    case 0: { uint32_t n = 16u + (rnd() % 1024u); if (ea + n > lim) ea = lim - n; w_spu_put(ea, n); break; }
    case 1: w_ppu_store64(ea); break;
    case 2: w_ppu_cas(ea, (rnd() & 1) ? 4u : 8u); break;
    case 3: if (ea + 128u > lim) ea = lim - 128u; w_putllc(ea); break;
    case 4: if (!(rnd() % 64u)) {   /* a remap: io page -> a 1 MB page of main memory no IO page maps (the offset
                                     * table maps an EA page to one IO page) */
                const uint32_t p = rnd() % IO_PAGES;
                uint32_t e;
                for (;;) {
                    e = MAIN_EA + ((rnd() % (MAIN_SZ >> 20)) << 20);
                    if (s_io_address_table[e >> 20] == 0xFFFF) break;
                }
                w_io_remap(p, e);
            } else w_ppu_store64(ea);
            break;
    default: if (raw_ok) { uint32_t n = 64u; if (ea + n > lim) ea = lim - n; w_raw(ea, n); } break;
    }
}

/* frames x (binds interleaved with writes); apis = how many API kinds (5 = tracked only, 6 = with the raw writer) */
static void run(int mode, uint32_t seed, int frames, int apis)
{
    g_mode = mode;
    reset_world(seed);
    int order[NTEX];
    for (int f = 0; f < frames; f++) {
        for (int i = 0; i < NTEX; i++) order[i] = i;
        for (int i = NTEX - 1; i > 0; i--) { const int j = (int)(rnd() % (uint32_t)(i + 1)); const int x = order[i]; order[i] = order[j]; order[j] = x; }
        for (int i = 0; i < NTEX; i++) {
            const int nw = (rnd() % 3u) == 0;   /* about one write per three binds */
            for (int k = 0; k < nw; k++) random_write((int)(rnd() % (uint32_t)apis), apis > 5);
            bind(mode, &g_tex[order[i]]);
        }
        for (int k = 0; k < 4; k++) random_write((int)(rnd() % (uint32_t)apis), apis > 5);   /* after the last bind */
        flip();
    }
}

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { g_fail++; fprintf(stderr, "[test_tex_gen_skip] FAIL: " __VA_ARGS__); fputc('\n', stderr); } } while (0)

int main(int argc, char** argv)
{
    /* argv[1] = "noputafter": the PUT path without the after-copy note (a negative control run by the .sh) */
    if (argc > 1 && !strcmp(argv[1], "noputafter")) g_put_after = 0;
    s_tgs_mode = RSX_TGS_ON;

    /* (a) equality: every tracked API, random spans, both modes, with the walker racing PUTs and IO maps */
    unsigned long long races = 0;
    for (uint32_t seed = 1; seed <= 8; seed++) {
        g_race = 1;
        run(RSX_TGS_ON, seed * 7919u, 200, 5);
        races += st.races;
        CHECK(st.stale == 0, "(a) seed %u: %llu skips kept changed bytes (skips %llu, hashes %llu)", seed, st.stale, st.skips, st.hashes);
        CHECK(st.skips * 5 > st.binds, "(a) seed %u: the skip engaged in under a fifth of the binds (skips %llu, hashes %llu)", seed, st.skips, st.hashes);
        const unsigned long long on_skips = st.skips, on_wu = st.wr_unchanged;
        run(RSX_TGS_VERIFY, seed * 7919u, 200, 5);
        CHECK(st.vmiss == 0, "(a) seed %u verify: %llu clean-bitmap hashes changed", seed, st.vmiss);
        CHECK(st.verify > 0, "(a) seed %u verify: no verify hash", seed);
        g_race = 0;
        if (seed == 1)
            printf("[test_tex_gen_skip] (a) seed 1: on skips=%llu wr_unchanged=%llu (64 KB page false positives); verify=%llu"
                   " vmiss=0 iofresh=%llu pin=%llu inline fast/slow=%llu/%llu ppu_notes=%llu llc_notes=%llu\n",
                   on_skips, on_wu, st.verify, st.iofresh, st.pin, g_inline_fast, g_inline_slow, g_ppu_notes, g_llc_notes);
    }
    CHECK(races > 0, "(a) the walker never raced a writer");
    CHECK(g_inline_slow > 0 && g_inline_fast > 0, "(a) the inline store gate never diverted or never took the fast path");
    printf("[test_tex_gen_skip] (a) walker races inside PUTs and IO maps: %llu, no stale skip\n", races);

    /* (b) ordering: a write noted after the bind's test, in the same frame, is hashed at the next bind */
    {
        g_mode = RSX_TGS_ON;
        reset_world(99u);
        tex_t* t = &g_tex[0];   /* location 0 */
        bind(RSX_TGS_ON, t);   /* clean: skip */
        CHECK(st.skips == 1 && st.stale == 0, "(b) first bind did not skip");
        w_ppu_store64(LOCAL_EA + t->off);   /* after the bind, same frame: inline store diverted and noted */
        flip();
        CHECK(t->written == 1, "(b) the flip did not carry the write into the entry");
        const unsigned long long h0 = st.hashes;
        bind(RSX_TGS_ON, t);
        CHECK(st.hashes == h0 + 1 && st.changed == 1 && st.stale == 0, "(b) next bind did not hash the change");
        w_spu_put(LOCAL_EA + t->off, 32);   /* before the bind, same frame: the live bitmap */
        const unsigned long long h1 = st.hashes;
        bind(RSX_TGS_ON, t);
        CHECK(st.hashes == h1 + 1 && st.stale == 0, "(b) a write noted before the bind was not hashed");
    }

    /* (r) the arming race: a lifted store tests its location-1 page (not armed: fast path, no note), the walker arms
     * the page and hashes, then the store lands, before the flip. The 2219 arm mark carries into the flip, so the
     * next bind hashes it. */
    {
        g_mode = RSX_TGS_ON;
        reset_world(4711u);
        tex_t* t = &g_tex[1];   /* location 1 */
        const uint32_t ea = (((u32)s_ea_address_table[t->off >> 20] << 20) | (t->off & 0xFFFFFu)) & ~7u;
        const int fast = vm_mm_st_ok(&g_mm, ea, 8);   /* the page test, before the arming */
        CHECK(fast, "(r) an unarmed location-1 page did not take the inline path");
        bind(RSX_TGS_ON, t);   /* arms (IOFRESH) and hashes */
        CHECK(st.iofresh == 1, "(r) the bind did not arm the page");
        CHECK(!vm_mm_st_ok(&g_mm, ea, 8), "(r) an armed page still takes the inline path");
        fill(ea_host(ea), 8);   /* the store of the earlier test lands: no note */
        flip();
        const unsigned long long h0 = st.hashes;
        bind(RSX_TGS_ON, t);
        CHECK(st.hashes == h0 + 1 && st.stale == 0, "(r) the store that tested before the arming was not hashed (stale %llu)", st.stale);
        printf("[test_tex_gen_skip] (r) store tested before the arming, landed after its hash: hashed at the next bind\n");
    }

    /* (e) the switch off: the local window gets NOTE only, inline stores and store-conditionals there note nothing
     * and stay inline (the default behaves as before 2219, apart from the gate's byte load); arming sets NOTE only. */
    {
        s_tgs_mode = 0; g_mode = RSX_TGS_ON;
        reset_world(5u);
        const unsigned long long n0 = g_ppu_notes;
        CHECK(vm_mm_st_ok(&g_mm, LOCAL_EA + 0x1000u, 8), "(e) switch off: a local-window store left the inline path");
        ppu_cas_note(LOCAL_EA + 0x1000u, 4);
        CHECK(g_ppu_notes == n0, "(e) switch off: a store-conditional into the local window noted");
        const tex_t* t = &g_tex[1];
        cellGcm_ppu_note_io_span(t->off, t->span);
        const uint32_t ea = ((u32)s_ea_address_table[t->off >> 20] << 20) | (t->off & 0xFFFFFu);
        CHECK((g_ppu_vm_page[ea >> 16] & 0x30u) == 0x10u, "(e) switch off: 2083 arming set 0x%02X, not NOTE alone", g_ppu_vm_page[ea >> 16]);
        CHECK(vm_mm_st_ok(&g_mm, ea & ~7u, 8), "(e) switch off: a store into an armed IO page left the inline path");
        s_tgs_mode = RSX_TGS_ON;
        reset_world(5u);
        CHECK(!vm_mm_st_ok(&g_mm, LOCAL_EA + 0x1000u, 8), "(e) switch on: a local-window store stayed inline");
        const unsigned long long n1 = g_ppu_notes;
        ppu_cas_note(LOCAL_EA + 0x1000u, 4);
        CHECK(g_ppu_notes == n1 + 1, "(e) switch on: a store-conditional into the local window did not note");
        printf("[test_tex_gen_skip] (e) switch off: no diversion, no CAS note, arming sets NOTE only; switch on: both note\n");
    }

    /* (c) control: an untracked raw writer. ON keeps stale bytes (the failure verify exists for); verify catches it. */
    {
        run(RSX_TGS_ON, 4242u, 200, 6);
        const unsigned long long stale_on = st.stale;
        run(RSX_TGS_VERIFY, 4242u, 200, 6);
        CHECK(stale_on > 0, "(c) the raw writer never made a stale skip (the control does not exercise the gap)");
        CHECK(st.vmiss > 0, "(c) verify mode did not catch the untracked writer (vmiss 0)");
        printf("[test_tex_gen_skip] (c) un-noted memcpy: on stale=%llu, verify vmiss=%llu (caught)\n", stale_on, st.vmiss);
    }

    /* (d) timing: ns per store through the filter, the common case (page without the NOTE_ST bit) */
    {
        reset_world(7u);
        static uint8_t buf[1u << 16];
        const int N = 1 << 24;
        volatile uint32_t sink = 0;
        double ns[2];
        for (int v = 0; v < 2; v++) {
            struct timespec t0, t1;
            clock_gettime(CLOCK_MONOTONIC, &t0);
            for (int i = 0; i < N; i++) {
                const uint32_t ea = MAIN_EA + (((uint32_t)i * 8u) & 0xFFF8u);
                const int ok = v ? vm_mm_st_ok(&g_mm, ea, 8) : vm_mm_st_ok_old(&g_mm, ea, 8);
                if (ok) { uint64_t x = (uint64_t)i; memcpy(buf + (ea & 0xFFF8u), &x, 8); } else sink++;
            }
            clock_gettime(CLOCK_MONOTONIC, &t1);
            ns[v] = ((double)(t1.tv_sec - t0.tv_sec) * 1e9 + (double)(t1.tv_nsec - t0.tv_nsec)) / N;
        }
        printf("[test_tex_gen_skip] (d) inline store gate: %.2f ns/store before 2219, %.2f ns/store with the NOTE_ST test (sink %u)\n",
               ns[0], ns[1], (unsigned)sink);
    }

    if (g_fail) { printf("[test_tex_gen_skip] FAIL (%d)\n", g_fail); return 1; }
    printf("[test_tex_gen_skip] PASS\n");
    return 0;
}
