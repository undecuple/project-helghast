/* kz3_gpost_e36.c -- GPU post E3-6 wiring, PPU side. See kz3_gpost_e36.h. Pure C, no host memory access of its own. */
#include "kz3_gpost_e36.h"
#include "spu_helpers.h"
#include <stdio.h>
#include <string.h>

const uint8_t kz3_e36_surf_of_buf[KZ3_E36_NBUF] = {1, 2, 3, 4, 5, 7};

const char* kz3_e36_reason_name(kz3_e36_reason r)
{
    static const char* const n[KZ3_E36_R_N] = {"ok", "nomatch", "s0x100", "nosurf", "parse", "dep", "none"};
    return (unsigned)r < KZ3_E36_R_N ? n[r] : "?";
}

/* ---- the dependency model --------------------------------------------------------------------------------------------------
 * bit i = buffer i (idx1 idx2 idx3 idx4 idx5 idx7). The blur temp surface (guest idx6) is not listed: each blur step writes it
 * before it reads it, so two steps never exchange data through it. ASSUMPTION: S7 and S11 use a scratch surface that no other
 * step reads (the RE notes s.1 table: "6 | SPU temp"); the GPU keeps its own temp and leaves guest idx6 alone. */
#define B1 (1u << KZ3_E36_BUF_IDX1)
#define B2 (1u << KZ3_E36_BUF_IDX2)
#define B3 (1u << KZ3_E36_BUF_IDX3)
#define B4 (1u << KZ3_E36_BUF_IDX4)
#define B5 (1u << KZ3_E36_BUF_IDX5)
#define B7 (1u << KZ3_E36_BUF_IDX7)

static const struct {
    uint8_t seq;
    uint32_t rd, wr;
} k_acc[] = {
    {6, B7, B4},           {7, B4, B4},  {8, B4, B4},  {9, 0, B3},       {10, B4 | B3, B3},
    {11, B5, B5},          {12, B5, B2}, {13, B1 | B2, B2}, {14, 0, B2}, {15, B1 | B3 | B2, B2},
};

uint32_t kz3_e36_reads(int n)
{
    for (unsigned i = 0; i < sizeof k_acc / sizeof k_acc[0]; i++)
        if (k_acc[i].seq == n) return k_acc[i].rd;
    return 0;
}
uint32_t kz3_e36_writes(int n)
{
    for (unsigned i = 0; i < sizeof k_acc / sizeof k_acc[0]; i++)
        if (k_acc[i].seq == n) return k_acc[i].wr;
    return 0;
}

uint64_t kz3_e36_closure(uint64_t want, uint64_t valid, uint64_t running)
{
    uint64_t claim = 0, stays = 0; /* stays: running steps that run on the SPU */
    for (int n = 6; n <= 15; n++) {
        const uint64_t bit = 1ull << n;
        if (!(running & bit)) continue;
        int ok = (want & bit) && (valid & bit);
        const uint32_t rd = kz3_e36_reads(n), wr = kz3_e36_writes(n);
        for (int j = 6; j < n && ok; j++) {
            if (!(stays & (1ull << j))) continue;
            if ((kz3_e36_writes(j) & (rd | wr)) || (kz3_e36_reads(j) & wr)) ok = 0;
        }
        if (ok) claim |= bit;
        else stays |= bit;
    }
    return claim;
}

/* Steps after S15 that write one of the six buffers (the RE notes s.1.3: S16 Downsample 1 -> 4, S23 BloomIntegrate
 * 11 -> 5, S28 Zero -> 5, S30 Upsample 8 -> 5, S31 ILRSharp 9 -> 5, S32 Upsample 5 -> 2, S33 Vignette 2 in place; and through the
 * idx11/idx12 alias of idx3's memory, KZ3_E36_IDX3_ALIAS: S17, S18, S21, S22 write idx3's bytes). They never run on the GPU, so each one
 * that runs makes the buffer's SPU end state differ from a claimed step's result: the first in-game verify compared idx4 and
 * idx5 with the chain's END state, which S16 and S23..S31 had overwritten, and the frame-600 capture idx3 with the bloom
 * pyramid that S17..S22 had written over it. */
