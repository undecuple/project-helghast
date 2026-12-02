/* Patch 2239 host test: KZ3_WAIT_ACCT's run-level totals (jobs= pmpre= pm= other= dropped= dropjob=) and
 * KZ3_PM_EMPTY_STATS's [pm-empty] line. Includes kz3_wait_acct.c directly (the printer is static), built with
 * -DKZ3_WACCT_TEST_CLOCK so kz3_wacct_now() returns kz3_test_clock_ns: every duration is a whole number of
 * microseconds and every printed value is exact. Mock policy-module runs go through the same calls cellSpurs.c makes
 * (kz3_wacct_pm_begin, kz3_wacct_job, kz3_wacct_pm_note, kz3_wacct_job(0), kz3_wacct_end(KZ3_WA_PMRUN)).
 *
 *   t_wacct_totals on DIR       T1-T5 with KZ3_WAIT_ACCT=600000 KZ3_PM_EMPTY_STATS=1 (the printer thread sleeps; the
 *                               test calls print_window itself, stderr to DIR/wacct_*.txt)
 *   t_wacct_totals noempty DIR  T5's driver with KZ3_PM_EMPTY_STATS unset: no [pm-empty] line, every e_* counter 0
 *   t_wacct_totals off DIR      T6: KZ3_WAIT_ACCT unset, 10^5 PM runs: no record, no thread line, nothing counted
 * Exit 0 = PASS. Each failed check prints "FAIL ...". */
#include "kz3_wait_acct.c"
#include <unistd.h>

uint64_t kz3_test_clock_ns = 1000000000ull;
static void adv(uint64_t us) { kz3_test_clock_ns += us * 1000ull; }

static int g_fail = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL "); printf(__VA_ARGS__); printf("\n"); g_fail++; } } while (0)

static char g_dir[512];
static char* slurp(const char* p)
{
    FILE* f = fopen(p, "rb"); if (!f) return strdup("");
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char* b = (char*)malloc((size_t)n + 1); size_t r = fread(b, 1, (size_t)n, f); b[r] = 0; fclose(f); return b;
}
/* print one window into DIR/wacct_TAG.txt and return its text */
static char* window_to(const char* tag)
{
    char p[700]; snprintf(p, sizeof p, "%s/wacct_%s.txt", g_dir, tag);
    fflush(stderr);
    if (!freopen(p, "w", stderr)) { printf("FAIL cannot open %s\n", p); exit(1); }
    print_window(1.0, 0); fflush(stderr);
    freopen("/dev/null", "w", stderr);
    return slurp(p);
}
/* the line that starts with PREFIX (copied, newline cut), or NULL */
static char* line_of(const char* buf, const char* prefix)
{
    for (const char* p = buf; p && *p; ) {
        const char* e = strchr(p, '\n'); size_t n = e ? (size_t)(e - p) : strlen(p);
        if (strncmp(p, prefix, strlen(prefix)) == 0) { char* l = (char*)malloc(n + 1); memcpy(l, p, n); l[n] = 0; return l; }
        p = e ? e + 1 : NULL;
    }
    return NULL;
}
/* " key=A.BCDms" -> microseconds (exact: three decimals) */
static int fld_us(const char* l, const char* key, uint64_t* us, uint64_t* n)
{
    const char* p = l ? strstr(l, key) : NULL; if (!p) return 0;
    unsigned long long a, b, c = 0;
    p += strlen(key);
    if (sscanf(p, "%llu.%3llums", &a, &b) != 2) return 0;
    *us = a * 1000ull + b;
    if (n) { const char* s = strchr(p, '/'); const char* sp = strchr(p, ' ');
             if (!s || (sp && sp < s) || sscanf(s + 1, "%llu", &c) != 1) return 0; *n = c; }
    return 1;
}
/* sum of the listed entries after " |": all of them, and the job: ones (values %.1f ms -> us) */
static void listed(const char* l, uint64_t* all_us, uint64_t* all_n, uint64_t* job_us, uint64_t* job_n, int* cnt)
{
    *all_us = *all_n = *job_us = *job_n = 0; *cnt = 0;
    const char* p = strstr(l, " |"); if (!p) return;
    p += 2;
    while (*p == ' ') {
        p++;
        const char* eq = strchr(p, '='); if (!eq) break;
        unsigned long long a, b, n; int used = 0;
        if (sscanf(eq + 1, "%llu.%1llums/%llu%n", &a, &b, &n, &used) != 3) break;
        const uint64_t us = a * 1000ull + b * 100ull;
        *all_us += us; *all_n += n; (*cnt)++;
        if (strncmp(p, "job:", 4) == 0) { *job_us += us; *job_n += n; }
        p = eq + 1 + used;
    }
}
static int split_ok(const char* l, const char* who)
{
    uint64_t j, pp, pm;
    if (!fld_us(l, " jobs=", &j, NULL) || !fld_us(l, " pmpre=", &pp, NULL) || !fld_us(l, " pm=", &pm, NULL)) {
        printf("FAIL %s: no jobs=/pmpre=/pm= fields in '%s'\n", who, l ? l : "(no line)"); g_fail++; return 0; }
    CHECK(j + pp == pm, "%s: jobs %llu + pmpre %llu != pm %llu us", who, (unsigned long long)j, (unsigned long long)pp, (unsigned long long)pm);
    CHECK(!strstr(l, "acct_inv="), "%s: acct_inv reported: %s", who, l);
    return 1;
}

