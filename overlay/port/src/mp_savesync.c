/* MidasPinedra: saves reach the SD card when they are written.
 *
 * Midas writes its saves, settings, profiles and lists with fopen/fclose and replaces midas.sav
 * by renaming a new copy into place. Linux keeps those writes in memory for up to ~30 s before
 * they go to the card, so switching the MiSTer off just after a save could lose it (on exFAT, a
 * renamed file can even come back empty). Linked with -Wl,--wrap=fclose,--wrap=rename, every
 * file the game closes after writing is flushed to the card first (logs excepted: they are
 * written often and matter less), and every rename is followed by a sync of the folder it
 * landed in. A save costs a few milliseconds on the card, at the end of a mission or in a menu.
 * Each sync is noted in the log ("midaspinedra: synced <file> in <ms> ms"). MP_NOSYNC=1 turns
 * it off.
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MP_PATH 1024   /* <limits.h> here is libultra's, without MP_PATH */

int __real_fclose(FILE *f);
int __real_rename(const char *from, const char *to);

static double mpNowMs(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

static int mpSyncOff(void)
{
    static int off = -1;
    if (off < 0) {
        const char *e = getenv("MP_NOSYNC");
        off = (e != NULL && e[0] != '\0' && e[0] != '0');
    }
    return off;
}

/* a log: under a Logs folder, or a .log file */
static int mpIsLog(const char *p)
{
    size_t n = strlen(p);
    return strstr(p, "/Logs/") != NULL || (n >= 4 && strcmp(p + n - 4, ".log") == 0);
}

int __wrap_fclose(FILE *f)
{
    if (f != NULL && !mpSyncOff()) {
        int fd = fileno(f);
        int fl = fd >= 0 ? fcntl(fd, F_GETFL) : -1;
        struct stat st;

        if (fl >= 0 && (fl & O_ACCMODE) != O_RDONLY && fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
            char link[64], path[MP_PATH];
            ssize_t n;

            snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
            n = readlink(link, path, sizeof(path) - 1);
            path[n > 0 ? n : 0] = '\0';
            if (n <= 0 || !mpIsLog(path)) {
                double t0 = mpNowMs();
                fflush(f);
                fsync(fd);
                fprintf(stderr, "midaspinedra: synced %s in %.1f ms\n", n > 0 ? path : "?", mpNowMs() - t0);
            }
        }
    }
    return __real_fclose(f);
}

int __wrap_rename(const char *from, const char *to)
{
    int r = __real_rename(from, to);

    if (r == 0 && to != NULL && !mpSyncOff() && !mpIsLog(to)) {
        char dir[MP_PATH];
        const char *slash = strrchr(to, '/');
        int fd;

        if (slash == NULL) {
            snprintf(dir, sizeof(dir), ".");
        } else {
            snprintf(dir, sizeof(dir), "%.*s", (int) (slash == to ? 1 : slash - to), to);
        }
        if ((fd = open(dir, O_RDONLY | O_DIRECTORY)) >= 0) {
            double t0 = mpNowMs();
            fsync(fd);
            close(fd);
            fprintf(stderr, "midaspinedra: synced %s/ in %.1f ms\n", dir, mpNowMs() - t0);
        }
    }
    return r;
}
