/* KZ3_SIXTY_STEP: physics drain on due frames + input latch counted in logic slots (header; see kz3_sixty.c).
 * Pure state functions over guest memory: the PPU override wrappers (port/spu/kz3_ppu_overrides.cpp) call them with
 * vm_read32/vm_write32 accessors, the host test (tools/smoke/test_sixty_step.c) with a fake big-endian memory. */
#ifndef KZ3_SIXTY_H
#define KZ3_SIXTY_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct kz3_sixty_mem {
    void* u;
    uint32_t (*r32)(void* u, uint32_t ea);            /* big-endian guest word */
    void     (*w32)(void* u, uint32_t ea, uint32_t v);
    uint8_t  (*r8)(void* u, uint32_t ea);
    double   (*now_ms)(void* u);                      /* NULL: no drain timing */
} kz3_sixty_mem;

/* GameWorld (W) and InputMap (M) offsets, 1.00 and 1.14 alike (the RE notes, design wf-1124 item 2/3). */
enum {
    KZ3_SX_W_NOW = 0x78,    /* u64 game clock (timebase) */
    KZ3_SX_W_E8 = 0xE8,     /* u64 next logic-slot target */
    KZ3_SX_W_E5 = 0xE5,     /* u8 full/half slot toggle */
    KZ3_SX_W_Q = 0x108,     /* s32 queued physics steps */
    KZ3_SX_W_140 = 0x140,   /* u32 listener list; 0x14EBB4 (1.00 0x14A888) runs on it iff != 0 */
    KZ3_SX_W_180 = 0x180,   /* s32 update mode; >= 3 skips the drain and the logic step */
    KZ3_SX_M_N = 0xC,       /* s32 latch entry count */
    KZ3_SX_M_ARR = 0x10,    /* u32 latch entry pointer array */
    KZ3_SX_E_ID = 0x0, KZ3_SX_E_HOLD = 0x4, KZ3_SX_E_CNT = 0x8, KZ3_SX_E_ACT = 0xC,
};

typedef struct kz3_sixty_stats {
    uint64_t frames, slots, phys_hist[4], held, restore_late, stash_drop, hold_skip;
    uint64_t latch_created, seen[4], withheld, xthread;
} kz3_sixty_stats;

/* 1 when KZ3_SIXTY_STEP=1 (read once through kz3_sixty_env_parse: exactly "1" is on, unset or anything else off). */
int  kz3_sixty_env(void);
int  kz3_sixty_env_parse(const char* value);
/* The gate: env on and the frame-rate limit above 30. */
int  kz3_sixty_gate(int env, int limit);
/* A wrapper acts only when env is on and it was entered from its GameWorld::Update call site. */
int  kz3_sixty_at(uint32_t lr, uint32_t site, int env);

void kz3_sixty_reset(void);
/* After the lifted 0x7BDC90 (1.00 0x7A7B80) returns at its GameWorld::Update call (lr 0x7C9F60 / 0x7B3E18). */
void kz3_sixty_pre_drain(const kz3_sixty_mem* m, uint32_t W, int active);
/* After the lifted 0x14EBB4 (1.00 0x14A888) returns at lr 0x7C9FF0 (0x7B3EA8), W = r23: the deferred hold. */
void kz3_sixty_after_notify(const kz3_sixty_mem* m, uint32_t W);
/* At entry of 0x7C5D6C (1.00 0x7AFC28) from GameWorld::Update (lr 0x7CA1D4 / 0x7B4088), before its lifted body. */
void kz3_sixty_post_drain(const kz3_sixty_mem* m, uint32_t W);
/* Around InputMap::Update 0x4DCB80 (1.00 0x4CF728), M = r3, W = the world seen by pre_drain. */
void kz3_sixty_latch_pre(const kz3_sixty_mem* m, uint32_t M, uint32_t W, int active);
void kz3_sixty_latch_post(const kz3_sixty_mem* m, uint32_t M, uint32_t W);
/* W of the last pre_drain (0 = none yet) and the gate it saw. */
uint32_t kz3_sixty_world(void);
int  kz3_sixty_active(void);
void kz3_sixty_get_stats(kz3_sixty_stats* out);
/* "[sixty] step=.. limit=.. ..." (cumulative counters; drain_ms over the samples since the last report, then cleared). */
int  kz3_sixty_report(char* buf, size_t n, int active, int limit);

#ifdef __cplusplus
}
#endif
#endif