/* ---- injected totals (the test's own count, independent of the printer) ---- */
typedef struct { uint64_t pm, jobs, pmpre, all_us, all_n, job_us, job_n, runs; } inj_t;

static void ksleep(inj_t* x, uint64_t us)
{
    const uint64_t b = kz3_wacct_begin(); adv(us); kz3_wacct_end(KZ3_WA_KSLEEP, 0, b);
    x->all_us += us; x->all_n++;
}
/* one mock PM run: pre, the modules (each a new resident image), job(0) mid-run, tail, job(0), end */
static void pm_run(inj_t* x, uint32_t wid, uint64_t pre, const int* img, const uint64_t* dur, int nm, uint64_t tail)
{
    const uint64_t wa0 = kz3_wacct_pm_begin();
    adv(pre);
    uint64_t js = 0;
    for (int k = 0; k < nm; k++) { kz3_wacct_job(img[k]); adv(dur[k]); js += dur[k]; x->job_n++; x->all_n++; }
    kz3_wacct_job(0);   /* spu_channels.c:3775 passes 0 when no signature matches */
    adv(tail);
    kz3_wacct_job(0);
    kz3_wacct_end(KZ3_WA_PMRUN, wid, wa0);
    const uint64_t d = pre + js + tail;
    x->pm += d; x->jobs += js; x->pmpre += pre + tail; x->runs++;
    x->all_us += d + js; x->all_n += 1; x->job_us += js;
}

