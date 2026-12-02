/* KZ3_SIXTY_STEP (default 0 = off): physics drain on due frames + input latch counted in logic slots.
 * ENHANCEMENT (gameplay, opt-in, D105; see the enhancements list). Design: the sixty-bugs notes, items
 * 2 and 3, walker-plan.md "sixty-bugs". Active only when KZ3_SIXTY_STEP=1 AND the frame-rate limit is above 30
 * (kz3_fps_limit_eff, read every frame since the Options row can change in play).
 *
 * CAUSE (checked in the 1.14 disassembly, rizin, and the lifted GameWorld::Update 0x7C9E20, work/recomp
 * ppu_recomp_026.cpp; 1.00 0x7B3D..: same offsets). The game runs its logic on fixed slots of T = 1/30 s:
 *   r28 = due = (u64 W+0x78 >= u64 W+0xE8)                              @0x7C9FFC
 *   r27 = 1 on time (E8+T > now), else 2; ([0x13D1E4C] is 1 in the image, so the E5==0 force to 2 never fires)
 *   r26 = full slot = due && (r27 != 1 || W+0xE5 == 0); E5 toggles on each 1T slot, so full and half slots alternate
 * The physics drain @0x7CA144-0x7CA1C4 runs on EVERY rendered frame (not only due ones):
 *   r25 = r26 ? 0 : max(W+0x108 - 1, 0); while (W+0x108 > r25) { --W+0x108; PhysicsWorld::Step(world, 1/30, last);
 *   vcall [0x13D1B6C] vt+0x38 (empty) }   then bl 0x7C5D6C @0x7CA1D0; the due block stores W+0x108 = 2 on r26 @0x7CA24C
 *   and runs LogicStep @0x7CA288.
 * At 30 fps every frame is due: 1 Step per frame and per slot. At 60 the non-due frame between a full and a half slot
 * also drains one, so the logic slots see 2 steps, then 0 (frames 0,1,1,0): physics-driven motion moves at 15 Hz.
 * The input latch InputMap::Update 0x4DCB80 (1.00 0x4CF728; once per rendered frame, before that frame's LogicStep,
 * dt = W+0xA0) counts RENDERED frames: entry +8 increments once its hold timer +4 <= 0.0 and clears +0xC (active) when
 * it passes 2. An unbuffered tap (desc+0x14 == 0.0, created with +8 = 1) is active for exactly 2 frames, a buffered one
 * for ceil(h/dt) frames plus a 3-frame tail. At 30 a tap is seen by 2 LogicSteps, at 60 by 1, at 120 by 0 half the time.
 *
 * CHANGE (no ps3recomp patch; three PPU entry overrides, kz3_ppu_overrides.cpp):
 *  (A) the hold decision is taken at the last call before the 0x7C9FF0 W+0x180 test: after 0x14EBB4(W+0x140) returns at
 *      lr 0x7C9FF0 (1.00 0x14A888 at lr 0x7B3EA8) when W+0x140 != 0 (the game calls it then), else already after
 *      0x7BDC90 returns at lr 0x7C9F60 (only register code and W+0x234/+0x23C stores lie between). From there to the
 *      0x7C5D6C call at 0x7CA1D0 every path with W+0x180 < 3 runs straight through (one optional W+0x10C vcall), so a
 *      stash is never taken on a frame that leaves through 0x7CA290 (a listener in 0x14EBB4 switching the world into
 *      mode >= 3 is seen first). When active, NOT due, W+0x180 < 3 and W+0x108 > 0, stash W+0x108 and write 0, so
 *      r25 = 0 and the drain loop does not run; 0x7C5D6C entered from lr 0x7CA1D4 writes the stash back before its
 *      lifted body. Restores always run, whatever the gate says. A stash the post hook never saw (not expected after
 *      the above) is restored at the next pre hook only into the same W (restore_late), else dropped (stash_drop):
 *      a different W may be a new object in the old one's memory. Steps then land only on due frames, next to
 *      LogicStep: 1 per slot at any rate, and the due frames' Step/vcall flags equal the 30 Hz ones.
 *  (B) before 0x4DCB80: per InputMap M (4 slots, split-screen safe) remember W+0xE8 and W+0x78 of the last call.
 *      noslot = E8 unchanged (no LogicStep consumed the state since the last call) and W+0x78 advanced (the clock is
 *      not frozen). When active and noslot, the increment-and-clear at 0x4DCC20 is withheld (the plan's rule) for
 *      entries with +4 <= 0.0 whose clear would hide a state no LogicStep has seen: 0 <= +8 <= 2 (the tap window) gets
 *      +8 -= 1 (the lifted +1 nets to zero); an entry with +8 >= 3 that is ACTIVE and whose activation no LogicStep
 *      has seen yet (a binding with desc+0x1C > 0 lingers after its clear; a re-press re-activates it at 0x4DCD04
 *      without touching +8, and the next call clears it, so at 60/120 a re-press made on a non-due frame was seen by
 *      no slot) gets +8 = 1 before the call (the +1 gives 2: no clear) and its own +8 back after the call if it is
 *      still in the array (phase 3 frees only entries with +4 < 0 and +0x10 <= 0, exactly as without the hook;
 *      nothing is allocated after phase 3, so a pointer still listed is the same entry). At 30 every frame is a slot,
 *      so every activation is seen by at least one LogicStep; the hook keeps that at 60/120.
 *      Refinements over the plan's rule: (i) an entry with +8 >= 3 that a slot has already seen active (a HELD button,
 *      re-activated every call) is left alone, so a release clears on the next call as at 30 (the plan's rule would
 *      hold it one more slot); inactive ones too (their clear is a no-op; fewer guest-visible writes); the "seen" flag
 *      comes from the entry tracker (64 entries; an evicted entry counts as seen = today's behaviour), (ii) a frozen clock counts frames as today
 *      (taps are not held while the world is paused), (iii) per-M state (the second controller is not mistaken for
 *      "no slot").
 *
 * EXPECTED EFFECT: correctness only, 0 ms saved. Below 30 fps every frame is due, so both are no-ops there (and gated
 * off at limit 30). At 60/120 physics steps 1 per logic slot instead of 2/0, and a tap is seen by 2 slots as at 30.
 * Due frames get heavier and non-due frames lighter by one PhysicsWorld::Step (0x1B5818, cost never measured).
 *
 * NOT VERIFIED (host model only, tools/smoke/test_sixty_step.sh; nothing has run in the game):
 *  - ASSUMPTION: between the hold and 0x7CA1D0 nothing reads W+0x108 except the drain (the W+0x10C vcall at 0x7CA11C
 *    runs in that window), and no other thread touches it; xthread counts hook calls off the main PPU thread.
 *  - ASSUMPTION: W+0x78 stops advancing when the game-time scale is 0 (refinement ii).
 *  - ASSUMPTION: consumers poll entry +0xC inside LogicStep (the +0xC reader is not found yet); nothing but phase 1 of
 *    0x4DCB80 reads entry +8.
 *  - 0x14EBB4 / 0x14A888 (addr_map 0.99 L1-unique) has one other caller (lr 0x7EDD74 / 1.00 0x7D4218), which passes through.
 *  - The 1.00 twins: 0x7A7B80 (addr_map 0.99), 0x7AFC28 (0.85 gap-L1-dup), 0x4CF728 (0.99), 0x14A888 (0.99); call-site
 *    lrs checked in work/recomp-100 (0x7B3E18, 0x7B4088, 0x4CFCE8, 0x7B3EA8).
 *  - No in-level 60 fps scene exists on K4; [sixty] counters and drain_ms are the run-time check.
 *
 * COUNTERS: "[sixty] step=A limit=L frames=F slots=S phys/slot 0:a 1:b 2:c 3+:d held=H restore_late=R
 * stash_drop=D hold_skip=K drain_ms due p50/max nondue p50/max latch created=C seen0.. seen3+ withheld=K xthread=X" (cumulative;
 * drain_ms over the samples since the last line). seen = logic slots a latch entry was active for (active after a
 * latch call that is followed by an E8 change before the next one). frames counts PASSES of GameWorld::Update's body:
 * it loops back to 0x7C9EB0 at 0x7CA2B0 while W+0xF0 > 0.0, and every pass runs all hooks (the logic holds per pass).
 */
