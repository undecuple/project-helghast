/* kz3_gpost_e36.h -- GPU post E3-6 wiring, PPU side (branch fps/gpost-wire; runtime half: patch 2295, libs/video/rsx_gpost_e36.h).
 *
 * KZ3_GPU_POST_STEPS (hex, bit n = post-graph step Sn; unset = 0xBFC0 on 1.14, off on 1.00; =0 is off) now has an executor for the steps S6..S15
 * (DepthToFuzzy, the two blurs, Modulate, the idx3 zero, the Upsample add, MotionBlur / its zero, DoF). Where
 * the intercept is the wrapper of the batch runner (1.14 @0x0020C010, 1.00 @0x002006C0) now
 *   1. identifies the list (kz3_gpost_identify) and parses the command lists of the wanted S6..S15 batches (kz3_e36_prepare),
 *   2. keeps the steps whose result the SPU chain would not see out of order (the dependency model below),
 *   3. runs them on the D3D12 device BEFORE the lifted runner (inputs idx1/3/5/7 are in guest memory by then: the 0x4A write-back
 *      and the user-command drain precede the 0xEB00 handler that calls the runner), writing the same bytes the SPU jobs would
 *      write into guest idx2/3/4/5, and only then zeroes those batches' masks, so the SPU job for them is not queued,
 *   4. verify mode (KZ3_GPU_POST_VERIFY=1): masks stay (the SPU runs everything), the GPU chain runs into private surfaces and
 *      the runtime compares EVERY surface the claim wrote, at the composite where the SPU chain is complete: a surface whose last
 *      running writer is claimed is compared with the GPU result (kz3_e36_verify_words: VFINAL), the inputs the claim only read are
 *      compared with what the GPU was given when no running step writes them (VRUNWR). Works for any claimed subset; a surface a
 *      later SPU step rewrites cannot be compared end to end and is counted as not compared (runtime header, rsx_e36_verify_plan).
 * A step that cannot be claimed (list mismatch, parse reject, a conflicting earlier step stays on the SPU) just runs on the SPU:
 * that is always correct, only slower.
 *
 * Pure C over the kz3_gpost_mem accessor, so the host test (tools/gpost/test_gpost_wire.sh) drives it over a fake guest memory.
 */
#ifndef KZ3_GPOST_E36_WIRE_H
#define KZ3_GPOST_E36_WIRE_H
#include "kz3_gpost.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* bit n = step Sn, n = 6..15 */
#define KZ3_E36_STEPS (0x3FFull << 6)

/* the job words handed to the runtime (rsx_live_draw_gpost_e36_run); the same order as RSX_E36_W_* in the runtime header
 * (patch 2295), which test_gpost_wire.sh checks word for word */
enum {
    KZ3_E36_W_MODE,   /* 1 claim (results written to guest memory), 2 verify (results private, idx3 compared at the composite) */
    KZ3_E36_W_STEPS,  /* bit n = Sn to run on the GPU */
    KZ3_E36_W_S,      /* the final feature word of the viewport (item+0x258): the S9 / S14 predicates */
    KZ3_E36_W_P0,     /* S6 parameter block vp+0x450: p0, p1 as the numeric (big-endian read) float bits */
    KZ3_E36_W_P1,
    KZ3_E36_W_GAIN,   /* gpost_s6_gain(p2), host order bits (the shader takes the finished gain) */
    KZ3_E36_W_K0,     /* S8 Modulate vp+0x460: four float bit patterns */
    KZ3_E36_W_K1,
    KZ3_E36_W_K2,
    KZ3_E36_W_K3,
    KZ3_E36_W_VFINAL, /* verify: bit b (KZ3_E36_BUF_*) = the last step that runs this frame and writes buffer b is claimed */
    KZ3_E36_W_VRUNWR, /* verify: bit b = some step that runs this frame writes buffer b */
    KZ3_E36_W_FRAME,
    KZ3_E36_W_IDX0,   /* EA of idx0: the composite's bind of it is where verify compares the surfaces */
    KZ3_E36_W_EA,     /* 6 x { EA, pitch in bytes } for idx1, idx2, idx3, idx4, idx5, idx7 (in that order) */
    KZ3_E36_W_N = KZ3_E36_W_EA + 12
};
enum { KZ3_E36_BUF_IDX1, KZ3_E36_BUF_IDX2, KZ3_E36_BUF_IDX3, KZ3_E36_BUF_IDX4, KZ3_E36_BUF_IDX5, KZ3_E36_BUF_IDX7, KZ3_E36_NBUF };
/* guest surface table index of each buffer, and the sizes the claim requires */
extern const uint8_t kz3_e36_surf_of_buf[KZ3_E36_NBUF];