static uint32_t late_writes(int n)
{
    switch (n) {
    case 17: case 18: case 21: case 22: return B3;
    case 16: return B4;
    case 23: case 28: case 30: case 31: return B5;
    case 32: case 33: return B2;
    default: return 0;
    }
}

/* Verify hold: the running steps that rewrite a surface a claimed step wrote after its last claimed writer, and that the verify frame can do without
 * (the SPU runner just skips their batches for this call): the unclaimed S6..S15 writers of idx2 / idx3 / idx5 after it (S15 after a claimed S13, S10
 * after a claimed S9) and the steps after S15. idx3 (S17/S18/S21/S22, the bloom pyramid in its memory), idx5 (S23 BloomIntegrate,
 * S28 Zero, S30 Upsample add, S31 ILRSharp) and idx2 (S32 Upsample over, S33 Vignette) are held when the claim writes them, so the SPU's copy at the
 * compare point is the S10 / S11 / S15 result and can be compared. idx4 is NOT held: S16 rewrites it, but S11 (blur, 'temp 4' in
 * the RE notes s.1.3) may use the guest idx4 as its scratch, so the SPU's idx4 would differ from S8's result for a reason that is
 * not the GPU's. Verify mode only; claim mode never holds anything. */
uint64_t kz3_e36_hold_set(uint64_t claim, uint64_t running)
{
    uint64_t hold = 0;
    for (int b = 0; b < KZ3_E36_NBUF; b++) {
        const uint32_t bit = 1u << b;
        if (!(bit & (B2 | B3 | B5))) continue;
        int lw = -1; /* the last claimed writer of the surface among S6..S15 */
        for (int n = 6; n <= 15; n++)
            if (((claim >> n) & 1) && (kz3_e36_writes(n) & bit)) lw = n;
        if (lw < 0) continue;
        /* running writers that stay on the SPU after it: the unclaimed S6..S15 steps (S15 DoF over idx2 after a claimed S13, S10 after a claimed S9)
         * and the late writers after S15 */
        for (int n = lw + 1; n <= 15; n++)
            if (((running >> n) & 1) && !((claim >> n) & 1) && (kz3_e36_writes(n) & bit)) hold |= 1ull << n;
        for (int n = 16; n <= KZ3_E36_LAST_SEQ; n++)
            if (((running >> n) & 1) && (late_writes(n) & bit)) hold |= 1ull << n;
    }
    return hold;
}

void kz3_e36_verify_words(uint64_t claim, uint64_t running, uint32_t* vfinal, uint32_t* vrunwr)
{
    uint32_t fin = 0, wr = 0;
    for (int b = 0; b < KZ3_E36_NBUF; b++) {
        int last = -1;
        for (int n = 6; n <= KZ3_E36_LAST_SEQ; n++)
            if (((running >> n) & 1) && (((n <= 15 ? kz3_e36_writes(n) : late_writes(n)) >> b) & 1)) last = n;
        if (last < 0) continue;
        wr |= 1u << b;
        if ((claim >> last) & 1) fin |= 1u << b;
    }
    *vfinal = fin;
    *vrunwr = wr;
}

uint32_t kz3_e36_s6_gain(uint32_t p2)
{
    /* spu__fm_lane is the per-lane FM that spu_fm_ref is built from (tools/gpost/e36.c); the _ref helpers are not in the
     * patched toolkit the game builds against (patch 1000), so the lane form keeps one definition for both. */
    return spu__fm_lane(spu__fm_lane(p2, 0x437f0000u), /* 255 */
                        0x3b800000u);                  /* 1/256 */
}

/* ---- expected batch shapes -------------------------------------------------------------------------------------------------
 * One row per batch of S6..S15 in list order. in0/in1: the surface table index the first / second input list must map to
 * (-1: no such input, -2: not checked); dst: the surface the batch's destination EA must equal (-2: not checked); rmw: -1 not
 * checked. The rows are the per-step table of the post chain; the blur temp is
 * not checked. ASSUMPTION until the first run's [gpost-e36] reject line: input/destination order of every row (the lifted
 * runner's list was only matched by job id and masks so far). A row that does not hold rejects the step, which then runs on the
 * SPU: wrong guesses cost speed, not correctness. */
