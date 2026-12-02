/* Host test for KZ3 patch 2281 (recording memo, rsx_rec_memo.h): a model command list keeps what the device would hold
 * after each call (Reset and the root-signature/heap changes make state undefined, as D3D12 does). The same random draw
 * sequence runs three times: every call issued (reference), KZ3_REC_MEMO=1 semantics, KZ3_REC_MEMO=2 semantics. After every
 * draw the device state of run 1 and run 2 must equal the reference's and the desired values, memo runs never issue more
 * calls, mode 2 issues exactly the reference's calls and counts what mode 1 skipped. Events between draws: list Reset
 * (gen bump), a helper that sets its own viewport/scissor/topology/VB/root args (gen bump), render-target change, heaps
 * change, root-signature change (root args undefined), pipeline change (state kept). Built with -DRCM_TEST_FLAW the helper
 * forgets to bump the generation: the test must FAIL (negative control). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "rsx_rec_memo.h"

enum { UNDEF = 0x7777 };
typedef struct { float vp[6]; int32_t sc[4]; uint32_t st[3]; float bf[4]; float db[2]; uint8_t vb[16]; uint32_t topo; uint64_t root[5]; uint8_t known[RSX_RCM_N]; uint64_t calls; } Dev;
typedef struct { float vp[6]; int32_t sc[4]; uint32_t st[3]; float bf[4]; float db[2]; uint8_t vb[16]; uint32_t topo; uint64_t root[5]; } Want;

static uint64_t rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 16); }

static void dev_undef(Dev* d) { memset(d->known, 0, sizeof d->known); }
static void set(Dev* d, int slot, void* dst, const void* v, size_t n) { memcpy(dst, v, n); d->known[slot] = 1; d->calls++; }

typedef struct { Dev d; rsx_rcm m; uint32_t gen; int mode; } Run;

static void issue_all(Run* r, const Want* w, int vtex)
{
    Dev* d = &r->d; rsx_rcm* m = &r->m;
    if (rsx_rcm_need(m, RSX_RCM_VIEWPORT, w->vp, sizeof w->vp)) set(d, RSX_RCM_VIEWPORT, d->vp, w->vp, sizeof w->vp);
    if (rsx_rcm_need(m, RSX_RCM_SCISSOR, w->sc, sizeof w->sc)) set(d, RSX_RCM_SCISSOR, d->sc, w->sc, sizeof w->sc);
    if (rsx_rcm_need(m, RSX_RCM_STENCIL, w->st, sizeof w->st)) set(d, RSX_RCM_STENCIL, d->st, w->st, sizeof w->st);
    if (rsx_rcm_need(m, RSX_RCM_BLEND, w->bf, sizeof w->bf)) set(d, RSX_RCM_BLEND, d->bf, w->bf, sizeof w->bf);
    if (rsx_rcm_need(m, RSX_RCM_DEPTHB, w->db, sizeof w->db)) set(d, RSX_RCM_DEPTHB, d->db, w->db, sizeof w->db);
    if (rsx_rcm_need(m, RSX_RCM_VB, w->vb, sizeof w->vb)) set(d, RSX_RCM_VB, d->vb, w->vb, sizeof w->vb);
    if (rsx_rcm_need(m, RSX_RCM_TOPO, &w->topo, sizeof w->topo)) set(d, RSX_RCM_TOPO, &d->topo, &w->topo, sizeof w->topo);
    for (int i = 0; i < 5; i++) {
        if (i == 3 && !vtex) continue;
        if (rsx_rcm_need_u64(m, RSX_RCM_ROOT0 + i, w->root[i])) set(d, RSX_RCM_ROOT0 + i, &d->root[i], &w->root[i], 8);
    }
}
static int check_dev(const Run* r, const Want* w, int vtex, const char* tag, long it)
{
    const Dev* d = &r->d; int bad = 0;
#define CK(slot, f, n) if (!d->known[slot] || memcmp(d->f, w->f, n)) { bad = 1; if (tag) printf("[FAIL] %s it %ld: slot %s differs\n", tag, it, rsx_rcm_names[slot]); }
    CK(RSX_RCM_VIEWPORT, vp, sizeof w->vp) CK(RSX_RCM_SCISSOR, sc, sizeof w->sc) CK(RSX_RCM_STENCIL, st, sizeof w->st)
    CK(RSX_RCM_BLEND, bf, sizeof w->bf) CK(RSX_RCM_DEPTHB, db, sizeof w->db) CK(RSX_RCM_VB, vb, sizeof w->vb)
    if (!d->known[RSX_RCM_TOPO] || d->topo != w->topo) bad = 1;
    for (int i = 0; i < 5; i++) {
        if (i == 3 && !vtex) continue;
        if (!d->known[RSX_RCM_ROOT0 + i] || d->root[i] != w->root[i]) { bad = 1; if (tag) printf("[FAIL] %s it %ld: root %d differs\n", tag, it, i); }
    }
    return bad;
}

int main(void)
{
    int fail = 0; long checks = 0;
    enum { N = 200000 };
    Run run[3]; memset(run, 0, sizeof run);
    run[0].mode = 0; run[1].mode = 1; run[2].mode = 2;
    for (int k = 0; k < 3; k++) { run[k].gen = 1; dev_undef(&run[k].d); }
    /* a small value pool so consecutive draws often agree; floats include -0.0 and NaN bit patterns */
    static const uint32_t fbits[] = { 0x00000000u, 0x80000000u, 0x3F800000u, 0x44700000u, 0x7FC00000u, 0x7FC00001u, 0x43A00000u };
    Want w; memset(&w, 0, sizeof w);
    uint64_t helper_calls = 0;
    for (long it = 0; it < N; it++) {
        /* events (applied identically to the three runs; each run's memo is told what the real code tells it) */
        const uint32_t ev = rnd() % 64;
        for (int k = 0; k < 3; k++) {
            Run* r = &run[k];
            if (ev == 0) { r->gen++; dev_undef(&r->d); }                                  /* list Reset */
            else if (ev == 1) {                                                           /* helper binds its own state */
                float v[6] = { 1, 2, 3, 4, 0, 1 }; int32_t sc[4] = { 9, 9, 9, 9 };
                set(&r->d, RSX_RCM_VIEWPORT, r->d.vp, v, sizeof v); set(&r->d, RSX_RCM_SCISSOR, r->d.sc, sc, sizeof sc);
                r->d.topo = 7; r->d.known[RSX_RCM_TOPO] = 1; memset(r->d.vb, 0xEE, sizeof r->d.vb);
                for (int i = 0; i < 5; i++) r->d.root[i] = 0xBAD0 + i;
                r->d.calls -= 2; helper_calls++;
#ifndef RCM_TEST_FLAW
                r->gen++;                                                                 /* LD_SM_INVALIDATE() */
#endif
            }
            else if (ev == 2) rsx_rcm_forget(&r->m, RSX_RCM_FG_RT);                        /* render-target change: nothing in the device changes */
            else if (ev == 3 || ev == 4) {                                                /* heaps / root signature: root args undefined */
                for (int i = 0; i < 5; i++) r->d.known[RSX_RCM_ROOT0 + i] = 0;
                rsx_rcm_root_forget(&r->m, ev == 3 ? RSX_RCM_FG_HEAPS : RSX_RCM_FG_ROOTSIG);
            }
            /* ev == 5: pipeline change: the device keeps everything, the memo forgets nothing */
        }
        /* the draw's desired state: mostly the previous one, sometimes one field changes */
        const uint32_t ch = rnd() % 16;
        if (ch == 0) for (int i = 0; i < 6; i++) { const uint32_t b = fbits[rnd() % 7]; memcpy(&w.vp[i], &b, 4); }
        if (ch == 1) for (int i = 0; i < 4; i++) w.sc[i] = (int32_t)(rnd() % 3) * 100;
        if (ch == 2) { w.st[0] = rnd() % 3; w.st[1] = rnd() % 3; w.st[2] = rnd() & 1; }
        if (ch == 3) for (int i = 0; i < 4; i++) { const uint32_t b = fbits[rnd() % 7]; memcpy(&w.bf[i], &b, 4); }
        if (ch == 4) for (int i = 0; i < 2; i++) { const uint32_t b = fbits[rnd() % 7]; memcpy(&w.db[i], &b, 4); }
        if (ch == 5) { for (int i = 0; i < 16; i++) w.vb[i] = (uint8_t)(rnd() % 3); }
        if (ch == 6) w.topo = 4 + rnd() % 2;
        if (ch >= 7 && ch < 10) w.root[rnd() % 5] = rnd() % 4;
        const int vtex = rnd() % 3 == 0;
        if (it == 0) { w.topo = 4; }
        for (int k = 0; k < 3; k++) {
            Run* r = &run[k];
            rsx_rcm_begin(&r->m, r->mode, 1, r->gen);
            issue_all(r, &w, vtex);
        }
        for (int k = 0; k < 3; k++) {
            checks++;
            if (check_dev(&run[k], &w, vtex, k == 0 ? "reference" : k == 1 ? "mode 1" : "mode 2", it)) { fail++; if (fail > 8) goto done; }
        }
    }
