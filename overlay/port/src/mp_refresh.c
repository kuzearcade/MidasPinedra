/*
 * MidasPinedra overlay: paces the game to the screen's refreshes with the Pinedra driver's
 * pnd_gl_wait_before_refresh (SDK 0.5.89, docs/05-driver-calls.md "Less input delay").
 *
 * Before, a 60.00 Hz timer paced the game and the frame limiter slept between drawing and the swap,
 * so each frame held input that was already old, and the timer drifted against the screen's
 * 59.94/59.97 Hz: a press took 33 or 50 ms to the screen, depending on the drift. Now the pump
 * (pcsched.c) waits until MP_REFRESHWAIT microseconds before a refresh, the game reads the pads
 * right after it, and the frame is swapped at once (swap interval 0, the limiter is skipped).
 *
 *   MP_REFRESHWAIT     auto (the default): the wait follows the game. The pads must be read early
 *                      enough for the frame to be finished by the refresh, but not so early that it
 *                      is finished before the refresh one earlier: with swap interval 0 the GPU shows
 *                      a frame at the first refresh after it is done, so a frame that lands now
 *                      before and now after a refresh replaces its neighbour, and a frame is skipped.
 *                      So the wait is the main thread's time from the pump to the swap in the third
 *                      slowest of the last 64 frames, plus MP_REFRESHGPU (default 14000 us: what the
 *                      GPU needs after the swap in nearly every frame), between 6 and 32 ms, unless
 *                      the quickest of those frames would then be done before the refresh one
 *                      earlier: then it is halfway.
 *                      N: a fixed wait of N microseconds. 0: the old pacing (timer, limiter and the
 *                      swap's vertical sync).
 *   MP_REFRESHGPU=N    auto: the GPU's time after the swap to allow for, in microseconds.
 *   MP_FRAMEINFO=1     measuring only (pnd_gl_frame_info costs 3-5 % of a core): for every frame shown,
 *                      the time from the pump to the GPU finishing it and to the refresh that showed
 *                      it, printed every 600 frames and at the end. =2 also writes every pump and
 *                      frame to /tmp/mp_frameinfo.txt at the end.
 *   MP_REFRESHVSYNC=1  test switch: wait for the refresh but keep the game's swap interval.
 *
 * The wait is used only while the driver knows the refreshes and they match the game's tick rate
 * (within 3 %); otherwise, as at the start and with variable refresh, the old timer paces.
 * The calls are looked up with dlsym: an older driver, or the desktop build, keeps the old pacing.
 * Original code, MIT licensed.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* auto: the wait before a pump is known (and its bounds), and what the GPU needs after the swap in
 * nearly every frame (measured with MP_FRAMEINFO=2: 5.5 ms in the quickest frames, 99 % of frames
 * within 11.3-12 ms and the slowest 14 ms on stage 33; docs/performance.md "Input delay") */
#define MP_REFRESHWAIT_START 23000u
#define MP_REFRESHWAIT_MIN 6000u
#define MP_REFRESHWAIT_MAX 32000u
#define MP_REFRESHGPU_DEFAULT 14000u
#define MP_REFRESHGPU_MIN 5000u   /* the GPU's time after the swap in the quickest frames */

typedef struct {
    uint32_t frame;
    uint64_t swap_ns, done_ns, shown_ns, shown_refresh;
} mpFrameTimes;   /* pinedra.h pnd_gl_frame_times */

static int (*sWaitFn)(uint32_t usec);
static int (*sRefreshFn)(uint64_t *last_ns, uint32_t *period_ns, uint64_t *count);
static int (*sFrameFn)(uint32_t frame, mpFrameTimes *out);
static int sInit;
static unsigned int sUsec;
static int sAuto;
static unsigned int sGpuUs = MP_REFRESHGPU_DEFAULT;
static uint64_t sLastPumpNs;
static unsigned int sC[64], sCn;   /* auto: pump to swap, us, the last 64 frames */
static unsigned long long sChanges;
static volatile int sActive;   /* the last pump was paced by the wait */
static unsigned long long sWaited, sFallback;

static uint64_t mpNowNs(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t) t.tv_sec * 1000000000ull + (uint64_t) t.tv_nsec;
}