enum { J_DOF = 24, J_FUZZ = 25, J_HBLUR = 28, J_MOD = 31, J_MB = 32, J_UP = 33, J_VBLUR = 34, J_ZERO = 37 };
static const struct {
    uint8_t seq, job;
    int8_t in0, in1, dst, rmw;
} k_rows[] = {
    {6, J_FUZZ, 7, -1, 4, -1},   {7, J_HBLUR, 4, -1, -2, -1}, {7, J_VBLUR, -2, -1, 4, -1},
    {8, J_MOD, 4, -1, 4, -1},    {9, J_ZERO, -1, -1, 3, -1},  {10, J_UP, 4, -1, 3, 1},
    {11, J_HBLUR, 5, -1, -2, -1}, {11, J_VBLUR, -2, -1, 5, -1}, {11, J_HBLUR, 5, -1, -2, -1},
    {11, J_VBLUR, -2, -1, 5, -1}, {12, J_UP, 5, -1, 2, 0},    {13, J_MB, 1, 2, 2, -1},
    {14, J_ZERO, -1, -1, 2, -1}, {15, J_DOF, 1, 3, 2, 1},
};

static int geometry_ok(const kz3_gpost_p2* q)
{
    if (!q->surf_valid) return 0;
    for (int b = 0; b < KZ3_E36_NBUF; b++) {
        const uint32_t* s = q->surf[kz3_e36_surf_of_buf[b]];
        const uint32_t w = b <= KZ3_E36_BUF_IDX3 ? 640u : 320u, h = b <= KZ3_E36_BUF_IDX3 ? 360u : 180u;
        if (s[1] != w || s[2] != h || s[6] != 4u || s[3] < w * 4u || !s[0] || (s[0] & 0xF) || s[0] < KZ3_GPOST_EA_LO ||
            s[0] >= KZ3_GPOST_EA_HI || (uint64_t)s[3] * h > KZ3_GPOST_EA_HI - s[0])
            return 0;
    }
    return 1;
}

/* why a batch does not fit its row (0 = it fits): the first failing test of row_ok, in its order */
static int row_why(const kz3_gpost_p2* q, const kz3_gpost_pstep* st, int k)
{
    const int in0 = k_rows[k].in0, in1 = k_rows[k].in1, dst = k_rows[k].dst;
    if (!st->ok) return KZ3_E36_W_PARSE;
    if (st->job != k_rows[k].job) return KZ3_E36_W_JOB;
    const int nin = in0 == -1 ? 0 : (in1 == -1 ? 1 : 2);
    if (st->nin != nin) return KZ3_E36_W_NIN;
    if (in0 >= 0 && st->in[0].surf != in0) return KZ3_E36_W_IN0;
    if (in1 >= 0 && st->in[1].surf != in1) return KZ3_E36_W_IN1;
    if (dst >= 0 && st->dst_ea != q->surf[dst][0]) return KZ3_E36_W_DST;
    if (k_rows[k].rmw >= 0 && st->rmw != k_rows[k].rmw) return KZ3_E36_W_RMW;
    if (st->bpp != 4u) return KZ3_E36_W_BPP;
    return 0;
}

static void row_note(kz3_e36_job* job, const kz3_gpost_p2* q, const kz3_gpost_pstep* st, int k, int seq)
{
    kz3_e36_why* w = &job->why[seq];
    w->code = (uint8_t)row_why(q, st, k);
    w->p2rej = st->rej;
    w->job = st->job;
    w->exp_job = k_rows[k].job;
    w->nin = st->nin;
    w->exp_in0 = k_rows[k].in0;
    w->exp_in1 = k_rows[k].in1;
    w->in0 = st->nin > 0 ? st->in[0].surf : -9;
    w->in1 = st->nin > 1 ? st->in[1].surf : -9;
    w->rmw = st->rmw;
    w->exp_rmw = k_rows[k].rmw;
    w->bpp = st->bpp;
    w->dst_ea = st->dst_ea;
    w->in0_ea = st->nin > 0 ? st->in[0].first_ea : 0;
    w->in1_ea = st->nin > 1 ? st->in[1].first_ea : 0;
    w->exp_dst_ea = k_rows[k].dst >= 0 ? q->surf[k_rows[k].dst][0] : 0;
}