#include "kz3_sixty.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline uint64_t sx_r64(const kz3_sixty_mem* m, uint32_t ea)
{ return ((uint64_t)m->r32(m->u, ea) << 32) | m->r32(m->u, ea + 4); }
static inline float sx_rf(const kz3_sixty_mem* m, uint32_t ea)
{ uint32_t v = m->r32(m->u, ea); float f; memcpy(&f, &v, 4); return f; }
static inline double sx_now(const kz3_sixty_mem* m) { return m->now_ms ? m->now_ms(m->u) : 0.0; }

#define SX_MSLOTS 4
#define SX_TRACK 64
#define SX_SAMP 512
typedef struct { uint32_t M; uint64_t e8, t78; int valid; } sx_mstate;
typedef struct { uint32_t M, ptr, id; int used, act, present, aseen; uint32_t seen; uint64_t age; } sx_track;
#define SX_LG 256   /* = the entry-count bound below: every lingering entry of one call fits */
typedef struct { uint32_t e; uint32_t cnt; } sx_linger;

static struct {
    kz3_sixty_stats st;
    /* drain */
    int stash_pending; uint32_t stash_w; uint32_t stash_val;
    int armed, pre_due, defer; int32_t pre_q; double t0;
    int have_e8, bucket_open; uint64_t last_e8; uint32_t cur_bucket;
    float samp[2][SX_SAMP]; int nsamp[2];
    uint32_t world; int active;
    const void* owner;
    /* latch */
    sx_mstate ms[SX_MSLOTS]; int ms_next;
    sx_track tr[SX_TRACK]; uint64_t tr_age;
    sx_linger lg[SX_LG]; int nlg; uint32_t lg_M;
} S;