/* ---- MP_FRAMEINFO */
#define MP_FI_MAX 200000
static int sInfoOn;
static uint64_t sPumpNs[32];
static unsigned int sPumpU[32];   /* the wait in force at that pump */
static unsigned int sPumpN;
static uint32_t sLastFrame;
static unsigned int *sDone, *sShown, *sSpare, *sAim;   /* us: pump to GPU done, to shown, done to shown; wait */
static unsigned int sFiN, sFiFrom, sNotShown;
static uint32_t sPeriodNs;
/* MP_FRAMEINFO=2: also every pump and frame as raw lines in /tmp/mp_frameinfo.txt at the end */
#define MP_RAW_MAX 20000
static int sRaw;
static uint64_t (*sRawPump)[3];   /* pump time, last refresh, refresh count */
static mpFrameTimes *sRawFrame;
static unsigned int sRawPumpN, sRawFrameN;

static void mpRawWrite(void)
{
    FILE *fp = fopen("/tmp/mp_frameinfo.txt", "w");
    unsigned int i;
    if (fp == NULL) return;
    for (i = 0; i < sRawPumpN; i++)
        fprintf(fp, "P %llu %llu %llu\n", (unsigned long long) sRawPump[i][0], (unsigned long long) sRawPump[i][1],
                (unsigned long long) sRawPump[i][2]);
    for (i = 0; i < sRawFrameN; i++)
        fprintf(fp, "F %u %llu %llu %llu %llu\n", sRawFrame[i].frame, (unsigned long long) sRawFrame[i].swap_ns,
                (unsigned long long) sRawFrame[i].done_ns, (unsigned long long) sRawFrame[i].shown_ns,
                (unsigned long long) sRawFrame[i].shown_refresh);
    fclose(fp);
}

static int mpCmpU(const void *a, const void *b)
{
    const unsigned int x = *(const unsigned int *) a, y = *(const unsigned int *) b;
    return (x > y) - (x < y);
}

static void mpFiLine(const char *what, unsigned int *v, unsigned int n)
{
    unsigned long long sum = 0;
    unsigned int i, *s;
    if (n == 0 || (s = malloc(n * sizeof *s)) == NULL) return;
    memcpy(s, v, n * sizeof *s);
    qsort(s, n, sizeof *s, mpCmpU);
    for (i = 0; i < n; i++) sum += s[i];
    fprintf(stderr, "  %-14s mean %5.1f  min %5.1f  p50 %5.1f  p90 %5.1f  p99 %5.1f  max %5.1f ms\n", what,
            sum / (double) n / 1000.0, s[0] / 1000.0, s[n / 2] / 1000.0, s[n * 9 / 10] / 1000.0,
            s[n * 99 / 100] / 1000.0, s[n - 1] / 1000.0);
    free(s);
}

static void mpFiReport(unsigned int from)
{
    const unsigned int n = sFiN - from;
    unsigned int i, late = 0;
    if (n == 0) return;
    for (i = from; i < sFiN; i++) {
        /* shown a refresh after the one the wait aimed at */
        if (sUsec != 0 && sShown[i] > sAim[i] + sPeriodNs / 2000u) late++;
    }
    fprintf(stderr, "midaspinedra: frame times, %u frames shown (wait %s%u us, refresh %.3f ms, %u not shown, "
            "%llu pumps paced by the wait, %llu by the timer, %llu wait changes%s):\n",
            n, sAuto ? "now " : "", sUsec, sPeriodNs / 1e6, sNotShown, sWaited, sFallback, sChanges,
            sUsec ? "" : ", old pacing");
    if (sUsec) fprintf(stderr, "  shown a refresh late: %u\n", late);
    mpFiLine("pump to done", sDone + from, n);
    mpFiLine("pump to shown", sShown + from, n);
    mpFiLine("done to shown", sSpare + from, n);
}

static void mpFiExit(void)
{
    fprintf(stderr, "midaspinedra: whole run:\n");
    mpFiReport(0);
}

