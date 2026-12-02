/* Host test for KZ3 patch 2214 (KZ3_SMP_KEYED): the used-unit keyed sampler-table lookup of rsx_smp_keyed.h.
 *
 *  (a) two tables equal on the used units and different on unused ones: the second draw reuses the first table;
 *  (b) two draws that differ in one USED unit get two tables (the negative control -DSMP_KEYED_BROKEN must fail here);
 *  (c) hash collisions keep distinct keys distinct (built a second time with every key hashing to one bucket);
 *  (d) a ring reset clears the index (no hit on a table of the previous ring);
 *  (e) needs_flush agrees with lookup on 10k random draws, and every hit returns a table that really matches the draw on
 *      its used units (checked against a linear reference, not the index);
 *  (f) the probe: its exact shadow (all 16 units) wraps and takes exactly like a reference memcmp ring (today's sampler_table +
 *      sampler_table_needs_flush), the keyed shadow never takes more tables than the exact one on the same stream, and the
 *      per-flip gate counters count WRAPS: a flip whose ring resets in the middle (vertex ring, SRV wrap) with more than CAP
 *      takes but no sampler wrap is not counted, and a flip where both policies take more than CAP but keyed wraps fewer
 *      times is (the take-based gate, the negative control 'takegate', fails both). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "rsx_smp_keyed.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static uint32_t rng = 2214u;
static uint32_t rnd(void) { rng = rng * 1664525u + 1013904223u; return rng >> 8; }

/* A draw: mask of sampled units; slots: DEFAULT (0) on every unused unit, as patch 2045 binds them. */
static void mkdraw(uint32_t mask, uint32_t pal, uint32_t* s)
{
    for (uint32_t u = 0; u < RSX_SMPK_UNITS; u++) s[u] = ((mask >> u) & 1u) ? 1u + (rnd() % pal) : 0u;
}

/* reference: today's ring (memcmp of all 16 slots) */
typedef struct { uint32_t n; uint32_t t[RSX_SMPK_CAP][RSX_SMPK_UNITS]; uint64_t wraps, takes; } refring;
static void ref_note(refring* r, const uint32_t* s)
{
    for (uint32_t i = 0; i < r->n; i++) if (!memcmp(r->t[i], s, sizeof r->t[i])) return;
    if (r->n >= RSX_SMPK_CAP) { r->wraps++; r->n = 0; }
    memcpy(r->t[r->n++], s, sizeof r->t[0]); r->takes++;
}
/* reference compatible test, independent of the header */
static int ref_compat(const uint32_t* t, uint32_t mask, const uint32_t* s)
{
    for (uint32_t u = 0; u < RSX_SMPK_UNITS; u++) if (((mask >> u) & 1u) && t[u] != s[u]) return 0;
    return 1;
}

static rsx_smpk K;
static rsx_smpk_probe P;