static _Thread_local char t_tok;
static int sx_on_owner(void)
{
    if (!S.owner) S.owner = &t_tok;
    if (S.owner == &t_tok) return 1;
    S.st.xthread++;
    return 0;
}

int kz3_sixty_env_parse(const char* e) { return (e && e[0] == '1' && e[1] == 0) ? 1 : 0; }   /*SX:ENV*/
int kz3_sixty_env(void)
{
    static int v = -1;
    if (v < 0) v = kz3_sixty_env_parse(getenv("KZ3_SIXTY_STEP"));
    return v;
}
int kz3_sixty_gate(int env, int limit) { return env == 1 && limit > 30; }   /*SX:GATE*/
int kz3_sixty_at(uint32_t lr, uint32_t site, int env) { return lr == site && env == 1; }   /*SX:SITE*/

void kz3_sixty_reset(void) { memset(&S, 0, sizeof S); }
uint32_t kz3_sixty_world(void) { return S.world; }
int kz3_sixty_active(void) { return S.active; }
void kz3_sixty_get_stats(kz3_sixty_stats* out) { *out = S.st; }

static void sx_restore(const kz3_sixty_mem* m)
{
    m->w32(m->u, S.stash_w + KZ3_SX_W_Q, S.stash_val);   /*SX:RESTORE*/
    S.stash_pending = 0;
}

/* The hold: W+0x78, E8, W+0x180 and W+0x108 read exactly where the game reads them next (0x7C9FF0 on). */
static void sx_hold(const kz3_sixty_mem* m, uint32_t W)
{
    uint64_t e8 = sx_r64(m, W + KZ3_SX_W_E8);
    int due = sx_r64(m, W + KZ3_SX_W_NOW) >= e8;   /*SX:DUE*/
    int32_t q = (int32_t)m->r32(m->u, W + KZ3_SX_W_Q);
    S.pre_q = q; S.pre_due = due;
    if (S.active && !due && (int32_t)m->r32(m->u, W + KZ3_SX_W_180) < 3 && q > 0) {
        S.stash_w = W; S.stash_val = (uint32_t)q; S.stash_pending = 1;
        m->w32(m->u, W + KZ3_SX_W_Q, 0);           /* r25 = 0 and 0 > 0 fails: the drain loop does not run */
        S.pre_q = 0;
        S.st.held++;
    }
    S.t0 = sx_now(m); S.armed = 1;
}

void kz3_sixty_pre_drain(const kz3_sixty_mem* m, uint32_t W, int active)
{
    if (!sx_on_owner()) return;
    if (S.stash_pending) {
        if (S.stash_w == W) { sx_restore(m); S.st.restore_late++; }   /*SX:WCHECK*/
        else { S.stash_pending = 0; S.st.stash_drop++; }
    }
    S.world = W; S.active = active; S.armed = 0; S.defer = 0;
    uint64_t e8 = sx_r64(m, W + KZ3_SX_W_E8);
    if (S.have_e8 && e8 != S.last_e8) {           /* a LogicStep ran since the last pass: close the slot's bucket */
        if (S.bucket_open) { S.st.phys_hist[S.cur_bucket > 3 ? 3 : S.cur_bucket]++; S.st.slots++; }
        S.bucket_open = 1; S.cur_bucket = 0;
    }
    S.last_e8 = e8; S.have_e8 = 1;
    S.st.frames++;
    /* 0x7C9FE4: 0x14EBB4(W+0x140) runs iff W+0x140 != 0; its listeners may change W+0x180 (and the clock): decide after it */
    if (m->r32(m->u, W + KZ3_SX_W_140) != 0) S.defer = 1; else sx_hold(m, W);   /*SX:DEFER*/
}