done:;
    const uint64_t c0 = run[0].d.calls, c1 = run[1].d.calls, c2 = run[2].d.calls;
    uint64_t sk1 = 0, sk2 = 0;
    for (int i = 0; i < RSX_RCM_N; i++) { sk1 += run[1].m.skip[i]; sk2 += run[2].m.skip[i]; }
    printf("[test_rec_memo] %ld checks, %d failures; calls ref %llu, mode 1 %llu (skipped %llu), mode 2 %llu (would skip %llu); helper events %llu\n",
           checks, fail, (unsigned long long)c0, (unsigned long long)c1, (unsigned long long)sk1, (unsigned long long)c2, (unsigned long long)sk2, (unsigned long long)helper_calls);
#ifndef RCM_TEST_FLAW
    if (c1 + sk1 != c0) { printf("[FAIL] mode 1: calls + skips != reference calls\n"); fail++; }
    if (c2 != c0) { printf("[FAIL] mode 2 must issue every call\n"); fail++; }
    if (sk1 != sk2) { printf("[FAIL] mode 2 count differs from mode 1's skips (%llu vs %llu)\n", (unsigned long long)sk2, (unsigned long long)sk1); fail++; }
    if (sk1 * 4 < c0) { printf("[FAIL] the memo skipped too little (%llu of %llu)\n", (unsigned long long)sk1, (unsigned long long)c0); fail++; }
    /* -0.0 vs +0.0 and NaN payloads are different values and must be recorded */
    { rsx_rcm m; memset(&m, 0, sizeof m); rsx_rcm_begin(&m, 1, 1, 1);
      float a[2] = { 0.0f, 1.0f }, b[2]; memcpy(b, a, sizeof a); const uint32_t nz = 0x80000000u; memcpy(&b[0], &nz, 4);
      if (!rsx_rcm_need(&m, RSX_RCM_DEPTHB, a, sizeof a)) { printf("[FAIL] first call skipped\n"); fail++; }
      if (rsx_rcm_need(&m, RSX_RCM_DEPTHB, a, sizeof a)) { printf("[FAIL] identical call not skipped\n"); fail++; }
      if (!rsx_rcm_need(&m, RSX_RCM_DEPTHB, b, sizeof b)) { printf("[FAIL] -0.0 treated as +0.0\n"); fail++; }
      /* off and split: nothing remembered, nothing skipped; switching back forgets */
      rsx_rcm_begin(&m, 1, 0, 1); if (!rsx_rcm_need(&m, RSX_RCM_DEPTHB, b, sizeof b) || !rsx_rcm_need(&m, RSX_RCM_DEPTHB, b, sizeof b)) { printf("[FAIL] skipped while not allowed\n"); fail++; }
      rsx_rcm_begin(&m, 1, 1, 1); if (!rsx_rcm_need(&m, RSX_RCM_DEPTHB, b, sizeof b)) { printf("[FAIL] value survived a not-allowed period\n"); fail++; } }
#endif
    printf("[test_rec_memo] %s\n", fail ? "FAIL" : "PASS");
    return fail ? 1 : 0;
}