int kz3_e36_why_format(const kz3_e36_job* job, int seq, char* out, size_t n)
{
    static const char* const nm[KZ3_E36_W_N_] = {"fits", "parse", "job", "nin", "in0", "in1", "dst", "rmw", "bpp", "nrow", "ncap"};
    const kz3_e36_why* w = &job->why[seq];
    if (!w->code && !((job->wanted >> seq) & 1)) return snprintf(out, n, "S%d not wanted (does not run this frame or not in STEPS)", seq);
    if (!w->code) return snprintf(out, n, "S%d fits its row", seq);
    return snprintf(out, n,
                    "S%d rejected: %s (p2 reject %s) job %u (row %u) nin %u in0 surf %d (row %d) in1 surf %d (row %d) rmw %u (row %d) bpp %u dst 0x%08X (surface table 0x%08X) in0 ea 0x%08X in1 ea 0x%08X", seq,
                    w->code < KZ3_E36_W_N_ ? nm[w->code] : "?", kz3_gpost_rej_name((kz3_gpost_rej)w->p2rej), w->job, w->exp_job, w->nin, w->in0, w->exp_in0, w->in1, w->exp_in1,
                    w->rmw, w->exp_rmw, w->bpp, w->dst_ea, w->exp_dst_ea, w->in0_ea, w->in1_ea);
}

