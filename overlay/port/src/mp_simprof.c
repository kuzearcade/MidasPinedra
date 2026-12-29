/*
 * MidasPinedra overlay: per-frame game-code timing for the go/no-go runs.
 *
 * Linked with -Wl,--wrap=portHitchSimSpan, so every "sim span" pcsched.c
 * measures (game tick + display-list build + loading, between two pumps)
 * also lands here. MP_SIMPROF=1 prints a histogram and the worst spans when
 * the program exits. MP_BENCH=<file> also writes every span, keyed to the game tick it ran in,
 * to <file> at exit ("tick wall-us cpu-us draws" lines: the span's wall time, and the main thread's CPU
 * time since the previous span, which leaves out waits on the GPU driver and the display, and the
 * renderer's draw counter, which tells whether two runs drew the same) for tool/mpbench.py: with GE_SEED and GE_FIXEDTICK two runs
 * render the same frames, so two builds compare tick by tick. With the render thread off a span
 * holds the whole frame's main-thread work (game tick + display-list build + gfx_run).
 * MP_PROF=<file> samples the main thread's pc (see mpProfSig below; MP_PROF_CLOCK=wall samples on the
 * wall clock, MP_PROF_SCAN=1 names the first game caller when the pc is in a library).
 * MP_FRAMES=<file> records every presented frame (see __wrap_portHitchFrame at the end).
 * Original code, MIT licensed.
 */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>
#include <signal.h>
#include <ucontext.h>
#include <unistd.h>
#include <sys/syscall.h>

/* MP_PROF=<file>: a sampling profiler for the main thread. Between game ticks MP_PROF_FROM and
 * MP_PROF_TO (default 600..1750, the mpbench window) a kernel timer on the main thread's CPU clock
 * fires every MP_PROF_US (default 1000) us of CPU; the handler stores the interrupted pc and lr.
 * At exit "pc lr" lines go to <file> and /proc/self/maps to <file>.maps (tool/mpprof.py names the
 * functions). No timer calls in the render path, so the costs it shows are not inflated. */
#define MP_PROF_MAX 400000
static unsigned int *sProf;
static volatile unsigned int sProfN;
static const char *sProfPath;
static int sProfState; /* 0 off, 1 armed, 2 sampling, 3 done */
static int sProfFrom = 600, sProfTo = 1750;
static int sProfTimer = -1;
static int sProfScan; /* MP_PROF_SCAN=1: lr outside the game: the first game address on the stack instead */
extern char __executable_start, etext;

static void mpProfSig(int sig, siginfo_t *si, void *ctx)
{
    ucontext_t *uc = (ucontext_t *) ctx;
    unsigned int n = sProfN;
    (void) sig; (void) si;
    if (n + 2 > MP_PROF_MAX * 2) return;
#if defined(__arm__)
    sProf[n] = (unsigned int) uc->uc_mcontext.arm_pc;
    sProf[n + 1] = (unsigned int) uc->uc_mcontext.arm_lr;
    if (sProfScan) {
        const unsigned int lo = (unsigned int) &__executable_start, hi = (unsigned int) &etext;
        if (sProf[n + 1] < lo || sProf[n + 1] >= hi) {
            const unsigned int *sp = (const unsigned int *) uc->uc_mcontext.arm_sp;
            int i;
            for (i = 0; i < 512; i++) {
                if (sp[i] >= lo && sp[i] < hi) { sProf[n + 1] = sp[i]; break; }
            }
        }
    }
#else
    (void) uc; /* the board's profiler: other CPUs record no addresses */
    sProf[n] = sProf[n + 1] = 0;
#endif
    sProfN = n + 2;
}

static void mpProfWrite(void)
{
    FILE *f, *m;
    unsigned int i;
    char path[512], buf[4096];
    size_t k;
    if (sProfPath == NULL || (f = fopen(sProfPath, "w")) == NULL) return;
    for (i = 0; i + 1 < sProfN; i += 2) fprintf(f, "%08x %08x\n", sProf[i], sProf[i + 1]);
    fclose(f);
    snprintf(path, sizeof path, "%s.maps", sProfPath);
    if ((f = fopen(path, "w")) != NULL) {
        if ((m = fopen("/proc/self/maps", "r")) != NULL) {
            while ((k = fread(buf, 1, sizeof buf, m)) > 0) fwrite(buf, 1, k, f);
            fclose(m);
        }
        fclose(f);
    }
    fprintf(stderr, "mp-prof: %u samples written to %s\n", sProfN / 2, sProfPath);
}