/* T1: 300 runs over wid 0-4, 12 large modules (6 per run), ksleep, kgap/kskip notes: 18 entries > 12 listed */
static inj_t g_t1;
static void* t1(void* a)
{
    (void)a; kz3_wacct_name("t1");
    for (int r = 0; r < 300; r++) {
        const uint32_t wid = (uint32_t)(r % 5);
        int img[6]; uint64_t dur[6];
        for (int k = 0; k < 6; k++) { img[k] = 100 + (r + 2 * k) % 12; dur[k] = 100ull * (1 + img[k] % 4); }
        kz3_wacct_note(KZ3_WA_KGAP, wid, 12345);   /* excluded from all= (own field) */
        if (r % 7 == 0) kz3_wacct_note(KZ3_WA_KSKIP, wid, 0);
        pm_run(&g_t1, wid, 100ull * (1 + wid), img, dur, 6, 100);
        ksleep(&g_t1, 200);
    }
    return NULL;
}
/* T2: 6 large modules (12 entries with 5 pmrun + ksleep) plus 40 tiny modules of 5 us, one run each */
static inj_t g_t2;
static void* t2(void* a)
{
    (void)a; kz3_wacct_name("t2");
    for (int r = 0; r < 300; r++) {
        const uint32_t wid = (uint32_t)(r % 5);
        int img[7]; uint64_t dur[7]; int n = 0;
        if (r < 40) { img[n] = 500 + r; dur[n] = 5; n++; }
        for (int k = 0; k < 6; k++) { img[n] = 200 + k; dur[n] = 100ull * (1 + k % 3); n++; }
        pm_run(&g_t2, wid, 100ull * (1 + wid), img, dur, n, 100);
        ksleep(&g_t2, 200);
    }
    return NULL;
}
/* T3: a raw SPU thread: modules, no PM run */
static void* t3(void* a)
{
    (void)a; kz3_wacct_name("t3");
    kz3_wacct_job(300); adv(300); kz3_wacct_job(301); adv(200); kz3_wacct_job(0);
    return NULL;
}
/* T4: a window boundary inside a run that has already switched modules */
static char *g_t4a, *g_t4b;
static void* t4(void* a)
{
    (void)a; kz3_wacct_name("t4");
    const uint64_t wa0 = kz3_wacct_pm_begin();
    adv(100); kz3_wacct_job(400); adv(100); kz3_wacct_job(401); adv(200);
    g_t4a = window_to("t4a");
    adv(300); kz3_wacct_job(0);
    kz3_wacct_end(KZ3_WA_PMRUN, 3, wa0);
    g_t4b = window_to("t4b");
    return NULL;
}
/* T5: a mock kz3_spu_loop: wid0 always empty, wid1 empty every 3rd run, wid2 never; one run of wid 40 (out of range) */
typedef struct { uint64_t E, R, X, P, J; } pme_t;
static pme_t g_pme[3];
static void* t5(void* a)
{
    (void)a; kz3_wacct_name("t5");
    for (int r = 0; r < 300; r++) {
        const uint32_t wid = (uint32_t)(r % 3);
        const int empty = wid == 0 || (wid == 1 && (r / 3) % 3 == 0);
        const uint32_t polls = (r % 2) ? 0 : 3; const int jnm = (r % 4) == 0;
        const uint64_t wa0 = kz3_wacct_pm_begin();
        const uint64_t pre = 100ull * (1 + wid);
        adv(pre);
        if (!empty) { kz3_wacct_job(600 + (int)wid); adv(200); }
        kz3_wacct_pm_note(polls, jnm);
        kz3_wacct_job(0);
        kz3_wacct_end(KZ3_WA_PMRUN, wid, wa0);
        pme_t* e = &g_pme[wid]; e->R++;
        if (empty) { e->E++; e->X += pre; e->P += polls == 0; e->J += jnm != 0; }
    }
    const uint64_t wa0 = kz3_wacct_pm_begin(); adv(100); kz3_wacct_pm_note(0, 0); kz3_wacct_job(0); kz3_wacct_end(KZ3_WA_PMRUN, 40, wa0);
    return NULL;
}
static void run_thr(void* (*fn)(void*)) { pthread_t th; pthread_create(&th, NULL, fn, NULL); pthread_join(th, NULL); }
static wa_thr* rec(const char* name)
{
    for (long i = 0; i < s_nthr && i < WA_THREADS; i++) if (s_thr[i] && strcmp(s_thr[i]->name, name) == 0) return s_thr[i];
    return NULL;
}