void kz3_sixty_after_notify(const kz3_sixty_mem* m, uint32_t W)
{
    if (!sx_on_owner() || !S.defer) return;
    S.defer = 0;
    if (W != S.world) { S.st.hold_skip++; return; }   /* r23 is not the pre hook's W: no hold this pass */
    sx_hold(m, W);
}

void kz3_sixty_post_drain(const kz3_sixty_mem* m, uint32_t W)
{
    if (!sx_on_owner()) return;
    int32_t post = (int32_t)m->r32(m->u, W + KZ3_SX_W_Q);
    if (S.stash_pending && S.stash_w == W) sx_restore(m);
    if (!S.armed || S.world != W) return;
    S.armed = 0;
    if (S.pre_q > post) S.cur_bucket += (uint32_t)(S.pre_q - post);
    int k = S.pre_due ? 0 : 1;
    if (S.nsamp[k] < SX_SAMP) S.samp[k][S.nsamp[k]++] = (float)(sx_now(m) - S.t0);
}

static sx_mstate* sx_mslot(uint32_t M)
{
    for (int i = 0; i < SX_MSLOTS; i++) if (S.ms[i].valid && S.ms[i].M == M) return &S.ms[i];  /*SX:PERM*/
    sx_mstate* s = &S.ms[S.ms_next]; S.ms_next = (S.ms_next + 1) % SX_MSLOTS;
    memset(s, 0, sizeof *s); s->M = M;
    return s;
}

/* 1 when entry e of M turned active in a latch call and no LogicStep has seen it active since (an untracked entry: 0) */
static int sx_unseen(uint32_t M, uint32_t e, uint32_t id)
{
    for (int i = 0; i < SX_TRACK; i++)
        if (S.tr[i].used && S.tr[i].M == M && S.tr[i].ptr == e && S.tr[i].id == id) return S.tr[i].act && !S.tr[i].aseen;
    return 0;
}

static void sx_finalize(sx_track* t) { S.st.seen[t->seen > 3 ? 3 : t->seen]++; t->used = 0; }

void kz3_sixty_latch_pre(const kz3_sixty_mem* m, uint32_t M, uint32_t W, int active)
{
    if (!W || !sx_on_owner()) return;
    S.nlg = 0; S.lg_M = M;
    sx_mstate* s = sx_mslot(M);
    uint64_t e8 = sx_r64(m, W + KZ3_SX_W_E8), t78 = sx_r64(m, W + KZ3_SX_W_NOW);
    int consumed = s->valid && e8 != s->e8;
    int noslot = s->valid && !consumed && t78 != s->t78;   /*SX:NOSLOT*/
    s->e8 = e8; s->t78 = t78; s->valid = 1;
    if (consumed)   /* the state after the last call was seen by a LogicStep */
        for (int i = 0; i < SX_TRACK; i++) if (S.tr[i].used && S.tr[i].M == M && S.tr[i].act) { S.tr[i].seen++; S.tr[i].aseen = 1; }
    if (!(active && noslot)) return;
    int32_t n = (int32_t)m->r32(m->u, M + KZ3_SX_M_N);
    uint32_t arr = m->r32(m->u, M + KZ3_SX_M_ARR);
    if (n <= 0 || n > 256 || !arr) return;
    for (int32_t i = 0; i < n; i++) {
        uint32_t e = m->r32(m->u, arr + 4u * (uint32_t)i);
        if (!e) continue;
        int32_t c = (int32_t)m->r32(m->u, e + KZ3_SX_E_CNT);
        if (!(sx_rf(m, e + KZ3_SX_E_HOLD) <= 0.0f) || c < 0) continue;   /* 0x4DCC0C: only +4 <= 0.0 reaches 0x4DCC20 */
        if (c <= 2) {   /*SX:WINDOW*/
            m->w32(m->u, e + KZ3_SX_E_CNT, (uint32_t)(c - 1));   /* the lifted +1 nets to zero */
            S.st.withheld++;
        } else if (m->r8(m->u, e + KZ3_SX_E_ACT) != 0 && sx_unseen(M, e, m->r32(m->u, e + KZ3_SX_E_ID)) && S.nlg < SX_LG) {   /*SX:LINGER*/
            m->w32(m->u, e + KZ3_SX_E_CNT, 1u);                  /* the lifted +1 gives 2: no clear; latch_post puts c back */
            S.lg[S.nlg].e = e; S.lg[S.nlg].cnt = (uint32_t)c; S.nlg++;
            S.st.withheld++;
        }
    }
}