int main(void)
{
    uint32_t d1[16] = {0}, d2[16] = {0}, out = 99;
    /* (a) table made by a draw sampling units 0,1,3; a later draw samples 0,1 with the same samplers */
    rsx_smpk_init(&K);
    d1[0] = 5; d1[1] = 7; d1[3] = 9;
    CHECK(rsx_smpk_add(&K, 0x000Bu, d1) == 0);
    d2[0] = 5; d2[1] = 7;
    CHECK(rsx_smpk_lookup(&K, 0x0003u, d2, &out) == RSX_SMPK_HIT_COMPAT && out == 0);
    CHECK(rsx_smpk_lookup(&K, 0x000Bu, d1, &out) == RSX_SMPK_HIT_EXACT && out == 0);
    /* the same draw keyed on all 16 units (today) does not match: unit 3 differs */
    CHECK(rsx_smpk_lookup(&K, RSX_SMPK_ALL, d2, NULL) == RSX_SMPK_MISS);

    /* (b) negative control: a USED unit differs -> a new table */
    {
        uint32_t d3[16] = {0}; d3[0] = 5; d3[1] = 8;   /* unit 1 used, different sampler */
        CHECK(rsx_smpk_lookup(&K, 0x0003u, d3, NULL) == RSX_SMPK_MISS);
        CHECK(rsx_smpk_add(&K, 0x0003u, d3) == 1);
        CHECK(rsx_smpk_lookup(&K, 0x0003u, d3, &out) == RSX_SMPK_HIT_EXACT && out == 1);
        uint32_t d4[16] = {0}; d4[3] = 10;   /* a draw sampling only unit 3, which table 0 has as 9 */
        CHECK(rsx_smpk_lookup(&K, 0x0008u, d4, NULL) == RSX_SMPK_MISS);
    }

    /* (c) collisions: fill the ring with distinct keys, every one must find itself and nothing else */
    rsx_smpk_init(&K);
    static uint32_t keys[RSX_SMPK_CAP][16]; static uint32_t masks[RSX_SMPK_CAP];
    for (uint32_t i = 0; i < RSX_SMPK_CAP; i++) {
        memset(keys[i], 0, sizeof keys[i]);
        masks[i] = 0x0001u | (1u << (1u + i % 15u));
        keys[i][0] = 1u + i;                       /* unit 0 always used and unique: no two keys are compatible */
        keys[i][1u + i % 15u] = 3u;
        CHECK(rsx_smpk_lookup(&K, masks[i], keys[i], NULL) == RSX_SMPK_MISS);
        CHECK(rsx_smpk_add(&K, masks[i], keys[i]) == (int)i);
    }
    CHECK(rsx_smpk_add(&K, masks[0], keys[0]) == -1);   /* full */
    for (uint32_t i = 0; i < RSX_SMPK_CAP; i++) {
        CHECK(rsx_smpk_lookup(&K, masks[i], keys[i], &out) == RSX_SMPK_HIT_EXACT && out == i);
        CHECK(rsx_smpk_needs_flush(&K, masks[i], keys[i]) == 0);
    }
    { uint32_t miss[16] = {0}; miss[0] = 9999u; CHECK(rsx_smpk_needs_flush(&K, 1u, miss) == 1); }
#ifdef FORCED_HASH
    CHECK(K.idx_collisions >= (uint64_t)RSX_SMPK_CAP * (RSX_SMPK_CAP - 1u) / 2u);   /* every insert walked past every earlier one */
#endif

    /* (d) reset clears the index */
    rsx_smpk_reset(&K);
    CHECK(K.n == 0);
    { uint32_t live = 0; for (uint32_t p = 0; p < RSX_SMPK_IDX; p++) live += K.idx[p] != 0; CHECK(live == 0); }
    for (uint32_t i = 0; i < RSX_SMPK_CAP; i++) CHECK(rsx_smpk_lookup(&K, masks[i], keys[i], NULL) == RSX_SMPK_MISS);
    CHECK(rsx_smpk_add(&K, masks[5], keys[5]) == 0);
    CHECK(rsx_smpk_lookup(&K, masks[5], keys[5], &out) == RSX_SMPK_HIT_EXACT && out == 0);
    CHECK(rsx_smpk_lookup(&K, masks[6], keys[6], NULL) == RSX_SMPK_MISS);
    /* a reset that kept the index: the next fills must fail visibly (bounded probe, add returns -2), never loop */
    if (fails) { fprintf(stderr, "[test_smp_keyed] (d) failed: stop before a broken index is filled again\n"); return 1; }

    /* (e) 10k random draws through a keyed ring: needs_flush == (full && miss); every hit is a real match */
    rsx_smpk_init(&K);
    uint64_t hits_e = 0, hits_c = 0, wraps = 0, disagree = 0, badhit = 0;
    for (uint32_t n = 0; n < 10000u; n++) {
        const uint32_t mask = (rnd() & 0x00FFu) | 1u;
        uint32_t s[16]; mkdraw(mask, 3u, s);
        const int nf = rsx_smpk_needs_flush(&K, mask, s);
        const int h = rsx_smpk_lookup(&K, mask, s, &out);
        if (nf != (K.n >= RSX_SMPK_CAP && h == RSX_SMPK_MISS)) disagree++;
        if (h != RSX_SMPK_MISS) {
            if (out >= K.n || !ref_compat(K.slots[out], mask, s)) badhit++;
            if (h == RSX_SMPK_HIT_EXACT) { hits_e++; if (K.mask[out] != mask) badhit++; } else hits_c++;
        } else {
            for (uint32_t i = 0; i < K.n; i++) if (ref_compat(K.slots[i], mask, s)) badhit++;   /* a miss must be a real miss */
            if (nf) { wraps++; rsx_smpk_reset(&K); }
            CHECK(rsx_smpk_add(&K, mask, s) >= 0);
        }
    }
    CHECK(disagree == 0); CHECK(badhit == 0);
    CHECK(hits_e > 0); CHECK(hits_c > 0); CHECK(wraps > 0);   /* the stream exercised every path */
    printf("[test_smp_keyed] (e) 10k draws: hit_exact=%llu hit_compat=%llu wraps=%llu disagree=%llu badhit=%llu\n",
           (unsigned long long)hits_e, (unsigned long long)hits_c, (unsigned long long)wraps,
           (unsigned long long)disagree, (unsigned long long)badhit);

    /* (f) the probe beside a reference memcmp ring, with flips and external resets */
    {
        static refring R; memset(&R, 0, sizeof R);
        rsx_smpk_probe_init(&P);
        uint64_t real_wraps = 0, tot_take_ex = 0, tot_take_co = 0, tot_wraps_ex = 0, tot_wraps_co = 0, ref_flips_wrapped = 0;
        for (uint32_t f = 0; f < 200u; f++) {
            const uint32_t draws = 300u + rnd() % 400u;
            const uint64_t fw0 = R.wraps;
            for (uint32_t d = 0; d < draws; d++) {
                const uint32_t mask = (rnd() & 0x003Fu) | 1u;
                uint32_t s[16]; mkdraw(mask, 4u, s);
                const uint64_t w0 = R.wraps; ref_note(&R, s); real_wraps += R.wraps - w0;
                rsx_smpk_probe_note(&P, mask, s);
                if (rnd() % 997u == 0u) { R.n = 0; rsx_smpk_probe_reset(&P); }   /* an external reset (vertex ring, SRV wrap) */
            }
            ref_flips_wrapped += R.wraps != fw0;
            tot_take_ex += P.take_ex; tot_take_co += P.take_co; tot_wraps_ex += P.wraps_ex; tot_wraps_co += P.wraps_co;
            P.take_ex = P.take_co = P.wraps_ex = P.wraps_co = 0;
            rsx_smpk_probe_flip(&P);
            R.n = 0; rsx_smpk_probe_reset(&P);   /* frame */
        }
        CHECK(tot_take_ex == R.takes); CHECK(tot_wraps_ex == real_wraps);
        CHECK(tot_take_co <= tot_take_ex); CHECK(tot_wraps_co <= tot_wraps_ex);
        CHECK(P.flips == 200u); CHECK(P.peak_ex >= P.peak_co); CHECK(P.flips_fewer_co <= P.flips_wrap_ex);
        CHECK(P.flips_wrap_ex == ref_flips_wrapped); CHECK(P.add_fail == 0u);
        printf("[test_smp_keyed] (f) probe: takes today=%llu keyed=%llu wraps today=%llu (reference %llu) keyed=%llu peak/flip today=%u keyed=%u flips_wrapped=%llu (reference %llu) fewer_wraps_keyed=%llu\n",
               (unsigned long long)tot_take_ex, (unsigned long long)tot_take_co, (unsigned long long)tot_wraps_ex,
               (unsigned long long)real_wraps, (unsigned long long)tot_wraps_co, P.peak_ex, P.peak_co,
               (unsigned long long)P.flips_wrap_ex, (unsigned long long)ref_flips_wrapped, (unsigned long long)P.flips_fewer_co);
        /* gate, crafted flip 1: 200 exact-distinct tables that collapse to 10 keyed ones -> today wraps once, keyed never */
        rsx_smpk_probe_init(&P);
        for (uint32_t d = 0; d < 200u; d++) {
            uint32_t s[16] = {0}; s[0] = 1u + d % 10u; s[1] = 100u + d;   /* unit 1 varies but is never sampled */
            rsx_smpk_probe_note(&P, 0x0001u, s);
        }
        rsx_smpk_probe_flip(&P);
        CHECK(P.flips_wrap_ex == 1u && P.flips_fewer_co == 1u && P.peak_ex == 200u && P.peak_co == 10u && P.wraps_ex == 1u && P.wraps_co == 0u);
        CHECK(P.hit_compat == 0u && P.hit_exact == 190u);
        /* gate, crafted flip 2 (false positive of a take-based gate): 100 exact-distinct tables (keyed: 60), a mid-flip ring
         * reset (vertex-ring overflow), the same 100 again -> 200 takes today, 120 keyed, but NO sampler wrap: not counted */
        rsx_smpk_probe_init(&P);
        for (uint32_t rep = 0; rep < 2u; rep++) {
            for (uint32_t d = 0; d < 100u; d++) {
                uint32_t s[16] = {0}; s[0] = 1u + d % 60u; s[1] = 1000u + d;   /* unit 1 never sampled: 60 keyed keys */
                rsx_smpk_probe_note(&P, 0x0001u, s);
            }
            if (rep == 0u) rsx_smpk_probe_reset(&P);
        }
        rsx_smpk_probe_flip(&P);
        CHECK(P.take_ex == 200u && P.take_co == 120u && P.wraps_ex == 0u && P.wraps_co == 0u);
        CHECK(P.flips_wrap_ex == 0u && P.flips_fewer_co == 0u);
        /* gate, crafted flip 3 (false negative of a take-based gate): 400 exact-distinct tables, 200 keyed -> both take more
         * than CAP per flip, but keyed wraps once where today wraps three times: counted */
        rsx_smpk_probe_init(&P);
        for (uint32_t d = 0; d < 400u; d++) {
            uint32_t s[16] = {0}; s[0] = 1u + d / 2u; s[1] = 5000u + d;   /* pairs share unit 0: 200 keyed keys */
            rsx_smpk_probe_note(&P, 0x0001u, s);
        }
        rsx_smpk_probe_flip(&P);
        CHECK(P.take_ex == 400u && P.take_co == 200u && P.wraps_ex == 3u && P.wraps_co == 1u);
        CHECK(P.peak_ex > RSX_SMPK_CAP && P.peak_co > RSX_SMPK_CAP);
        CHECK(P.flips_wrap_ex == 1u && P.flips_fewer_co == 1u && P.add_fail == 0u);
    }

    if (fails) { fprintf(stderr, "[test_smp_keyed] %d check(s) failed\n", fails); return 1; }
    printf("[test_smp_keyed] all checks passed%s\n",
#ifdef FORCED_HASH
           " (every key hashed to one bucket)"
#else
           ""
#endif
    );
    return 0;
}