static void check_t1(void)
{
    run_thr(t1);
    char* w = window_to("t1");
    char* l = line_of(w, "[wacct] thr=t1 ");
    if (!l) { printf("FAIL T1: no [wacct] thr=t1 line\n"); g_fail++; return; }
    split_ok(l, "T1");
    uint64_t j, pp, pm, dr, drn, dj, djn;
    fld_us(l, " jobs=", &j, NULL); fld_us(l, " pmpre=", &pp, NULL); fld_us(l, " pm=", &pm, NULL);
    CHECK(pm == g_t1.pm && j == g_t1.jobs && pp == g_t1.pmpre, "T1: pm/jobs/pmpre %llu/%llu/%llu us, injected %llu/%llu/%llu",
          (unsigned long long)pm, (unsigned long long)j, (unsigned long long)pp,
          (unsigned long long)g_t1.pm, (unsigned long long)g_t1.jobs, (unsigned long long)g_t1.pmpre);
    unsigned long long hms = 0, hn = 0; const char* h = strstr(l, " pmrun=");
    CHECK(h && sscanf(h, " pmrun=%llu/%llu", &hms, &hn) == 2 && hms == pm / 1000 && hn == g_t1.runs,
          "T1: header pmrun=%llu/%llu does not match pm=%llu us over %llu runs", hms, hn, (unsigned long long)pm, (unsigned long long)g_t1.runs);
    CHECK(fld_us(l, " dropped=", &dr, &drn) && fld_us(l, " dropjob=", &dj, &djn), "T1: no dropped=/dropjob= in '%s'", l);
    uint64_t la, ln, lj, ljn; int cnt; listed(l, &la, &ln, &lj, &ljn, &cnt);
    CHECK(cnt == 12, "T1: %d listed entries, expected 12", cnt);
    CHECK(la + dr == g_t1.all_us && ln + drn == g_t1.all_n, "T1: listed %llu us/%llu + dropped %llu/%llu != injected %llu/%llu",
          (unsigned long long)la, (unsigned long long)ln, (unsigned long long)dr, (unsigned long long)drn,
          (unsigned long long)g_t1.all_us, (unsigned long long)g_t1.all_n);
    CHECK(lj + dj == g_t1.job_us && ljn + djn == g_t1.job_n, "T1: listed job %llu/%llu + dropjob %llu/%llu != injected job %llu/%llu",
          (unsigned long long)lj, (unsigned long long)ljn, (unsigned long long)dj, (unsigned long long)djn,
          (unsigned long long)g_t1.job_us, (unsigned long long)g_t1.job_n);
    CHECK(dr > 0, "T1: nothing dropped with 18 entries");
    printf("T1 pm=%llu jobs=%llu pmpre=%llu us; listed %llu + dropped %llu = %llu us\n", (unsigned long long)pm, (unsigned long long)j,
           (unsigned long long)pp, (unsigned long long)la, (unsigned long long)dr, (unsigned long long)g_t1.all_us);
}
static void check_t2(void)
{
    run_thr(t2);
    char* l = line_of(window_to("t2"), "[wacct] thr=t2 ");
    if (!l) { printf("FAIL T2: no [wacct] thr=t2 line\n"); g_fail++; return; }
    split_ok(l, "T2");
    uint64_t j, dr, drn, dj, djn;
    fld_us(l, " jobs=", &j, NULL);
    CHECK(j == g_t2.jobs, "T2: jobs=%llu us, injected %llu", (unsigned long long)j, (unsigned long long)g_t2.jobs);
    CHECK(fld_us(l, " dropped=", &dr, &drn) && dr == 200 && drn == 40, "T2: dropped=%llu us/%llu, expected 200/40 (40 x 5 us)",
          (unsigned long long)dr, (unsigned long long)drn);
    CHECK(fld_us(l, " dropjob=", &dj, &djn) && dj == 200 && djn == 40, "T2: dropjob=%llu us/%llu, expected 200/40",
          (unsigned long long)dj, (unsigned long long)djn);
}
static void check_t3(void)
{
    run_thr(t3);
    char* l = line_of(window_to("t3"), "[wacct] thr=t3 ");
    uint64_t o = 1, j = 1, pm = 1;
    CHECK(l && fld_us(l, " other=", &o, NULL) && fld_us(l, " jobs=", &j, NULL) && fld_us(l, " pm=", &pm, NULL) &&
          o == 500 && j == 0 && pm == 0, "T3: raw SPU thread other=%llu jobs=%llu pm=%llu us, expected 500/0/0 (%s)",
          (unsigned long long)o, (unsigned long long)j, (unsigned long long)pm, l ? l : "no line");
}
static void check_t4(void)
{
    run_thr(t4);
    char* a = line_of(g_t4a, "[wacct] thr=t4 "); char* b = line_of(g_t4b, "[wacct] thr=t4 ");
    if (!a || !b) { printf("FAIL T4: missing a t4 line (%p %p)\n", (void*)a, (void*)b); g_fail++; return; }
    split_ok(a, "T4a"); split_ok(b, "T4b");
    uint64_t ja, pa, jb, pb, pp;
    fld_us(a, " jobs=", &ja, NULL); fld_us(a, " pm=", &pa, NULL); fld_us(b, " jobs=", &jb, NULL); fld_us(b, " pm=", &pb, NULL);
    fld_us(b, " pmpre=", &pp, NULL);
    CHECK(ja == 0 && pa == 0, "T4: window 1 (run still open) jobs=%llu pm=%llu, expected 0/0", (unsigned long long)ja, (unsigned long long)pa);
    CHECK(jb == 600 && pb == 700 && pp == 100, "T4: window 2 jobs=%llu pm=%llu pmpre=%llu, expected 600/700/100",
          (unsigned long long)jb, (unsigned long long)pb, (unsigned long long)pp);
    uint64_t la, ln, lja, ljna, lb, lnb, ljb, ljnb; int c;
    listed(a, &la, &ln, &lja, &ljna, &c); listed(b, &lb, &lnb, &ljb, &ljnb, &c);
    CHECK(lja == 100, "T4: window 1 slot job sum %llu us, expected 100 (the closed span leads the run total)", (unsigned long long)lja);
    CHECK(lja + ljb == ja + jb, "T4: cumulative slot job sum %llu != cumulative jobs %llu", (unsigned long long)(lja + ljb), (unsigned long long)(ja + jb));
}
static void check_t5(int on)
{
    run_thr(t5);
    char* w = window_to(on ? "t5" : "t5_noempty");
    char* l = line_of(w, "[pm-empty] thr=t5");
    wa_thr* t = rec("t5");
    if (!on) {
        CHECK(!strstr(w, "[pm-empty]"), "T5 off: a [pm-empty] line without KZ3_PM_EMPTY_STATS");
        uint64_t s = 0;
        if (t) { for (int i = 0; i < WA_PME; i++) s += t->e_run[i] + t->e_n[i] + t->e_ns[i] + t->e_p0[i] + t->e_jn[i]; s += t->e_oor; }
        CHECK(t && s == 0, "T5 off: e_* counters not zero (%llu)", (unsigned long long)s);
        char* wl = line_of(w, "[wacct] thr=t5 ");
        if (wl) split_ok(wl, "T5off");
        return;
    }
    if (!l) { printf("FAIL T5: no [pm-empty] thr=t5 line\n"); g_fail++; return; }
    for (int i = 0; i < 3; i++) {
        char key[16]; snprintf(key, sizeof key, " wid%d=", i);
        const char* p = strstr(l, key);
        unsigned long long E, R, a, b, P, J;
        const int ok = p && sscanf(p + strlen(key), "%llu/%llu/%llu.%3llums,p0=%llu,jn=%llu", &E, &R, &a, &b, &P, &J) == 6;
        const pme_t* x = &g_pme[i];
        CHECK(ok && E == x->E && R == x->R && a * 1000 + b == x->X && P == x->P && J == x->J,
              "T5: wid%d expected %llu/%llu/%llu us,p0=%llu,jn=%llu in '%s'", i, (unsigned long long)x->E, (unsigned long long)x->R,
              (unsigned long long)x->X, (unsigned long long)x->P, (unsigned long long)x->J, l);
    }
    CHECK(strstr(l, " oor=1"), "T5: no oor=1 in '%s'", l);
    char* wl = line_of(w, "[wacct] thr=t5 ");
    if (wl) split_ok(wl, "T5");
    printf("T5 %s\n", l);
}