void kz3_sixty_latch_post(const kz3_sixty_mem* m, uint32_t M, uint32_t W)
{
    if (!W || !sx_on_owner()) return;
    int32_t n = (int32_t)m->r32(m->u, M + KZ3_SX_M_N);
    uint32_t arr = m->r32(m->u, M + KZ3_SX_M_ARR);
    if (n < 0 || n > 256 || (n && !arr)) n = 0;
    if (S.lg_M == M) {   /* withheld lingering entries: their own +8 back, only if still listed (not freed by phase 3) */
        for (int i = 0; i < S.nlg; i++)
            for (int32_t j = 0; j < n; j++)
                if (m->r32(m->u, arr + 4u * (uint32_t)j) == S.lg[i].e) { m->w32(m->u, S.lg[i].e + KZ3_SX_E_CNT, S.lg[i].cnt); break; }   /*SX:LGBACK*/
    }
    S.nlg = 0;
    for (int i = 0; i < SX_TRACK; i++) if (S.tr[i].used && S.tr[i].M == M) S.tr[i].present = 0;
    for (int32_t j = 0; j < n; j++) {
        uint32_t e = m->r32(m->u, arr + 4u * (uint32_t)j);
        if (!e) continue;
        uint32_t id = m->r32(m->u, e + KZ3_SX_E_ID);
        int act = m->r8(m->u, e + KZ3_SX_E_ACT) != 0;
        sx_track* t = NULL;
        for (int i = 0; i < SX_TRACK && !t; i++)
            if (S.tr[i].used && S.tr[i].M == M && S.tr[i].ptr == e && S.tr[i].id == id) t = &S.tr[i];
        if (!t) {   /* new entry: a free slot, else the oldest (finalized) */
            for (int i = 0; i < SX_TRACK && !t; i++) if (!S.tr[i].used) t = &S.tr[i];
            if (!t) { t = &S.tr[0]; for (int i = 1; i < SX_TRACK; i++) if (S.tr[i].age < t->age) t = &S.tr[i]; sx_finalize(t); }
            memset(t, 0, sizeof *t); t->used = 1; t->M = M; t->ptr = e; t->id = id; t->age = ++S.tr_age;
            S.st.latch_created++;
        }
        if (act && !t->act) t->aseen = 0;   /* a new activation (creation, or 0x4DCD04 on an inactive entry) */
        t->present = 1; t->act = act;
    }
    for (int i = 0; i < SX_TRACK; i++) if (S.tr[i].used && S.tr[i].M == M && !S.tr[i].present) sx_finalize(&S.tr[i]);
}

static int sx_fcmp(const void* a, const void* b) { float x = *(const float*)a, y = *(const float*)b; return (x > y) - (x < y); }
static void sx_p50max(int k, float* p50, float* mx)
{
    int n = S.nsamp[k]; *p50 = *mx = 0.0f;
    if (!n) return;
    qsort(S.samp[k], (size_t)n, sizeof(float), sx_fcmp);
    *p50 = S.samp[k][n / 2]; *mx = S.samp[k][n - 1];
}

int kz3_sixty_report(char* buf, size_t n, int active, int limit)
{
    float dp, dm, np, nm;
    sx_p50max(0, &dp, &dm); sx_p50max(1, &np, &nm);
    S.nsamp[0] = S.nsamp[1] = 0;
    const kz3_sixty_stats* s = &S.st;
    return snprintf(buf, n, "[sixty] step=%d limit=%d frames=%llu slots=%llu phys/slot 0:%llu 1:%llu 2:%llu 3+:%llu held=%llu"
                    " restore_late=%llu stash_drop=%llu hold_skip=%llu drain_ms due %.3f/%.3f nondue %.3f/%.3f latch created=%llu seen0=%llu seen1=%llu"
                    " seen2=%llu seen3+=%llu withheld=%llu xthread=%llu",
                    active, limit, (unsigned long long)s->frames, (unsigned long long)s->slots,
                    (unsigned long long)s->phys_hist[0], (unsigned long long)s->phys_hist[1], (unsigned long long)s->phys_hist[2],
                    (unsigned long long)s->phys_hist[3], (unsigned long long)s->held, (unsigned long long)s->restore_late,
                    (unsigned long long)s->stash_drop, (unsigned long long)s->hold_skip,
                    dp, dm, np, nm, (unsigned long long)s->latch_created, (unsigned long long)s->seen[0],
                    (unsigned long long)s->seen[1], (unsigned long long)s->seen[2], (unsigned long long)s->seen[3],
                    (unsigned long long)s->withheld, (unsigned long long)s->xthread);
}
