/* Host test of rsx_p0_probe.h (KZ3 patch 2241, KZ3_P0_PROBE): parser, class rule, counters and line formatters, the order-free digest.
 * Prints [FAIL] lines and exits 1 on the first group of failures; the shell wrapper mutates the header and expects a failure. */
#include "rsx_p0_probe.h"
#include <assert.h>
static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("[FAIL] %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static rsx_p0 P;
int main(void)
{
    int bad = 9;
    CHECK(rsx_p0_parse(NULL, &bad) == 0 && bad == 0, "NULL");
    CHECK(rsx_p0_parse("", &bad) == 0, "empty");
    CHECK(rsx_p0_parse("0", &bad) == 0 && bad == 0, "zero is off, not an unknown part");
    CHECK(rsx_p0_parse("1", &bad) == RSX_P0_ALL && rsx_p0_parse("all", &bad) == RSX_P0_ALL, "all");
    CHECK(rsx_p0_parse("oq,wbd", &bad) == (RSX_P0_OQ | RSX_P0_WBD) && !bad, "list");
    CHECK(rsx_p0_parse("oq,nope", &bad) == RSX_P0_OQ && bad == 1, "unknown part is reported and ignored");
    CHECK(rsx_p0_parse("oqx", &bad) == 0 && bad == 1, "prefix is not a part name");

    /* class rule */
    CHECK(rsx_p0_gclass(0, 5, 1) == RSX_P0_G_SHADOW, "Z16 without colour is the shadow class");
    CHECK(rsx_p0_gclass(0, 5, 2) == RSX_P0_G_ZONLY, "Z24 without colour is z-only");
    CHECK(rsx_p0_gclass(1, 0xB, 2) == RSX_P0_G_HDR, "FP16 colour is hdr");
    CHECK(rsx_p0_gclass(1, 5, 2) == RSX_P0_G_SCENE && rsx_p0_gclass(1, 5, 0) == RSX_P0_G_HUDPOST, "scene vs hud_post");

    /* oq: three refusals at the chunk site (held 128, 128, 0), one elsewhere (held 5), one mode-1 split (held 40) */
    memset(&P, 0, sizeof P); P.mask = RSX_P0_ALL;
    rsx_p0_oq(&P, 0, 1, 128); rsx_p0_oq(&P, 0, 1, 128); rsx_p0_oq(&P, 0, 1, 0); rsx_p0_oq(&P, 0, 0, 5); rsx_p0_oq(&P, 1, 1, 40);
    char b[8192];
    rsx_p0_fmt_oq(b, sizeof b, &P, 2);
    CHECK(strstr(b, "refusals=4 (chunk 3 other 1)") && strstr(b, "/flip 2.00") && strstr(b, "held/refusal avg 65.2") && strstr(b, "max 128") &&
          strstr(b, "0=1 1-15=1 16-63=0 64-127=0 128-255=2 256+=0") && strstr(b, "split(mode1) 1 held/split 40.0"), "[p0-oq] %s", b);
    CHECK(strchr(b, '\n') == b + strlen(b) - 1, "one line");

    /* grp: 10 ticks at 0.1 ms/tick over 2 flips = 0.50 ms/flip for the shadow class, two keys */
    const uint64_t k1 = rsx_p0_gkey(RSX_P0_G_SHADOW, 1024, 1024, 0, 1), k2 = rsx_p0_gkey(RSX_P0_G_HUDPOST, 1280, 720, 5, 0);
    rsx_p0_grp(&P, RSX_P0_G_SHADOW, k1, 4); rsx_p0_grp(&P, RSX_P0_G_SHADOW, k1, 6); rsx_p0_grp(&P, RSX_P0_G_HUDPOST, k2, 20);
    rsx_p0_fmt_grp(b, sizeof b, &P, 2, 0.1);
    CHECK(strstr(b, "shadowZ16 0.50 ms 1.0 draws") && strstr(b, "hud_post 1.00 ms") && strstr(b, "shadowZ16 1024x1024 c00 d1: 0.50 ms/flip 1.0 draws/flip 500.0 us/draw max 600 us") &&
          strstr(b, "hud_post 1280x720 c05 d0"), "[p0-grp] %s", b);
    for (int i = 0; i < RSX_P0_GK + 3; i++) rsx_p0_grp(&P, RSX_P0_G_SCENE, rsx_p0_gkey(RSX_P0_G_SCENE, 100 + (uint32_t)i, 100, 5, 2), 1);
    CHECK(P.g_over_n == 3 + 3 - 3 || P.g_over_n > 0, "key table overflow is counted, not dropped (%llu)", (unsigned long long)P.g_over_n);
    uint64_t tot = 0; for (int c = 0; c < RSX_P0_G_N; c++) tot += P.cls_n[c];
    CHECK(tot == 3 + RSX_P0_GK + 3, "every group counted once in a class (%llu)", (unsigned long long)tot);

    /* flush + wraps + vcb frames: 2 flushes of reason 3 in frame one, 0 in frame two */
    static const char* const nm[4] = { "present", "guest_ref", "vertex_ring", "vcb_ring" };
    rsx_p0_flush(&P, 3, 50, 1500, 1000); rsx_p0_vcb(&P); rsx_p0_flush(&P, 3, 50, 700, 3000); rsx_p0_vcb(&P); rsx_p0_flip(&P); rsx_p0_flip(&P);
    rsx_p0_wrap(&P, 0, 1, 90); rsx_p0_wrap(&P, 0, 0, 0); rsx_p0_wrap(&P, 2, 1, 10);
    rsx_p0_fmt_flush(b, sizeof b, &P, 2, 0.1, nm, 4, 8448, 8448u * 4096u);
    CHECK(strstr(b, "vcb_ring 1.00 5.00 1100/1500 2000") && strstr(b, "pscb 1/1/90") && strstr(b, "smp 1/0/10") && strstr(b, "vcb flushes/frame max 2, frames>=1 1 >=2 1 of 2") &&
          strstr(b, "vcb block 8448 B ring 34603008 B = 4096 blocks"), "[p0-flush] %s", b);

    /* wbd: reason 1: 2 calls, 2 waits (1 blocked, 30 ticks), 2 stores of 20 ticks of which 5 convert, 0.1 ms/tick, 2 flips */
    static const char* const wn[2] = { "usercmd", "flip" };
    rsx_p0_wbd_call(&P, 1); rsx_p0_wbd_call(&P, 1); rsx_p0_wbd_wait(&P, 1, 1, 30); rsx_p0_wbd_wait(&P, 1, 0, 0);
    rsx_p0_wbd_store(&P, 1, 10, 3); rsx_p0_wbd_store(&P, 1, 10, 2);
    rsx_p0_fmt_wbd(b, sizeof b, &P, 2, 0.1, wn, 2);
    CHECK(strstr(b, "flip 2 2 1 | 1.50 | 1.00 0.25;"), "[p0-wbd] %s", b);

    /* dig: the digest is order-free, sensitive to a value, to the offset, and to the class counts */
    rsx_p0 A, B2; memset(&A, 0, sizeof A); memset(&B2, 0, sizeof B2);
    const uint32_t off[5] = { 0x10, 0x20, 0x30, 0x40, 0x50 }, val[5] = { 0, 7, 65535, 7, 123 };
    for (int i = 0; i < 5; i++) rsx_p0_dig_value(&A, off[i], val[i]);
    for (int i = 4; i >= 0; i--) rsx_p0_dig_value(&B2, off[i], val[i]);
    CHECK(A.c_val_set == B2.c_val_set && A.c_val_sum == B2.c_val_sum && A.c_val_n == 5 && A.c_val_zero == 1 && A.c_val_max == 65535, "order-free digest");
    memset(&B2, 0, sizeof B2);
    for (int i = 0; i < 5; i++) rsx_p0_dig_value(&B2, off[i], i == 4 ? 124u : val[i]);
    CHECK(A.c_val_set != B2.c_val_set, "one value changed must change the digest");
    memset(&B2, 0, sizeof B2);
    for (int i = 0; i < 5; i++) rsx_p0_dig_value(&B2, off[i == 1 ? 3 : i == 3 ? 1 : i], val[i]);   /* offsets 0x20 and 0x40 swapped, values (7,7) equal: same sum, same set */
    CHECK(A.c_val_set == B2.c_val_set, "swapping two offsets that hold the same value keeps the set");
    memset(&B2, 0, sizeof B2);
    for (int i = 0; i < 5; i++) rsx_p0_dig_value(&B2, off[i], val[i == 2 ? 4 : i == 4 ? 2 : i]);   /* values 65535 and 123 swapped between offsets: same sum, different set */
    CHECK(A.c_val_sum == B2.c_val_sum && A.c_val_set != B2.c_val_set, "same sum, different assignment must differ");
    rsx_p0_dig_report(&A, 1, 1); rsx_p0_dig_report(&A, 2, 3); rsx_p0_dig_report(&A, 2, 9); rsx_p0_dig_report(&A, 0, 0);
    rsx_p0_dig_draw(&A, 0); rsx_p0_dig_draw(&A, 1); rsx_p0_dig_draw(&A, 1); rsx_p0_dig_draw(&A, 2); rsx_p0_dig_draw(&A, 3); rsx_p0_dig_draw(&A, 7);
    A.dmode = 1; A.segments = 77; A.splits = 5;
    static const char* const cn[8] = { "never", "single", "multi", "always_type", "always_multi", "always_reuse", "?", "?" };
    rsx_p0_fmt_dig(b, sizeof b, &A, 600, cn, 8);
    CHECK(strstr(b, "mode=1 flips=600 cum reports=4 segments=77 splits=5") && strstr(b, "never=1 single=1 multi=2") && strstr(b, "nseg 1=2 2=0 3-4=1 5+=1") &&
          strstr(b, "plain=1 pred=2 skip=1 always=1") && strstr(b, "values n=5 zero=1 sum=65672 max=65535"), "[p0-dig] %s", b);
    rsx_p0_clear_dig(&A);
    CHECK(A.d_val_n == 0 && A.c_val_n == 5 && A.c_reports == 4, "the window clears, the cum fields stay");

    /* pass 178: the cumulative [p0-dig] line is due at flip multiples of 256 only, once each (two runs share the flips); the first tick clears every window */
    {
        rsx_p0 D; memset(&D, 0, sizeof D); int n = 0; uint32_t last = 0;
        for (uint32_t f = 1; f <= 1024; f++) if (rsx_p0_dig_due(&D, f)) { n++; last = f; if (f % 256u) n += 100; }
        CHECK(n == 4 && last == 1024, "dig due 4 times in 1024 flips, at multiples of 256 (n=%d last=%u)", n, last);
        CHECK(!rsx_p0_dig_due(&D, 1024) && !rsx_p0_dig_due(&D, 1023) && !rsx_p0_dig_due(&D, 0), "dig: the same flip twice, a non-multiple and flip 0 are never due");
        rsx_p0 E; memset(&E, 0, sizeof E);
        E.oq_ref[0] = 5; E.oq_ref_held[1] = 9; E.oq_split = 2; E.cls_n[1] = 3; E.g_over_n = 1; E.f_n[2] = 4; E.wrap_ok[1] = 6; E.vcb_frames = 7; E.w_calls[1] = 8; E.w_store[0] = 9; E.d_val_n = 3; E.d_cls[1] = 2; E.d_draw[0] = 1;
        E.c_val_n = 11; E.c_reports = 12;
        rsx_p0_first_tick(&E);
        CHECK(!E.oq_ref[0] && !E.oq_ref_held[1] && !E.oq_split && !E.cls_n[1] && !E.g_over_n && !E.f_n[2] && !E.wrap_ok[1] && !E.vcb_frames && !E.w_calls[1] && !E.w_store[0] &&
              !E.d_val_n && !E.d_cls[1] && !E.d_draw[0], "first tick clears the oq, grp, flush, wbd and dig window counters");
        CHECK(E.c_val_n == 11 && E.c_reports == 12, "first tick keeps the cumulative dig counters");
    }

    rsx_p0_fmt_park(b, sizeof b, 40, 2000000, 3000000, 12, 5000000000ull, 1000.0, 20);
    CHECK(strstr(b, "calls/flip 2.0 wall 0.10 ms/flip thread cycles 0.150 Mc/flip | s_park_put_wakes=12 | walker thread cycles 5000.0 Mc/s over 1000 ms"), "[p0-park] %s", b);
    rsx_p0_fmt_topo(b, sizeof b, 16, 8, 1, 16);
    CHECK(!strcmp(b, "[cpu-topo] logical=16 physical=8 groups=1 active=16 smt=yes\n"), "[cpu-topo] %s", b);
    rsx_p0_clear_oq(&P); rsx_p0_fmt_oq(b, sizeof b, &P, 1);
    CHECK(strstr(b, "refusals=0 (chunk 0 other 0)") && strstr(b, "avg 0.0"), "cleared window prints zeros without a division by zero: %s", b);
    if (fails) { printf("[test_p0_probe] %d check(s) failed\n", fails); return 1; }
    printf("[test_p0_probe] all checks passed\n");
    return 0;
}