/* why a wanted batch did not fit its row of the shape table (kz3_e36_why_format), per seq; code 0 = fits */
enum { KZ3_E36_W_FITS, KZ3_E36_W_PARSE, KZ3_E36_W_JOB, KZ3_E36_W_NIN, KZ3_E36_W_IN0, KZ3_E36_W_IN1, KZ3_E36_W_DST, KZ3_E36_W_RMW, KZ3_E36_W_BPP,
       KZ3_E36_W_NROW, KZ3_E36_W_NCAP, KZ3_E36_W_N_ };
typedef struct {
    uint8_t code, p2rej, job, exp_job, nin, rmw, bpp;
    int8_t in0, in1, exp_in0, exp_in1, exp_rmw;
    uint32_t dst_ea, exp_dst_ea;
    uint32_t in0_ea, in1_ea; /* first element EA of the first / second input list (0: no such input) */
} kz3_e36_why;

typedef struct {
    uint32_t w[KZ3_E36_W_N];
    uint64_t claim;  /* steps (bit n) the GPU runs */
    uint64_t wanted; /* wanted & running & parsed, before the dependency rule */
    uint32_t nclaimed_batches;
    /* where prepare read the S6 / S8 parameter blocks (EA of element 0, 0 = not read) and what it captured, for the verify
     * diagnostic that re-reads them later (the SPU jobs read the blocks when they run, prepare at the 0xEB00 handler) */
    uint32_t s6_ea, s8_ea, s6_words[3], s8_words[4];
    /* KZ3_GPU_POST_CAPTURE address check: the surface table's EA and pitch per buffer (what verify reads as the SPU result), EA of idx0, and the
     * destination EA of the last parsed batch of each step S6..S15 (dst_ea[seq], 0 = not parsed). Filled whether or not the job is claimed. */
    uint32_t surf_ea[KZ3_E36_NBUF], surf_pitch[KZ3_E36_NBUF], idx0_ea, dst_ea[16];
    /* verify only (mode 2): the running steps whose batches the wrapper holds (mask 0 for this runner call, restored after it) so the SPU's idx3 /
     * idx5 / idx2 survive to the compare point (kz3_e36_hold_set; idx3: KZ3_E36_IDX3_ALIAS). 0 in claim mode. */
    uint64_t hold;
    kz3_e36_why why[16]; /* by seq 6..15: the shape-table test of each parsed wanted step */
} kz3_e36_job;

/* idx3's memory is reused by the bloom pyramid. The renderer's surface allocator (1.14 @0x002065F0; 1.00 @0x001FACA8) places idx0..idx10
 * back to back, then at @0x00206A40..0x00206A7C sets its cursor to idx3's EA (lwz r5,0xC00(r28) = record idx3 +0) and lays idx11 (record
 * +0x10A0) and idx12 (+0x1134), 320x180 x 8 B each = 921,600 B = idx3's size, there through 0x001D8C10 (stw *cursor -> rec+0 @0x001D8CD0);
 * idx13/14 go to idx6's memory the same way (+0xDBC), idx15..20 to idx8/9/10. So after S15 (idx3's last reader) the bloom steps that write
 * idx11 or idx12 rewrite idx3's bytes: S17 BloomCapture -> 11, S18 blur 11 (temp 12), S21 Modulate (one of its batches is 11), S22 Upsample
 * add (the last one 13 -> 11). At the composite idx3's memory holds u16 big-endian pyramid pixels (bytes 0 and 2 of each 4 zero, frame 600 of
 * run gw-cap2-0x7C0), not the S10 result. */