static void mpProfTick(int tick)
{
    if (sProfState == 1 && tick >= sProfFrom) {
        struct sigaction sa;
        struct sigevent sev;
        struct itimerspec its;
        const char *e = getenv("MP_PROF_US");
        long us = e ? atol(e) : 1000;
        memset(&sa, 0, sizeof sa);
        sa.sa_sigaction = mpProfSig;
        sa.sa_flags = SA_SIGINFO | SA_RESTART;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGPROF, &sa, NULL);
        memset(&sev, 0, sizeof sev);
        sev.sigev_notify = 4; /* SIGEV_THREAD_ID: this (the main) thread */
        sev.sigev_signo = SIGPROF;
        sev._sigev_un._tid = (int) syscall(SYS_gettid);
        /* MP_PROF_CLOCK=wall: samples on the wall clock, so time blocked in calls shows too */
        const char *ck = getenv("MP_PROF_CLOCK");
        const clockid_t clk = (ck && strcmp(ck, "wall") == 0) ? CLOCK_MONOTONIC : CLOCK_THREAD_CPUTIME_ID;
        if (syscall(SYS_timer_create, clk, &sev, &sProfTimer) != 0) {
            fprintf(stderr, "mp-prof: timer_create failed\n");
            sProfState = 3;
            return;
        }
        memset(&its, 0, sizeof its);
        its.it_interval.tv_sec = us / 1000000; its.it_interval.tv_nsec = (us % 1000000) * 1000;
        its.it_value = its.it_interval;
        syscall(SYS_timer_settime, sProfTimer, 0, &its, NULL);
        sProfState = 2;
    } else if (sProfState == 2 && tick > sProfTo) {
        struct itimerspec its;
        memset(&its, 0, sizeof its);
        syscall(SYS_timer_settime, sProfTimer, 0, &its, NULL);
        sProfState = 3;
    }
}

void __real_portHitchSimSpan(unsigned long long us);

#define MP_BUCKETS 64 /* 1 ms each; the last one collects everything above */
static unsigned long long sCount, sTotalUs, sMaxUs;
static unsigned long long sBucket[MP_BUCKETS];
static unsigned long long sTop[8];
static int sOn = -1;
static const char *sBenchPath;
static unsigned int *sBenchTick, *sBenchUs, *sBenchCpu, *sBenchDraws;
static unsigned long long sBenchCpuLast;
static unsigned int sBenchN;
#define MP_BENCH_MAX 200000
/* video-build symbols, absent in headless builds (weak: NULL there) */
extern unsigned long long mp_tri_stat[16] __attribute__((weak));
extern unsigned long long mp_bump_hist[1024] __attribute__((weak)); /* gfx_pc.cpp */
extern int ge_shot_force __attribute__((weak));          /* video.c */
extern unsigned int g_PortGfxDraws __attribute__((weak)); /* gfx_pc.cpp: GL draws so far */

static void mpBenchWrite(void)
{
    FILE *f;
    unsigned int i;
    if (sBenchPath == NULL || (f = fopen(sBenchPath, "w")) == NULL) return;
    for (i = 0; i < sBenchN; i++) fprintf(f, "%u %u %u %u\n", sBenchTick[i], sBenchUs[i], sBenchCpu[i], sBenchDraws[i]);
    fclose(f);
    fprintf(stderr, "mp-bench: %u spans written to %s\n", sBenchN, sBenchPath);
    if (mp_tri_stat != NULL) /* gfx_pc.cpp (absent in headless builds) */
        fprintf(stderr, "mp-tri: calls %llu past-cull %llu recompute %llu verts-reused %llu verts-built %llu rect-tris %llu old-rule-recompute %llu\n",
                mp_tri_stat[5], mp_tri_stat[0], mp_tri_stat[1], mp_tri_stat[2], mp_tri_stat[3], mp_tri_stat[4], mp_tri_stat[6]);
    if (mp_tri_stat != NULL)
        fprintf(stderr, "mp-tri: 3D no-reuse detail/sky %llu capturing %llu cmd-gap %llu, rect second tris reusing %llu\n",
                mp_tri_stat[7], mp_tri_stat[8], mp_tri_stat[9], mp_tri_stat[10]);
    if (mp_tri_stat != NULL)
        fprintf(stderr, "mp-tri: rect recomputes: serial %llu fingerprint %llu texture flag %llu\n", mp_tri_stat[11], mp_tri_stat[12], mp_tri_stat[13]);
    if (mp_bump_hist != NULL) { /* the 8 biggest causes of rect recomputes */
        int k, top;
        unsigned char used[1024];
        memset(used, 0, sizeof(used));
        for (k = 0; k < 8; k++) {
            int j, best = -1;
            for (j = 0; j < 1024; j++)
                if (!used[j] && mp_bump_hist[j] != 0 && (best < 0 || mp_bump_hist[j] > mp_bump_hist[best])) best = j;
            if (best < 0) break;
            used[best] = 1; top = best;
            fprintf(stderr, "mp-tri: rect recompute after op %02x (%s) %llu\n", top & 0xff,
                    (top & 0x400) ? "drawing cmd handler" : (top & 0x200) ? "handler" : (top & 0x100) ? "run loop" : "?", mp_bump_hist[top]);
        }
    }
}

