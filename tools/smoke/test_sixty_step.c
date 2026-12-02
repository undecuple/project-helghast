/* Host test for KZ3_SIXTY_STEP (port/spu/kz3_sixty.c): physics drain on due frames + input latch counted in logic slots.
 * Two transliterations over a fake big-endian guest memory, driven at 24/30/60/120 fps and a 62.5 Hz (16 ms) grid:
 *  - GameWorld::Update 0x7C9FF0-0x7CA288 (1.14; 1.00 0x7B3EB4-0x7B4140): r28/r27/r26, E5, W+0x10C, the drain loop
 *    (PhysicsWorld::Step 0x1B5818 + the [0x13D1B6C] vt+0x38 vcall), the W+0x108 = 2 store and LogicStep 0x7C96D0,
 *    with the real kz3_sixty_pre_drain (after 0x7BDC90) and kz3_sixty_post_drain (0x7C5D6C entry) between;
 *  - InputMap::Update 0x4DCB80 (1.00 0x4CF728): counting loop, creation / re-activation, removal loop, with the real
 *    kz3_sixty_latch_pre / latch_post around it and a consumer that reads entry +0xC on due frames (LogicStep).
 * No game data, no GPU. Exit 0 = every assertion holds. tools/smoke/test_sixty_step.sh builds the negative controls. */