static void mpFiOne(const mpFrameTimes *tp)
{
    const mpFrameTimes t = *tp;
    uint64_t base = 0;
    unsigned int i;
    unsigned int aim = sUsec;
    for (i = 0; i < 32u; i++) {   /* the last pump before the frame's swap: where its input was read */
        if (sPumpNs[i] < t.swap_ns && sPumpNs[i] > base) {
            base = sPumpNs[i];
            aim = sPumpU[i];
        }
    }
    if (base == 0 || t.done_ns < base || t.shown_ns < t.done_ns || sFiN >= MP_FI_MAX) return;
    sDone[sFiN] = (unsigned int) ((t.done_ns - base) / 1000u);
    sShown[sFiN] = (unsigned int) ((t.shown_ns - base) / 1000u);
    sSpare[sFiN] = (unsigned int) ((t.shown_ns > t.done_ns ? t.shown_ns - t.done_ns : 0) / 1000u);
    sAim[sFiN] = aim;
    sFiN++;
    if (sFiN - sFiFrom >= 600u) {
        mpFiReport(sFiFrom);
        sFiFrom = sFiN;
    }
}

/* every frame in turn by its number: 2 all known, 1 still on its way (asked again at the next pump),
 * 0 no longer kept (start again from the last frame shown) */
static void mpFiSample(uint64_t pump_ns)
{
    mpFrameTimes t;
    int k, n = 0;
    sPumpU[sPumpN % 32u] = sUsec;
    sPumpNs[sPumpN++ % 32u] = pump_ns;
    if (sRaw && sRawPumpN < MP_RAW_MAX) {
        uint64_t last = 0, count = 0;
        sRefreshFn(&last, NULL, &count);
        sRawPump[sRawPumpN][0] = pump_ns;
        sRawPump[sRawPumpN][1] = last;
        sRawPump[sRawPumpN][2] = count;
        sRawPumpN++;
    }
    if (sLastFrame == 0) {
        if (sFrameFn(0, &t) == 2) sLastFrame = t.frame;
        return;
    }
    while (n++ < 8 && (k = sFrameFn(sLastFrame + 1, &t)) != 1) {
        if (k == 0) {
            if (sFrameFn(0, &t) == 2 && t.frame > sLastFrame) sLastFrame = t.frame;
            return;
        }
        sLastFrame = t.frame;
        if (sRaw && sRawFrameN < MP_RAW_MAX) sRawFrame[sRawFrameN++] = t;
        if (t.shown_ns == 0) sNotShown++;
        else mpFiOne(&t);
    }
}

static void mpRefreshInit(void)
{
    const char *e;
    int off;
    if (sInit) return;
    sInit = 1;
    e = getenv("MP_REFRESHWAIT");
    sAuto = e == NULL || *e == '\0' || strcmp(e, "auto") == 0;
    sUsec = sAuto ? MP_REFRESHWAIT_START : (unsigned int) strtoul(e, NULL, 10);
    off = sUsec == 0;
    e = getenv("MP_REFRESHGPU");
    if (e != NULL && *e != '\0') sGpuUs = (unsigned int) strtoul(e, NULL, 10);
    if (sUsec > 100000u) sUsec = 100000u;
    sRefreshFn = (int (*)(uint64_t *, uint32_t *, uint64_t *)) dlsym(RTLD_DEFAULT, "pnd_gl_refresh_info");
    if (sUsec != 0) {
        sWaitFn = (int (*)(uint32_t)) dlsym(RTLD_DEFAULT, "pnd_gl_wait_before_refresh");
        if (sWaitFn == NULL || sRefreshFn == NULL) sUsec = 0;
    }
    e = getenv("MP_FRAMEINFO");
    if (e != NULL && atoi(e) > 0 && sRefreshFn != NULL) {
        sFrameFn = (int (*)(uint32_t, mpFrameTimes *)) dlsym(RTLD_DEFAULT, "pnd_gl_frame_info");
        sDone = malloc(MP_FI_MAX * sizeof *sDone);
        sShown = malloc(MP_FI_MAX * sizeof *sShown);
        sSpare = malloc(MP_FI_MAX * sizeof *sSpare);
        sAim = malloc(MP_FI_MAX * sizeof *sAim);
        sInfoOn = sFrameFn != NULL && sDone != NULL && sShown != NULL && sSpare != NULL && sAim != NULL;
        if (sInfoOn) atexit(mpFiExit);
        if (sInfoOn && atoi(e) >= 2) {
            sRawPump = malloc(MP_RAW_MAX * sizeof *sRawPump);
            sRawFrame = malloc(MP_RAW_MAX * sizeof *sRawFrame);
            sRaw = sRawPump != NULL && sRawFrame != NULL;
            if (sRaw) atexit(mpRawWrite);
        }
    }
    if (sUsec != 0)
        fprintf(stderr, "midaspinedra: frames paced to the screen's refreshes, input read %s%u us before one%s\n",
                sAuto ? "(auto, from) " : "", sUsec, sInfoOn ? " (MP_FRAMEINFO on)" : "");
    else
        fprintf(stderr, "midaspinedra: frames paced by the game's timer (%s)%s\n",
                off ? "MP_REFRESHWAIT=0" : "the driver has no pnd_gl_wait_before_refresh",
                sInfoOn ? " (MP_FRAMEINFO on)" : "");
}