int main(int argc, char** argv)
{
    const char* mode = argc > 1 ? argv[1] : "on";
    snprintf(g_dir, sizeof g_dir, "%s", argc > 2 ? argv[2] : ".");
    unsetenv("KZ3_SPU_JOBPROF"); unsetenv("KZ3_CPU_PROBE");
    if (strcmp(mode, "off") == 0) {
        unsetenv("KZ3_WAIT_ACCT"); setenv("KZ3_PM_EMPTY_STATS", "1", 1);
        for (int i = 0; i < 100000; i++) {
            const uint64_t w = kz3_wacct_pm_begin();
            kz3_wacct_job(5); adv(1); kz3_wacct_pm_note(0, 1); kz3_wacct_job(0);
            kz3_wacct_end(KZ3_WA_PMRUN, 1, w);
            const uint64_t b = kz3_wacct_begin(); kz3_wacct_end(KZ3_WA_KSLEEP, 0, b);
        }
        CHECK(g_kz3_wacct == 0 && g_kz3_pmempty == 0, "T6: off run has wacct=%d pmempty=%d", g_kz3_wacct, g_kz3_pmempty);
        CHECK(s_nthr == 0, "T6: off run allocated %ld record(s)", (long)s_nthr);
        char* w = window_to("t6");
        CHECK(!strstr(w, "[wacct] thr=") && !strstr(w, "[pm-empty]"), "T6: off run printed a thread line");
    } else {
        setenv("KZ3_WAIT_ACCT", "600000", 1);   /* the printer thread sleeps 600 s: this test prints the windows */
        if (strcmp(mode, "noempty") == 0) unsetenv("KZ3_PM_EMPTY_STATS"); else setenv("KZ3_PM_EMPTY_STATS", "1", 1);
        freopen("/dev/null", "w", stderr);
        kz3_wacct_init();
        const int on = strcmp(mode, "noempty") != 0;
        CHECK(g_kz3_wacct == 600000 && g_kz3_pmempty == on, "init: wacct=%d pmempty=%d", g_kz3_wacct, g_kz3_pmempty);
        if (on) { check_t1(); check_t2(); check_t3(); check_t4(); }
        check_t5(on);
    }
    printf("%s test_wacct_totals %s: %d failure(s)\n", g_fail ? "FAIL" : "PASS", mode, g_fail);
    fflush(stdout);
    _exit(g_fail ? 1 : 0);   /* the printer thread is still asleep */
}