kz3_e36_reason kz3_e36_prepare(const kz3_gpost_mem* m, kz3_gpost_build build, uint32_t item, uint32_t renderer, uint64_t want,
                               int mode, kz3_gpost_plan* p, kz3_e36_job* job)
{
    memset(job, 0, sizeof *job);
    want &= KZ3_E36_STEPS;
    p->p2.blob_used = 0;
    kz3_gpost_identify(m, build, item, renderer, p);
    if (!p->match) return KZ3_E36_R_NOMATCH;
    if ((p->S & 0x100) == 0) return KZ3_E36_R_S0X100;
    uint64_t running = 0;
    for (uint32_t i = 0; i < p->nb; i++)
        if (p->b[i].seq >= 6 && p->b[i].seq <= KZ3_E36_LAST_SEQ && p->b[i].runs) running |= 1ull << p->b[i].seq;
    job->wanted = want & running;
    if (!job->wanted) return KZ3_E36_R_NONE;
    kz3_gpost_read_surfaces(m, p);
    if (!geometry_ok(&p->p2)) return KZ3_E36_R_NOSURF;
    for (int b = 0; b < KZ3_E36_NBUF; b++) {
        job->surf_ea[b] = p->p2.surf[kz3_e36_surf_of_buf[b]][0];
        job->surf_pitch[b] = p->p2.surf[kz3_e36_surf_of_buf[b]][3];
    }
    job->idx0_ea = p->p2.surf[0][0];

    /* parse every running batch of S6..S15 (not only the wanted ones: the model needs to know an earlier step's shape only
     * through `running`, but the parameter blocks are read for the wanted ones) */
    uint64_t valid = 0, bad = 0;
    unsigned row = 0;
    const kz3_gpost_pstep* sv6 = NULL;
    const kz3_gpost_pstep* sv8 = NULL;
    static kz3_gpost_pstep st[16];
    unsigned nst = 0;
    for (uint32_t i = 0; i < p->nb; i++) {
        const uint8_t seq = p->b[i].seq;
        if (seq < 6 || seq > 15) continue;
        const int wanted = (job->wanted >> seq) & 1;
        /* walk the row table in step with the list: rows of one seq come in list order */
        while (row < sizeof k_rows / sizeof k_rows[0] && k_rows[row].seq != seq) row++;
        if (row >= sizeof k_rows / sizeof k_rows[0]) { bad |= 1ull << seq; job->why[seq].code = KZ3_E36_W_NROW; continue; }
        if (!wanted) { if (k_rows[row].seq == seq) row++; continue; }
        if (nst >= 16) { bad |= 1ull << seq; job->why[seq].code = KZ3_E36_W_NCAP; continue; }
        kz3_gpost_pstep* s = &st[nst++];
        kz3_gpost_p2_parse(m, build, p, i, s);
        job->dst_ea[seq] = s->dst_ea;
        row_note(job, &p->p2, s, (int)row, seq);
        if (job->why[seq].code) bad |= 1ull << seq;
        else if (seq == 6) sv6 = s;
        else if (seq == 8) sv8 = s;
        row++;
    }
    valid = job->wanted & ~bad;
    /* S6 and S8 need their parameter block (numeric words) */
    if ((valid >> 6) & 1) {
        const uint32_t* b = sv6 ? kz3_gpost_p2_block(p, &sv6->pe[0]) : NULL;
        if (!b || sv6->pe[0].copied < 12) valid &= ~(1ull << 6);
        else {
            job->w[KZ3_E36_W_P0] = b[0];
            job->w[KZ3_E36_W_P1] = b[1];
            job->w[KZ3_E36_W_GAIN] = kz3_e36_s6_gain(b[2]);
            job->s6_ea = sv6->pe[0].ea;
            for (int k = 0; k < 3; k++) job->s6_words[k] = b[k];
        }
    }
    if ((valid >> 8) & 1) {
        const uint32_t* b = sv8 ? kz3_gpost_p2_block(p, &sv8->pe[0]) : NULL;
        if (!b || sv8->pe[0].copied < 16) valid &= ~(1ull << 8);
        else
        {
            job->s8_ea = sv8->pe[0].ea;
            for (int k = 0; k < 4; k++) job->w[KZ3_E36_W_K0 + k] = job->s8_words[k] = b[k];
        }
    }
    if (!valid) return KZ3_E36_R_PARSE;
    job->claim = kz3_e36_closure(want, valid, running);
    if (!job->claim) return KZ3_E36_R_DEP;

    job->w[KZ3_E36_W_MODE] = (uint32_t)mode;
    job->w[KZ3_E36_W_STEPS] = (uint32_t)(job->claim >> 6) << 6; /* bits 6..15 fit 32 bits */
    job->w[KZ3_E36_W_S] = p->S;
    job->w[KZ3_E36_W_FRAME] = p->frame;
    job->w[KZ3_E36_W_IDX0] = p->p2.surf[0][0];
    /* verify: with a writer of idx3 claimed, the bloom batches that reuse idx3's memory are held for this runner call, so the compare point
     * sees the SPU's S10 result; they do not count as running for the verify words (claim mode never holds anything) */
    job->hold = mode == 2 ? kz3_e36_hold_set(job->claim, running) : 0;
    kz3_e36_verify_words(job->claim, running & ~job->hold, &job->w[KZ3_E36_W_VFINAL], &job->w[KZ3_E36_W_VRUNWR]);
    for (int b = 0; b < KZ3_E36_NBUF; b++) {
        const uint32_t* s = p->p2.surf[kz3_e36_surf_of_buf[b]];
        job->w[KZ3_E36_W_EA + 2 * b] = s[0];
        job->w[KZ3_E36_W_EA + 2 * b + 1] = s[3];
    }
    for (uint32_t i = 0; i < p->nb; i++)
        if (p->b[i].seq >= 6 && p->b[i].seq <= 15 && ((job->claim >> p->b[i].seq) & 1)) job->nclaimed_batches++;
    return KZ3_E36_R_OK;
}

uint32_t kz3_e36_hold_apply(const kz3_gpost_mem* m, const kz3_gpost_plan* p, uint64_t hold, kz3_gpost_saved* sv)
{
    sv->n = 0;
    if (!hold) return 0;
    for (uint32_t i = 0; i < p->nb && sv->n < KZ3_GPOST_MAXB; i++) {
        const kz3_gpost_batch* b = &p->b[i];
        if (!((hold >> b->seq) & 1) || !b->runs) continue;
        sv->ea[sv->n] = b->ea;
        sv->mask[sv->n] = b->mask;
        sv->n++;
        m->w32(m->u, b->ea + KZ3_GPOST_B_MASK, 0);
    }
    return sv->n;
}

void kz3_e36_hold_release(const kz3_gpost_mem* m, kz3_gpost_saved* sv)
{
    for (uint32_t i = 0; i < sv->n; i++) m->w32(m->u, sv->ea[i] + KZ3_GPOST_B_MASK, sv->mask[i]);
    sv->n = 0;
}