/* 1: the refresh wait paces the frames (the swap must not wait for the vertical sync) */
int portRefreshWaitOn(void)
{
    static int keep = -1;
    mpRefreshInit();
    if (keep < 0) {
        const char *e = getenv("MP_REFRESHVSYNC");   /* test switch: keep the game's swap interval */
        keep = e != NULL && atoi(e) > 0;
    }
    return sUsec != 0 && !keep;
}

/* Called just before each swap. Auto: notes the main thread's time from the pump to the swap and
 * moves the wait after it each 8 frames: up when it is 0.5 ms too short, down when it is 1.5 ms too
 * long (no back and forth). 1: the last pump was paced by the wait, so the frame limiter stands aside
 * and the frame is swapped at once. */
int portRefreshBeforeSwap(void)
{
    if (sAuto && sUsec != 0 && sLastPumpNs != 0) {
        const uint64_t c = mpNowNs() - sLastPumpNs;
        sC[sCn++ % 64u] = c < 100000000ull ? (unsigned int) (c / 1000u) : 100000u;
        if ((sCn & 7u) == 0) {
            unsigned int i, j, top[3] = { 0, 0, 0 }, low[3] = { ~0u, ~0u, ~0u }, want, hi, lo;
            const unsigned int n = sCn < 64u ? sCn : 64u;
            const unsigned int period = sPeriodNs ? sPeriodNs / 1000u : 16667u;
            for (i = 0; i < n; i++) {   /* the third longest and shortest: lone frames don't count */
                unsigned int v = sC[i], w = sC[i];
                for (j = 0; j < 3; j++) {
                    if (v > top[j]) {
                        const unsigned int t = top[j];
                        top[j] = v;
                        v = t;
                    }
                    if (w < low[j]) {
                        const unsigned int t = low[j];
                        low[j] = w;
                        w = t;
                    }
                }
            }
            hi = top[2] + sGpuUs;              /* the latest the slow frames are done */
            lo = low[2] + MP_REFRESHGPU_MIN;   /* the earliest the quick ones are done */
            /* finished by the refresh aimed at (wait >= hi), but not before the one earlier
             * (wait - period < lo, with 1.5 ms to spare); when the frames spread wider than that,
             * halfway between */
            want = hi + 1500u <= lo + period ? hi : (hi + lo + period - 1500u) / 2u;
            if (want < MP_REFRESHWAIT_MIN) want = MP_REFRESHWAIT_MIN;
            if (want > MP_REFRESHWAIT_MAX) want = MP_REFRESHWAIT_MAX;
            if (want > sUsec + 500u) {
                sUsec = want;
                sChanges++;
            } else if (want + 1500u < sUsec) {
                /* in one step: frames that ran early cross the refresh before their own once */
                sUsec = want;
                sChanges++;
            }
        }
    }
    return sActive;
}

/* Called by the pump once a tick, in place of its timer sleep. 1: waited for the refresh, the pump
 * skips its own pacing; 0: the pump paces by its timer as before. */
int portRefreshWait(long long tickhz)
{
    int waited = 0;
    mpRefreshInit();
    if (sUsec != 0 || sInfoOn) {
        uint32_t period = 0;
        const int known = sRefreshFn(NULL, &period, NULL) && period != 0;
        if (known) sPeriodNs = period;
        if (sUsec != 0 && known && tickhz > 0) {
            const long long d = (long long) period * tickhz - 1000000000ll;
            if (d < 30000000ll && d > -30000000ll) waited = sWaitFn(sUsec);
        }
        if (sUsec != 0) {
            if (waited) sWaited++;
            else sFallback++;
        }
        sActive = waited;
        sLastPumpNs = mpNowNs();
        if (sInfoOn) mpFiSample(sLastPumpNs);
    }
    return waited;
}
