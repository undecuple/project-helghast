// Host test for KZ3 patch 2236 part B (runtime/ppu/ppu_loader.cpp): the indirect-call path's thread-locals folded into
// one per-thread object (t_thr) and ps3_indirect_call_to's target passed as an argument instead of a thread-local
// flag. test_ppu_icall_to.sh copies the four patch-2236 blocks out of the patched loader (state, icall lookup, the
// entries, the dispatch core) into $DIR/{state,lookup,entries,core}.inc; this file compiles them with stubs:
//   - ctx->ctr = A, ps3_indirect_call_to(ctx, B): B runs (not A), CTR stays A; the next plain call runs A;
//   - depth and the vcall stack inside a call and after it (nested _to inside a plain call), the trampoline drain;
//   - the per-thread icall cache retires its entries on a registration (g_fn_gen);
//   - two threads in calls at the same time do not see each other's depth, vcall stack or cache.
// Built twice by test_ppu_icall_to.sh: with -DKZ3_PPU_TLS_FOLD=1 (one t_thr object, &g_trampoline_fn taken once) and
// without (default: the separate thread-locals of before the patch); every check must hold in both.
// Exit 0 = pass, 1 = a failed check.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <atomic>
#include <thread>

#define PPU_THREAD_LOCAL __thread
#define PS3_LOG_FIRST(n, k) ((n)++ < (k))
struct ppu_context { uint64_t gpr[32]; uint64_t ctr, lr; int thread_id; };
typedef void (*ppu_fn)(ppu_context*);
static uint32_t g_fn_gen = 0;
static uint32_t g_tab_addr[8]; static ppu_fn g_tab_fn[8]; static int g_tab_n;
static int g_lookups;
static ppu_fn ppu_lookup(uint32_t a) { g_lookups++; for (int i = 0; i < g_tab_n; i++) if (g_tab_addr[i] == a) return g_tab_fn[i]; return nullptr; }
__thread void (*g_trampoline_fn)(void*) = nullptr;
__thread ppu_context* g_active_ctx = nullptr;
static int g_unresolved;

#include "state.inc"   /* ppu_thr_state / the separate thread-locals, PPU_THR_*, ps3_ppu_dispatch_depth_slot, ps3_ppu_vcall_sp_slot */
#include "lookup.inc"
static void ps3_indirect_call_impl_at(ppu_context* ctx, uint32_t addr);
static void icall_hist(ppu_context*, uint32_t, int) {}
static int ppu_cost_log_start(void) { return 0; }
#include "entries.inc"
static void ps3_indirect_call_impl_at(ppu_context* ctx, uint32_t addr)
{
    ppu_thr_state* const T = PPU_THR_TAKE();
    g_active_ctx = ctx;
#include "core.inc"
    g_unresolved++;
}

static int g_fail, g_n;
static void check(const char* what, bool ok) { g_n++; if (!ok) { g_fail++; printf("  FAIL %s\n", what); } }

enum : uint32_t { A = 0x10100, B = 0x10200, C = 0x10300, D = 0x10400, E = 0x10500, W = 0x10600 };
static __thread char t_log[64]; static __thread int t_logn;
static __thread int t_depth_in, t_sp_in; static __thread uint32_t t_top_in;
static void note(char c) { if (t_logn < 63) t_log[t_logn++] = c; t_log[t_logn] = 0;
    t_depth_in = *ps3_ppu_dispatch_depth_slot(); t_sp_in = *ps3_ppu_vcall_sp_slot();
    t_top_in = t_sp_in > 0 ? PPU_THR_VSTK(PPU_THR_TAKE())[t_sp_in - 1] : 0; }
static void fA(ppu_context*) { note('A'); }
static void fB(ppu_context*) { note('B'); }
static void fD(void*) { note('D'); }
static void fC(ppu_context*) { note('C'); g_trampoline_fn = fD; }
static void fE(ppu_context* ctx) {   // a plain call whose body does b<cond>lrl to B
    static __thread int t_nest;
    if (t_nest) { note('e'); return; }   /* a broken _to that dispatches CTR (E) again: no endless recursion */
    note('E'); const int d = t_depth_in, sp = t_sp_in;
    t_nest = 1; ps3_indirect_call_to(ctx, B); t_nest = 0;
    check("nested _to: depth 2, vcall top B, CTR untouched", t_depth_in == d + 1 && t_sp_in == sp + 1 && t_top_in == B && ctx->ctr == E);
}
static std::atomic<int> g_phase{0};
static void fW(ppu_context*) {   // thread 1 waits in here while thread 2 runs
    note('W'); g_phase = 1; while (g_phase.load() != 2) std::this_thread::yield(); }
static void fB2(ppu_context*) { note('b'); }

static void reset_log(void) { t_logn = 0; t_log[0] = 0; }