static void mpSimProfReport(void)
{
    int i;
    unsigned long long acc = 0, p50 = 0, p99 = 0, p999 = 0;
    if (sCount == 0) return;
    for (i = 0; i < MP_BUCKETS; i++) {
        acc += sBucket[i];
        if (!p50 && acc * 2 >= sCount) p50 = i + 1;
        if (!p99 && acc * 100 >= sCount * 99) p99 = i + 1;
        if (!p999 && acc * 1000 >= sCount * 999) p999 = i + 1;
    }
    fprintf(stderr, "mp-simprof: spans=%llu mean=%.2fms p50<=%llums p99<=%llums p99.9<=%llums max=%.2fms over16.6=%llu\n",
            sCount, sTotalUs / 1000.0 / sCount, p50, p99, p999, sMaxUs / 1000.0,
            (unsigned long long)0 + (sCount - (sBucket[0] + sBucket[1] + sBucket[2] + sBucket[3] + sBucket[4] + sBucket[5] + sBucket[6] + sBucket[7] + sBucket[8] + sBucket[9] + sBucket[10] + sBucket[11] + sBucket[12] + sBucket[13] + sBucket[14] + sBucket[15] + sBucket[16])));
    fprintf(stderr, "mp-simprof: worst spans (ms):");
    for (i = 0; i < 8; i++) fprintf(stderr, " %.2f", sTop[i] / 1000.0);
    fprintf(stderr, "\n");
}