#include "kz3_sixty.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t g_mem[0x100000];
static uint32_t be_r32(void* u, uint32_t ea) { (void)u; return (uint32_t)g_mem[ea] << 24 | (uint32_t)g_mem[ea + 1] << 16 | (uint32_t)g_mem[ea + 2] << 8 | g_mem[ea + 3]; }
static void be_w32(void* u, uint32_t ea, uint32_t v) { (void)u; g_mem[ea] = (uint8_t)(v >> 24); g_mem[ea + 1] = (uint8_t)(v >> 16); g_mem[ea + 2] = (uint8_t)(v >> 8); g_mem[ea + 3] = (uint8_t)v; }
static uint8_t be_r8(void* u, uint32_t ea) { (void)u; return g_mem[ea]; }
static const kz3_sixty_mem MEM = { NULL, be_r32, be_w32, be_r8, NULL };
static uint32_t r32(uint32_t ea) { return be_r32(NULL, ea); }
static void w32(uint32_t ea, uint32_t v) { be_w32(NULL, ea, v); }
static uint64_t r64(uint32_t ea) { return (uint64_t)r32(ea) << 32 | r32(ea + 4); }
static void w64(uint32_t ea, uint64_t v) { w32(ea, (uint32_t)(v >> 32)); w32(ea + 4, (uint32_t)v); }
static float rf(uint32_t ea) { uint32_t v = r32(ea); float f; memcpy(&f, &v, 4); return f; }
static void wf(uint32_t ea, float f) { uint32_t v; memcpy(&v, &f, 4); w32(ea, v); }

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("[test_sixty_step] FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

enum { W = 0x1000, T = 1000 };            /* T: one logic slot in timebase ticks (the model's unit) */
static const uint8_t G_13D1E4C = 1;        /* [0x13D1E4C]: 1 in the image */

/* ---------------------------------------------------------------- physics drain model */
typedef struct {
    uint8_t due, nsteps, step_last[4], vc_empty[4];
    int32_t q_end;
    uint8_t logic, r6, r7; uint32_t r5;
} pframe;

static uint32_t PW = W;          /* the world the physics model runs on */
static uint64_t g_listener_at;    /* a 0x14EBB4 listener sets W+0x180 = 3 at this clock value (0 = never) */
static uint32_t g_list;           /* W+0x140 for w_reset: 0 = no listener list (hold in the pre hook), else deferred */

static void w_reset(void)
{
    memset(g_mem, 0, sizeof g_mem);
    kz3_sixty_reset();
    PW = W; g_listener_at = 0;
    w32(W + 0x140, g_list);
}

/* One pass of GameWorld::Update from the 0x7BDC90 return to LogicStep. skip_post: the 0x7C5D6C call is not reached. */
static void phys_frame(uint64_t now, int active, pframe* f, int skip_post)
{
    memset(f, 0, sizeof *f);
    w64(PW + 0x78, now);
    kz3_sixty_pre_drain(&MEM, PW, active);                       /* hook: after 0x7BDC90 (lr 0x7C9F60) */
    if (r32(PW + 0x140)) {                                       /* 0x7C9FEC: 0x14EBB4(W+0x140), listeners may switch mode */
        if (g_listener_at && now == g_listener_at) w32(PW + 0x180, 3);
        kz3_sixty_after_notify(&MEM, PW);                         /* hook: after 0x14EBB4 (lr 0x7C9FF0), r23 = W */
    }
    if ((int32_t)r32(PW + 0x180) >= 3) { f->q_end = (int32_t)r32(PW + 0x108); return; }   /* 0x7C9FF8 -> 0x7CA290 */
    uint64_t t = r64(PW + 0x78), e8 = r64(PW + 0xE8);
    int r28 = t >= e8, r27 = 0, r26 = 0;
    if (r28) {
        r27 = 2;
        if (e8 + T > t) r27 = 1;
        if (G_13D1E4C == 0 && g_mem[PW + 0xE5] == 0) r27 = 2;
        r26 = (r27 != 1) || g_mem[PW + 0xE5] == 0;
    }
    f->due = (uint8_t)r28;
    if (g_mem[PW + 0x10C]) g_mem[PW + 0x10C] = 0;                 /* 0x7CA090-0x7CA128 vcall, then the clear */
    int32_t r25 = 0;
    if (!r26) { r25 = (int32_t)r32(PW + 0x108) - 1; if (r25 < 0) r25 = 0; }
    int32_t q = (int32_t)r32(PW + 0x108);
    while (q > r25) {                                            /* 0x7CA170 */
        q--;
        w32(PW + 0x108, (uint32_t)q);
        if (f->nsteps < 4) { f->step_last[f->nsteps] = (uint8_t)(q - r25 == 0); f->vc_empty[f->nsteps] = (uint8_t)(r32(PW + 0x108) == 0); }
        f->nsteps++;
        q = (int32_t)r32(PW + 0x108);
    }
    if (!skip_post) kz3_sixty_post_drain(&MEM, PW);              /* hook: 0x7C5D6C entry (lr 0x7CA1D4) */
    if (r28) {                                                   /* 0x7CA21C-0x7CA288 */
        e8 += (uint64_t)(r27 * T);
        w64(PW + 0xE8, e8);
        if (r26) { w32(PW + 0x108, 2); g_mem[PW + 0x10C] = 1; }
        if (r27 == 1) g_mem[PW + 0xE5] = g_mem[PW + 0xE5] == 0;
        f->logic = 1; f->r5 = (uint32_t)(r27 * T); f->r6 = (uint8_t)r26; f->r7 = g_mem[PW + 0xE5];
    }
    f->q_end = (int32_t)r32(PW + 0x108);
}

#define NF 2400
static pframe tr_a[NF], tr_b[NF];
/* frame k at now = k * dt (ticks); returns the frame count */
static int phys_run(pframe* tr, int nf, uint64_t dt, int active)
{
    w_reset();
    for (int k = 0; k < nf; k++) phys_frame((uint64_t)k * dt, active, &tr[k], 0);
    return nf;
}
/* steps per logic slot (between consecutive LogicSteps, the drain of the LogicStep's own frame counted in its slot) */
static int slot_steps(const pframe* tr, int nf, int* out, int max)
{
    int n = 0, cur = 0, started = 0;
    for (int k = 0; k < nf; k++) {
        cur += tr[k].nsteps;
        if (tr[k].logic) { if (started && n < max) out[n++] = cur; started = 1; cur = 0; }
    }
    return n;
}

static void test_physics(void)
{
    static int sl[NF];
    /* fix off at 60 / 120: 2, 0, 2, 0 ... */
    for (int div = 2; div <= 4; div += 2) {
        phys_run(tr_a, NF, T / div, 0);
        int n = slot_steps(tr_a, NF, sl, NF), bad = 0;
        for (int i = 2; i < n; i++) if (sl[i] + sl[i - 1] != 2 || (sl[i] != 0 && sl[i] != 2)) bad++;
        CHECK(n > 100 && bad == 0, "off at %d fps: steps per slot not the 2/0 pattern (%d bad of %d)", 30 * div, bad, n);
    }
    /* fix on: exactly 1 per slot at 30, 60, 120 and the 62.5 Hz grid (16 ms = 480 ticks against T = 33.33 ms), with the
     * hold taken in the pre hook (W+0x140 == 0) and deferred to after 0x14EBB4 (W+0x140 != 0) */
    const uint64_t dts[] = { T, T / 2, T / 4, 480 };
    for (int i = 0; i < 8; i++) {
        g_list = i < 4 ? 0 : 0x5000;
        phys_run(tr_a, NF, dts[i & 3], 1);
        int n = slot_steps(tr_a, NF, sl, NF), bad = 0;
        for (int j = 1; j < n; j++) if (sl[j] != 1) bad++;
        kz3_sixty_stats st; kz3_sixty_get_stats(&st);
        CHECK(n > 100 && bad == 0, "on, dt %llu: %d of %d slots not 1 step", (unsigned long long)dts[i & 3], bad, n);
        CHECK(st.slots > 100 && st.phys_hist[1] == st.slots, "on, dt %llu: counter phys/slot 1:%llu of %llu slots",
              (unsigned long long)dts[i & 3], (unsigned long long)st.phys_hist[1], (unsigned long long)st.slots);
        CHECK(st.restore_late == 0 && st.stash_drop == 0 && st.hold_skip == 0, "on, dt %llu: restore_late %llu stash_drop %llu"
              " hold_skip %llu", (unsigned long long)dts[i & 3], (unsigned long long)st.restore_late,
              (unsigned long long)st.stash_drop, (unsigned long long)st.hold_skip);
    }
    g_list = 0;
    /* the counters see the off pattern too (gate off, env on) */
    phys_run(tr_a, NF, T / 2, 0);
    { kz3_sixty_stats st; kz3_sixty_get_stats(&st);
      CHECK(st.held == 0 && st.phys_hist[1] == 0 && st.phys_hist[0] > 100 && st.phys_hist[2] > 100,
            "off at 60: counters 0:%llu 1:%llu 2:%llu held %llu", (unsigned long long)st.phys_hist[0],
            (unsigned long long)st.phys_hist[1], (unsigned long long)st.phys_hist[2], (unsigned long long)st.held); }
    /* exact 30 Hz and 24 fps: on == off byte for byte */
    const uint64_t eq[] = { T, 1250 };
    for (int i = 0; i < 2; i++) {
        phys_run(tr_a, NF, eq[i], 0); phys_run(tr_b, NF, eq[i], 1);
        CHECK(!memcmp(tr_a, tr_b, sizeof tr_a), "dt %llu: fix on changes the trace", (unsigned long long)eq[i]);
    }
    /* on at 60 / 120: the trace projected onto due frames equals the 30 Hz trace; non-due frames run no step */
    phys_run(tr_b, NF / 4, T, 0);
    for (int div = 2; div <= 4; div += 2) {
        phys_run(tr_a, NF, T / div, 1);
        int j = 0, mism = 0, nondue_steps = 0;
        for (int k = 0; k < NF && j < NF / 4; k++) {
            if (!tr_a[k].due) { nondue_steps += tr_a[k].nsteps; continue; }
            if (memcmp(&tr_a[k], &tr_b[j], sizeof(pframe))) mism++;
            j++;
        }
        CHECK(j == NF / 4 && mism == 0 && nondue_steps == 0, "on at %d: due-frame projection differs from 30 Hz (%d of %d, %d non-due steps)",
              30 * div, mism, j, nondue_steps);
    }
    /* W+0x180 >= 3: the frame leaves W+0x108 alone and nothing is stashed */
    w_reset();
    pframe f;
    for (int k = 0; k < 9; k++) phys_frame((uint64_t)k * (T / 2), 1, &f, 0);   /* ends on a due frame: next is non-due */
    int32_t q0 = (int32_t)r32(W + 0x108);
    w32(W + 0x180, 3);
    phys_frame(9 * (T / 2), 1, &f, 0);
    { kz3_sixty_stats st; kz3_sixty_get_stats(&st);
      CHECK(q0 > 0 && f.q_end == q0 && st.restore_late == 0, "W+0x180=3: W+0x108 %d -> %d, restore_late %llu", q0, f.q_end,
            (unsigned long long)st.restore_late); }
    /* a stash the post hook never sees is restored by the next pre hook */
    w32(W + 0x180, 0);
    w_reset();
    for (int k = 0; k < 9; k++) phys_frame((uint64_t)k * (T / 2), 1, &f, 0);
    q0 = (int32_t)r32(W + 0x108);
    phys_frame(9 * (T / 2), 1, &f, 1);                            /* non-due, stashed, post skipped */
    int32_t mid = (int32_t)r32(W + 0x108);
    phys_frame(10 * (T / 2), 1, &f, 0);                           /* due: the pre hook restores first */
    { kz3_sixty_stats st; kz3_sixty_get_stats(&st);
      CHECK(q0 > 0 && mid == 0 && st.restore_late == 1 && f.nsteps == 1, "late restore: q %d mid %d restore_late %llu steps %d",
            q0, mid, (unsigned long long)st.restore_late, f.nsteps); }
    /* a 0x14EBB4 listener switches the world to mode >= 3 on a non-due frame (0x7C9FF0 -> 0x7CA290 skips 0x7C5D6C):
     * no stash may be taken, W+0x108 keeps its queue past the frame, and nothing is written later */
    g_list = 0x5000; w_reset(); g_list = 0;
    for (int k = 0; k < 9; k++) phys_frame((uint64_t)k * (T / 2), 1, &f, 0);   /* ends due: frame 9 is non-due */
    q0 = (int32_t)r32(W + 0x108);
    g_listener_at = 9 * (T / 2);
    { kz3_sixty_stats st0; kz3_sixty_get_stats(&st0);
      phys_frame(9 * (T / 2), 1, &f, 0);
      kz3_sixty_stats st; kz3_sixty_get_stats(&st);
      CHECK(q0 > 0 && f.q_end == q0 && st.held == st0.held, "listener mode 3 on a non-due frame: W+0x108 %d -> %d, held +%llu",
            q0, f.q_end, (unsigned long long)(st.held - st0.held)); }
    phys_frame(10 * (T / 2), 1, &f, 0);                           /* still mode 3: nothing pending to write */
    { kz3_sixty_stats st; kz3_sixty_get_stats(&st);
      CHECK(r32(W + 0x108) == (uint32_t)q0 && st.restore_late == 0 && st.stash_drop == 0,
            "listener mode 3: later W+0x108 %u, restore_late %llu stash_drop %llu", r32(W + 0x108),
            (unsigned long long)st.restore_late, (unsigned long long)st.stash_drop); }
    /* a stash left over when the next pass runs on ANOTHER world (the old one may be freed and its memory reused):
     * it is dropped, never written into the old address */
    w_reset();
    for (int k = 0; k < 9; k++) phys_frame((uint64_t)k * (T / 2), 1, &f, 0);
    phys_frame(9 * (T / 2), 1, &f, 1);                            /* non-due, stashed, post skipped */
    { const uint32_t W2 = 0x6000;
      w32(W + 0x108, 0xA5A5A5A5u);                                 /* the old world's memory reused by another object */
      PW = W2;
      phys_frame(10 * (T / 2), 1, &f, 1);
      kz3_sixty_stats st; kz3_sixty_get_stats(&st);
      CHECK(r32(W + 0x108) == 0xA5A5A5A5u && st.stash_drop == 1 && st.restore_late == 0,
            "world change: old W+0x108 %08x (want untouched), stash_drop %llu restore_late %llu", r32(W + 0x108),
            (unsigned long long)st.stash_drop, (unsigned long long)st.restore_late);
      PW = W; }
}

/* ---------------------------------------------------------------- input latch model */
enum { M1 = 0x2000, M2 = 0x2100, ARR1 = 0x3000, ARR2 = 0x3400, BIND1 = 0x4000, BIND2 = 0x4800, HEAP = 0x10000 };
enum { NBIND = 2, ID0 = 100 };
static uint32_t g_heap;
static void latch_setup(uint32_t M, uint32_t arr, uint32_t bind, float hold0, float t10_0)
{
    w32(M + 0x0, NBIND); w32(M + 0x4, bind); w32(M + 0xC, 0); w32(M + 0x10, arr);
    for (int j = 0; j < NBIND; j++) {
        uint32_t b = bind + 0x80 + 0x80u * (uint32_t)j, d = b + 0x20;
        w32(bind + 4u * (uint32_t)j, b);
        w32(b + 0x0, (uint32_t)(ID0 + j)); w32(b + 0x4, d);
        wf(d + 0x14, j == 0 ? hold0 : 0.0f); wf(d + 0x1C, j == 0 ? t10_0 : 0.0f); g_mem[d + 0x20] = 0;
    }
}
/* 0x4DCA4C(binding, ctl, dt): the binding's action id when its button is down, else -1 (the model: a pressed mask) */
static int32_t bind_action(uint32_t b, unsigned pressed, int j) { return (pressed >> j & 1) ? (int32_t)r32(b) : -1; }
static void arr_remove(uint32_t M, int32_t k)
{
    int32_t n = (int32_t)r32(M + 0xC); uint32_t a = r32(M + 0x10);
    for (int32_t i = k; i < n - 1; i++) w32(a + 4u * (uint32_t)i, r32(a + 4u * (uint32_t)(i + 1)));
    w32(M + 0xC, (uint32_t)(n - 1));
}
/* InputMap::Update(M, dt, ctl) @0x4DCB80 */
static void input_map_update(uint32_t M, float dt, unsigned pressed)
{
    g_mem[M + 0x18] = 1;
    int32_t n = (int32_t)r32(M + 0xC);
    uint32_t a = r32(M + 0x10);
    for (int32_t i = n - 1; i >= 0; i--) {                       /* 0x4DCC00 */
        uint32_t e = r32(a + 4u * (uint32_t)i);
        float h = rf(e + 4);
        if (!(h < 0.0f || h == 0.0f)) wf(e + 4, h - dt);
        else {                                                    /* 0x4DCC20 */
            int32_t c = (int32_t)r32(e + 8) + 1;
            w32(e + 8, (uint32_t)c);
            if (c > 2) g_mem[e + 0xC] = 0;
        }
        if (g_mem[e + 0x14]) { wf(e + 0x10, rf(e + 0x10) - dt); g_mem[M + 0x18] = 0; }
        if (g_mem[e + 0x15]) g_mem[M + 0x18] = 0;
    }
    int32_t nb = (int32_t)r32(M + 0x0);
    for (int32_t j = nb - 1; j >= 0; j--) {                      /* 0x4DCC98 */
        uint32_t b = r32(r32(M + 0x4) + 4u * (uint32_t)j);
        int32_t id = bind_action(b, pressed, j);
        if (id == -1) continue;
        int32_t cn = (int32_t)r32(M + 0xC), found = 0;
        for (int32_t i = cn - 1; i >= 0 && !found; i--) {
            uint32_t e = r32(a + 4u * (uint32_t)i);
            if ((int32_t)r32(e) == id) { g_mem[e + 0xC] = 1; found = 1; }   /* 0x4DCD04: re-activate, count kept */
        }
        if (found || !g_mem[M + 0x18]) continue;
        uint32_t e = g_heap; g_heap += 0x20;                      /* 0x88558(0x18) */
        w32(e + 0, (uint32_t)-1); w32(e + 4, 0); w32(e + 8, 0); g_mem[e + 0xC] = 1; w32(e + 0x10, 0); g_mem[e + 0x14] = 0; g_mem[e + 0x15] = 0;
        uint32_t d = r32(b + 4);
        w32(e + 0, (uint32_t)id);
        float h = rf(d + 0x14);
        wf(e + 4, h); wf(e + 0x10, rf(d + 0x1C)); g_mem[e + 0x15] = g_mem[d + 0x20];
        if (h == 0.0f) w32(e + 8, 1);
        w32(a + 4u * (uint32_t)cn, e); w32(M + 0xC, (uint32_t)(cn + 1));   /* 0x1BD54 push */
    }
    n = (int32_t)r32(M + 0xC);
    for (int32_t k = n - 1; k >= 0; k--) {                       /* 0x4DCDE4 */
        uint32_t e = r32(a + 4u * (uint32_t)k);
        if (!(rf(e + 4) < 0.0f) && g_mem[e + 0xC]) continue;
        if (rf(e + 0x10) <= 0.0f) arr_remove(M, k);               /* 0x88598 free + 0x1C084 remove */
        else g_mem[e + 0x14] = 1;
    }
}
static uint32_t find_entry(uint32_t M, int32_t id)
{
    int32_t n = (int32_t)r32(M + 0xC); uint32_t a = r32(M + 0x10);
    for (int32_t i = 0; i < n; i++) { uint32_t e = r32(a + 4u * (uint32_t)i); if ((int32_t)r32(e) == id) return e; }
    return 0;
}

typedef struct { uint8_t exists, act; int32_t cnt; } lframe;
typedef struct {
    int div;            /* rendered frames per logic slot (1 = 30, 2 = 60, 4 = 120) */
    int press_from, press_len;
    int press2_from, press2_len;  /* a second press (0 len = none) */
    int ctl;            /* 0: M1, 1: M2 */
    int frozen_from, frozen_to;   /* W+0x78 stops for these frames */
    float hold0, t10_0;           /* binding 0's desc+0x14 / +0x1C */
    int active;
} lscen;
typedef struct { int seen, act_frames, seen_after_release; } lres;
#define LF 96
/* runs the scenario; per-frame trace of binding 0's entry on the scenario's controller */
static lres latch_run(const lscen* s, lframe* tr)
{
    memset(g_mem, 0, sizeof g_mem); kz3_sixty_reset(); g_heap = HEAP;
    latch_setup(M1, ARR1, BIND1, s->ctl == 0 ? s->hold0 : 0.0f, s->ctl == 0 ? s->t10_0 : 0.0f);
    latch_setup(M2, ARR2, BIND2, s->ctl == 1 ? s->hold0 : 0.0f, s->ctl == 1 ? s->t10_0 : 0.0f);
    lres r = { 0, 0, 0 };
    uint64_t now = 0, dt = (uint64_t)(T / s->div);
    float dtf = (float)(1.0 / (30.0 * s->div));
    uint32_t Ms = s->ctl ? M2 : M1;
    for (int k = 0; k < LF; k++) {
        if (k > 0 && !(k >= s->frozen_from && k < s->frozen_to)) now += dt;
        w64(W + 0x78, now);
        int due = now >= r64(W + 0xE8);
        unsigned pr = ((k >= s->press_from && k < s->press_from + s->press_len) ||
                       (k >= s->press2_from && k < s->press2_from + s->press2_len)) ? 1u : 0u;
        /* the Update loop 0x7CA1E0 latches each controller in turn, before LogicStep */
        kz3_sixty_latch_pre(&MEM, M1, W, s->active); input_map_update(M1, dtf, s->ctl == 0 ? pr : 0); kz3_sixty_latch_post(&MEM, M1, W);
        kz3_sixty_latch_pre(&MEM, M2, W, s->active); input_map_update(M2, dtf, s->ctl == 1 ? pr : 0); kz3_sixty_latch_post(&MEM, M2, W);
        uint32_t e = find_entry(Ms, ID0);
        lframe f = { (uint8_t)(e != 0), (uint8_t)(e && g_mem[e + 0xC]), e ? (int32_t)r32(e + 8) : -9 };
        if (tr) tr[k] = f;
        if (f.act) r.act_frames++;
        if (due) {                                               /* LogicStep: the consumer polls +0xC */
            if (f.act) { r.seen++; if (k >= s->press_from + s->press_len && !(s->press2_len && k >= s->press2_from)) r.seen_after_release++; }
            w64(W + 0xE8, r64(W + 0xE8) + T);
        }
    }
    return r;
}

static void test_latch(void)
{
    static lframe ta[LF], tb[LF];
    lscen s; lres r;
    /* fix off at 30: an unbuffered tap is active 2 frames = 2 slots (settles 2 vs 3) */
    s = (lscen){ 1, 10, 1, 0, 0, 0, -1, -1, 0.0f, 0.0f, 0 };
    r = latch_run(&s, NULL);
    CHECK(r.act_frames == 2 && r.seen == 2, "off at 30: unbuffered tap active %d frames, seen %d slots (want 2, 2)", r.act_frames, r.seen);
    { kz3_sixty_stats st; kz3_sixty_get_stats(&st);
      CHECK(st.latch_created == 1 && st.seen[2] == 1, "off at 30: counters created %llu seen2 %llu",
            (unsigned long long)st.latch_created, (unsigned long long)st.seen[2]); }
    /* buffered binding at 30 (h = 0.05 s): with desc+0x1C = 0 the removal loop drops it once +4 < 0; with desc+0x1C > 0
     * it stays and runs the 3-frame count. Both: on == off at 30. */
    const float t10s[] = { 0.0f, 0.2f };
    for (int i = 0; i < 2; i++) {
        s = (lscen){ 1, 10, 1, 0, 0, 0, -1, -1, 0.05f, t10s[i], 0 };
        r = latch_run(&s, ta);
        printf("[test_sixty_step] buffered h=0.05 desc+0x1C=%.1f at 30: active %d frames\n", t10s[i], r.act_frames);
        s.active = 1; latch_run(&s, tb);
        CHECK(!memcmp(ta, tb, sizeof ta), "buffered (+0x1C %.1f) at 30: on != off", t10s[i]);
    }
    /* fix off: at 60 every phase seen by 1; at 120 by 0 in 2 of 4 phases */
    for (int ph = 0; ph < 2; ph++) {
        s = (lscen){ 2, 20 + ph, 1, 0, 0, 0, -1, -1, 0.0f, 0.0f, 0 };
        r = latch_run(&s, NULL);
        CHECK(r.seen == 1, "off at 60 phase %d: seen %d (want 1)", ph, r.seen);
    }
    int lost = 0;
    for (int ph = 0; ph < 4; ph++) { s = (lscen){ 4, 20 + ph, 1, 0, 0, 0, -1, -1, 0.0f, 0.0f, 0 }; if (latch_run(&s, NULL).seen == 0) lost++; }
    CHECK(lost == 2, "off at 120: %d of 4 phases lost (want 2)", lost);
    /* fix on at 60 and 120: every phase seen by 2 slots, on either controller; counters agree */
    for (int div = 2; div <= 4; div += 2)
        for (int ctl = 0; ctl < 2; ctl++)
            for (int ph = 0; ph < div; ph++) {
                s = (lscen){ div, 20 + ph, 1, 0, 0, ctl, -1, -1, 0.0f, 0.0f, 1 };
                r = latch_run(&s, NULL);
                kz3_sixty_stats st; kz3_sixty_get_stats(&st);
                CHECK(r.seen == 2 && st.seen[2] == 1 && st.latch_created == 1,
                      "on at %d ctl %d phase %d: seen %d (want 2), counter seen2 %llu created %llu", 30 * div, ctl, ph, r.seen,
                      (unsigned long long)st.seen[2], (unsigned long long)st.latch_created);
            }
    /* release of a held button (2 and 3 slots): seen by as many slots as at 30, none after the release */
    for (int k = 2; k <= 3; k++) {
        s = (lscen){ 1, 12, k, 0, 0, 0, -1, -1, 0.0f, 0.0f, 0 };
        lres r30 = latch_run(&s, NULL);
        for (int div = 2; div <= 4; div += 2) {
            s = (lscen){ div, 12 * div, k * div, 0, 0, 0, -1, -1, 0.0f, 0.0f, 1 };
            r = latch_run(&s, NULL);
            CHECK(r.seen == r30.seen && r.seen_after_release == r30.seen_after_release && r.seen_after_release == 0,
                  "hold %d slots at %d: seen %d after-release %d (30: %d %d)", k, 30 * div, r.seen, r.seen_after_release,
                  r30.seen, r30.seen_after_release);
        }
    }
    /* re-press during the linger (desc+0x1C > 0: the entry stays after its clear with +8 >= 3; 0x4DCD04 re-activates it
     * without touching +8): seen by as many slots as at 30, at 60 and 120, every phase of both presses */
    s = (lscen){ 1, 10, 1, 14, 1, 0, -1, -1, 0.0f, 0.2f, 0 };
    { lres r30 = latch_run(&s, ta);
      CHECK(r30.seen == 3 && ta[13].exists && !ta[13].act && ta[13].cnt >= 3,
            "re-press at 30: seen %d (want 3), before the re-press exists %d act %d +8 %d (want 1 0 >= 3)", r30.seen,
            ta[13].exists, ta[13].act, ta[13].cnt);
      s.active = 1; latch_run(&s, tb);
      CHECK(!memcmp(ta, tb, sizeof ta), "re-press at 30: on != off");
      for (int div = 2; div <= 4; div += 2)
          for (int ph = 0; ph < div; ph++)
              for (int ph2 = 0; ph2 < div; ph2++) {
                  s = (lscen){ div, 20 + ph, 1, 20 + 4 * div + ph2, 1, 0, -1, -1, 0.0f, 0.2f, 1 };
                  r = latch_run(&s, tb);
                  CHECK(r.seen == r30.seen, "re-press at %d phases %d/%d: seen %d (30: %d)", 30 * div, ph, ph2, r.seen, r30.seen);
                  int ok = 1;   /* the withheld +8 is put back: never left at the hook's 1/2 or below 0 after a no-slot call */
                  for (int k = 20 + 4 * div + ph2; k < LF; k++) if (tb[k].exists && tb[k].cnt < 3) ok = 0;
                  CHECK(ok, "re-press at %d phases %d/%d: +8 below 3 after the re-press", 30 * div, ph, ph2);
              } }
    /* exact 30: on == off */
    s = (lscen){ 1, 10, 1, 0, 0, 0, -1, -1, 0.0f, 0.0f, 0 }; latch_run(&s, ta);
    s.active = 1; latch_run(&s, tb);
    CHECK(!memcmp(ta, tb, sizeof ta), "unbuffered at 30: on != off");
    /* frozen clock at 60 (W+0x78 stops, no LogicStep): frames count as today, on == off */
    s = (lscen){ 2, 24, 1, 0, 0, 0, 20, 60, 0.0f, 0.0f, 0 }; r = latch_run(&s, ta);
    s.active = 1; latch_run(&s, tb);
    CHECK(!memcmp(ta, tb, sizeof ta) && r.act_frames == 2, "frozen clock at 60: on != off (off active %d frames)", r.act_frames);
}

static void test_gate(void)
{
    const int lims[] = { 24, 30, 60, 120 };
    for (int env = 0; env <= 1; env++)
        for (int i = 0; i < 4; i++)
            CHECK(kz3_sixty_gate(env, lims[i]) == (env == 1 && lims[i] > 30), "gate env %d limit %d: %d", env, lims[i],
                  kz3_sixty_gate(env, lims[i]));
    const char* vals[] = { NULL, "", "0", "1", "10", "01", "true" };
    for (int i = 0; i < 7; i++)
        CHECK(kz3_sixty_env_parse(vals[i]) == (i == 3), "KZ3_SIXTY_STEP=%s parses as %d", vals[i] ? vals[i] : "(unset)",
              kz3_sixty_env_parse(vals[i]));
    unsetenv("KZ3_SIXTY_STEP");
    CHECK(kz3_sixty_env() == 0, "KZ3_SIXTY_STEP unset: kz3_sixty_env() on");
    const uint32_t sites[] = { 0x007C9F60u, 0x007CA1D4u, 0x004DD0E0u, 0x007C9FF0u };
    const uint32_t other[] = { 0x007C5E04u, 0x007C85C0u, 0x007EDD74u, 0 };   /* other callers of 0x7C5D6C / 0x14EBB4 */
    for (int i = 0; i < 4; i++) {
        CHECK(kz3_sixty_at(sites[i], sites[i], 1) && !kz3_sixty_at(sites[i], sites[i], 0), "site %08x: env not honoured", sites[i]);
        for (int j = 0; j < 4; j++)
            CHECK(!kz3_sixty_at(other[j], sites[i], 1), "site %08x: lr %08x acts", sites[i], other[j]);
    }
}

int main(void)
{
    test_gate();
    test_physics();
    test_latch();
    char line[512];
    kz3_sixty_report(line, sizeof line, 1, 60);
    CHECK(!strncmp(line, "[sixty] step=1 limit=60 frames=", 31), "report line: %s", line);
    if (fails) { printf("[test_sixty_step] %d failure(s)\n", fails); return 1; }
    printf("[test_sixty_step] model PASS\n");
    return 0;
}