int main(void)
{
    const uint32_t ad[] = {A, B, C, E, W}; const ppu_fn fn[] = {fA, fB, fC, fE, fW};
    for (int i = 0; i < 5; i++) { g_tab_addr[i] = ad[i]; g_tab_fn[i] = fn[i]; }
    g_tab_n = 5;
    ppu_context ctx; memset(&ctx, 0, sizeof ctx);

    ctx.ctr = A; reset_log();
    ps3_indirect_call_to(&ctx, B);
    check("_to(ctx, B) with CTR = A runs B only", !strcmp(t_log, "B"));
    check("_to: CTR left as the guest had it", ctx.ctr == A);
    check("_to: depth 1 and vcall top B inside", t_depth_in == 1 && t_sp_in == 1 && t_top_in == B);
    check("_to: depth and vcall stack back to 0", *ps3_ppu_dispatch_depth_slot() == 0 && *ps3_ppu_vcall_sp_slot() == 0);
    reset_log();
    ps3_indirect_call(&ctx);
    check("the next plain call runs CTR (A)", !strcmp(t_log, "A") && t_top_in == A);
    ctx.ctr = E; reset_log();
    ps3_indirect_call(&ctx);
    check("plain call E, nested _to B", !strcmp(t_log, "EB") && *ps3_ppu_dispatch_depth_slot() == 0 && *ps3_ppu_vcall_sp_slot() == 0);
    ctx.ctr = C; reset_log();
    ps3_indirect_call(&ctx);
    check("trampoline drained after C (C then D), inside the vcall frame", !strcmp(t_log, "CD") && t_top_in == C && g_trampoline_fn == nullptr);
    // the per-thread icall cache: a hit does not look up again; a registration retires it
    ctx.ctr = A; ps3_indirect_call(&ctx);
    int l0 = g_lookups; reset_log(); ps3_indirect_call(&ctx);
    check("icall cache hit (no table lookup)", g_lookups == l0 && !strcmp(t_log, "A"));
    g_tab_fn[0] = fB2; __atomic_fetch_add(&g_fn_gen, 1, __ATOMIC_RELEASE);
    reset_log(); ps3_indirect_call(&ctx);
    check("icall cache retired by a registration", g_lookups == l0 + 1 && !strcmp(t_log, "b"));
    g_tab_fn[0] = fA; __atomic_fetch_add(&g_fn_gen, 1, __ATOMIC_RELEASE);
    // unresolved target: falls through to the caller (counted by the test's impl)
    const int u0 = g_unresolved; ps3_indirect_call_to(&ctx, 0x10700);
    check("unresolved _to target is not dispatched", g_unresolved == u0 + 1 && *ps3_ppu_dispatch_depth_slot() == 0);

    // two threads: thread 1 sits inside W (depth 1, vcall top W); thread 2 runs its own calls meanwhile
    int t1_depth_after = -1, t1_sp_after = -1, t1_depth_in = -1; uint32_t t1_top = 0;
    int t2_depth0 = -1, t2_sp0 = -1, t2_ok = 0; uint32_t t2_top = 0; int t2_lookups_before = 0, t2_lookups_after = 0;
    std::thread t1([&] {
        ppu_context c; memset(&c, 0, sizeof c); c.ctr = W;
        ps3_indirect_call(&c);
        t1_depth_in = t_depth_in; t1_top = t_top_in;
        t1_depth_after = *ps3_ppu_dispatch_depth_slot(); t1_sp_after = *ps3_ppu_vcall_sp_slot();
    });
    while (g_phase.load() != 1) std::this_thread::yield();
    std::thread t2([&] {
        t2_depth0 = *ps3_ppu_dispatch_depth_slot(); t2_sp0 = *ps3_ppu_vcall_sp_slot();
        ppu_context c; memset(&c, 0, sizeof c); c.ctr = E;
        t2_lookups_before = g_lookups;
        ps3_indirect_call(&c);   // E, nested _to B
        t2_lookups_after = g_lookups;
        t2_ok = !strcmp(t_log, "EB"); t2_top = t_top_in;
    });
    t2.join();
    g_phase = 2;
    t1.join();
    check("thread 2 starts at depth 0 / vcall 0 while thread 1 is inside a call", t2_depth0 == 0 && t2_sp0 == 0);
    check("thread 2 runs its own calls (E, nested B; its own vcall top)", t2_ok && t2_top == B);
    check("thread 2 has its own icall cache (looked E and B up again)", t2_lookups_after - t2_lookups_before == 2);
    check("thread 1 inside W: depth 1, vcall top W", t1_depth_in == 1 && t1_top == W);
    check("thread 1 back to depth 0 / vcall 0", t1_depth_after == 0 && t1_sp_after == 0);

#if defined(KZ3_PPU_TLS_FOLD) && KZ3_PPU_TLS_FOLD
    const char* arm = "KZ3_PPU_TLS_FOLD=1";
#else
    const char* arm = "default";
#endif
    printf("[test_ppu_icall_to] %s arm: %d/%d checks passed\n", arm, g_n - g_fail, g_n);
    return g_fail ? 1 : 0;
}