void __wrap_portHitchSimSpan(unsigned long long us)
{
    int i, b;
    if (sOn < 0) {
        const char *e = getenv("MP_SIMPROF");
        sOn = (e && e[0] == '1');
        if (sOn) atexit(mpSimProfReport);
        sBenchPath = getenv("MP_BENCH");
        if (sBenchPath != NULL && sBenchPath[0] != '\0') {
            sBenchTick = malloc(MP_BENCH_MAX * sizeof(unsigned int));
            sBenchUs = malloc(MP_BENCH_MAX * sizeof(unsigned int));
            sBenchCpu = malloc(MP_BENCH_MAX * sizeof(unsigned int));
            sBenchDraws = malloc(MP_BENCH_MAX * sizeof(unsigned int));
            if (sBenchTick != NULL && sBenchUs != NULL && sBenchCpu != NULL && sBenchDraws != NULL) atexit(mpBenchWrite); else sBenchPath = NULL;
        } else {
            sBenchPath = NULL;
        }
        sProfPath = getenv("MP_PROF");
        if (sProfPath != NULL && sProfPath[0] != '\0' && (sProf = malloc(MP_PROF_MAX * 2 * sizeof(unsigned int))) != NULL) {
            const char *f = getenv("MP_PROF_FROM"), *t = getenv("MP_PROF_TO");
            if (f) sProfFrom = atoi(f);
            if (t) sProfTo = atoi(t);
            sProfScan = getenv("MP_PROF_SCAN") != NULL;
            sProfState = 1;
            atexit(mpProfWrite);
        } else {
            sProfPath = NULL;
        }
    }
    if (sProfState == 1 || sProfState == 2) {
        extern int g_GlobalTickCount;
        mpProfTick(g_GlobalTickCount);
    }
    {   /* MP_SHOTTICK=<t>: a screenshot at game tick t (GE_SHOT counts frames from boot, loading
         * included, so the same GE_SHOT frame falls on different ticks from run to run) */
        static int shot_tick = -2;
        extern int g_GlobalTickCount;
        if (shot_tick == -2) { const char *e = getenv("MP_SHOTTICK"); shot_tick = e ? atoi(e) : -1; }
        if (shot_tick >= 0 && g_GlobalTickCount >= shot_tick) {
            if (&ge_shot_force != NULL) ge_shot_force = 1;
            shot_tick = -1;
        }
    }
    if (sBenchPath != NULL && sBenchN < MP_BENCH_MAX) {
        extern int g_GlobalTickCount;
        sBenchTick[sBenchN] = (unsigned int) g_GlobalTickCount;
        struct timespec ts;
        unsigned long long cpu;
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
        cpu = (unsigned long long) ts.tv_sec * 1000000ull + (unsigned long long) ts.tv_nsec / 1000ull;
        sBenchUs[sBenchN] = (unsigned int) us;
        sBenchCpu[sBenchN] = sBenchCpuLast ? (unsigned int) (cpu - sBenchCpuLast) : 0;
        sBenchCpuLast = cpu;
        sBenchDraws[sBenchN] = (&g_PortGfxDraws != NULL) ? g_PortGfxDraws : 0;
        sBenchN++;
    }
    if (sOn) {
        sCount++;
        sTotalUs += us;
        if (us > sMaxUs) sMaxUs = us;
        b = (int)(us / 1000);
        if (b >= MP_BUCKETS) b = MP_BUCKETS - 1;
        sBucket[b]++;
        for (i = 0; i < 8; i++) {
            if (us > sTop[i]) {
                int j;
                for (j = 7; j > i; j--) sTop[j] = sTop[j - 1];
                sTop[i] = us;
                break;
            }
        }
    }
    __real_portHitchSimSpan(us);
}

/* MP_FRAMES=<file>: every presented frame (Midas's hitch log hook, linked with
 * -Wl,--wrap=portHitchFrame), written at exit as "tick interval-us run-us swap-us limiter-us" lines:
 * the time from one present to the next, as the display sees it. Midas versions that time gfx_run
 * differently still compare on these. */
#if defined(GE_VIDEO) /* video builds only: headless ones present no frames */
void __real_portHitchFrame(unsigned long long interval_us, unsigned long long run_us,
                           unsigned long long swap_us, unsigned long long lim_us, unsigned int draws);
#define MP_FRAMES_MAX 200000
static unsigned int (*sFrames)[5];
static unsigned int sFramesN;
static const char *sFramesPath;
static int sFramesOn = -1;

static void mpFramesWrite(void)
{
    FILE *f;
    unsigned int i;
    if (sFramesPath == NULL || (f = fopen(sFramesPath, "w")) == NULL) return;
    for (i = 0; i < sFramesN; i++)
        fprintf(f, "%u %u %u %u %u\n", sFrames[i][0], sFrames[i][1], sFrames[i][2], sFrames[i][3], sFrames[i][4]);
    fclose(f);
    fprintf(stderr, "mp-frames: %u frames written to %s\n", sFramesN, sFramesPath);
}

void __wrap_portHitchFrame(unsigned long long interval_us, unsigned long long run_us,
                           unsigned long long swap_us, unsigned long long lim_us, unsigned int draws)
{
    if (sFramesOn < 0) {
        sFramesPath = getenv("MP_FRAMES");
        sFramesOn = sFramesPath != NULL && sFramesPath[0] != '\0' &&
                    (sFrames = malloc(MP_FRAMES_MAX * sizeof *sFrames)) != NULL;
        if (sFramesOn) atexit(mpFramesWrite);
    }
    if (sFramesOn && sFramesN < MP_FRAMES_MAX) {
        extern int g_GlobalTickCount;
        sFrames[sFramesN][0] = (unsigned int) g_GlobalTickCount;
        sFrames[sFramesN][1] = (unsigned int) interval_us;
        sFrames[sFramesN][2] = (unsigned int) run_us;
        sFrames[sFramesN][3] = (unsigned int) swap_us;
        sFrames[sFramesN][4] = (unsigned int) lim_us;
        sFramesN++;
    }
    __real_portHitchFrame(interval_us, run_us, swap_us, lim_us, draws);
}
#endif