#define KZ3_E36_IDX3_ALIAS ((1ull << 17) | (1ull << 18) | (1ull << 21) | (1ull << 22))

/* verify only: the running steps after S15 to hold for this runner call so the SPU's copies of idx3, idx5 and idx2 survive to the compare point
 * (late writers of a surface the claim writes; see the definition) */
uint64_t kz3_e36_hold_set(uint64_t claim, uint64_t running);

/* verify hold: zero the masks of the batches of `hold` (seq bits) in the identified list `p` and save them; release puts them back. The SPU
 * runner then skips those batches for this call (the same mechanism as kz3_gpost_begin / kz3_gpost_end). */
uint32_t kz3_e36_hold_apply(const kz3_gpost_mem* m, const kz3_gpost_plan* p, uint64_t hold, kz3_gpost_saved* sv);
void kz3_e36_hold_release(const kz3_gpost_mem* m, kz3_gpost_saved* sv);

/* reject reasons of kz3_e36_prepare (counted per frame by the caller; [gpost-e36] lines) */
typedef enum {
    KZ3_E36_R_OK = 0,
    KZ3_E36_R_NOMATCH,  /* the list is not the expected 720p chain (kz3_gpost_identify) */
    KZ3_E36_R_S0X100,   /* the feature word lacks 0x100 (no final composite chain) */
    KZ3_E36_R_NOSURF,   /* surface table unreadable or a surface has other geometry than 640x360 / 320x180 x 4 B */
    KZ3_E36_R_PARSE,    /* a wanted step's command lists were rejected, or its shape differs from the table */
    KZ3_E36_R_DEP,      /* every wanted step conflicts with an earlier step that stays on the SPU */
    KZ3_E36_R_NONE,     /* nothing wanted in S6..S15 runs this frame (predicate) */
    KZ3_E36_R_N
} kz3_e36_reason;
const char* kz3_e36_reason_name(kz3_e36_reason r);
/* one text line for step `seq` of a prepared job: fits its row, or which test failed with the found and the expected values */
int kz3_e36_why_format(const kz3_e36_job* job, int seq, char* out, size_t n);

/* The dependency model. Steps in sequence order read and write the surfaces below. A step may move to the GPU (run BEFORE the
 * whole SPU chain) only when no earlier step that still runs on the SPU touches a surface it touches with a write on either side
 * (RAW, WAR, WAW): that step would then execute after it. `valid` = steps whose parse is ok, `running` = steps whose runner
 * predicate holds this frame (an earlier step that does not run conflicts with nothing). Returns the claimable set. */
uint64_t kz3_e36_closure(uint64_t want, uint64_t valid, uint64_t running);
/* surfaces read / written by step n (bit i = kz3_e36 buffer i, or tmp as bit 6), for the host test */
uint32_t kz3_e36_reads(int n);
uint32_t kz3_e36_writes(int n);

/* Verify words (bit b = buffer b, KZ3_E36_BUF_*): vfinal = buffers whose last running writer (sequence order, `running` = steps
 * whose runner predicate holds this frame) is in `claim`, so the GPU's private result is the SPU chain's end state; vrunwr =
 * buffers some running step writes. */
#define KZ3_E36_LAST_SEQ 36 /* `running` covers S6..S36: the late writers of idx2/4/5 decide what the chain's end state is */
void kz3_e36_verify_words(uint64_t claim, uint64_t running, uint32_t* vfinal, uint32_t* vrunwr);

/* gpost_s6_gain (tools/gpost/e36.c): fm(fm(p2,255),1/256) with the SPU float multiply */
uint32_t kz3_e36_s6_gain(uint32_t p2);

/* Parse the wanted S6..S15 batches (read only; `scratch` is overwritten) and build the job. Returns the reason the claim is empty,
 * or KZ3_E36_R_OK with job->claim != 0. mode = 1 claim, 2 verify. */
kz3_e36_reason kz3_e36_prepare(const kz3_gpost_mem* m, kz3_gpost_build build, uint32_t item, uint32_t renderer, uint64_t want,
                               int mode, kz3_gpost_plan* scratch, kz3_e36_job* job);

#ifdef __cplusplus
}
#endif
#endif
