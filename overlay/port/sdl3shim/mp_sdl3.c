/*
 * MidasPinedra: SDL3 calls Project Midas makes, implemented on SDL2 (see SDL3/SDL.h in this
 * folder). Original code. A name in parentheses, as in (SDL_Init)(f), calls SDL2's own function
 * where the header has a macro of the same name.
 */
#define _GNU_SOURCE
#include "SDL3/SDL.h"
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

/* ---------------------------------------------------------------- threads, time */

static pthread_t s_MainThread;
static struct timespec s_T0;

__attribute__((constructor)) static void mp3_ctor(void)
{
    s_MainThread = pthread_self();
    clock_gettime(CLOCK_MONOTONIC, &s_T0);
}

bool mp3_IsMainThread(void) { return pthread_equal(pthread_self(), s_MainThread) != 0; }

static int mp3_env_int(const char *name, int dflt)
{
    const char *e = getenv(name);
    return (e != NULL && *e != '\0') ? atoi(e) : dflt;
}

/* Midas 1.1.0 mixes sound on its own time-critical thread. On the MiSTer it goes to core 1, beside
 * the GPU driver: on core 0 it preempts the game and the renderer in the middle of a frame (heavy
 * single-player views 27.1 against 25.2 ms a frame, armed 4-player 19.2 against 17.8 ms, measured
 * 2026-12-30). MP_AUDIOCORE=N picks another core, -1 leaves it where it started. Its priority makes
 * no measurable difference. */
bool mp3_SetCurrentThreadPriority(SDL_ThreadPriority p)
{
    if (p == SDL_THREAD_PRIORITY_TIME_CRITICAL) {
#if defined(__arm__)
        const int core = mp3_env_int("MP_AUDIOCORE", 1);
#else
        const int core = mp3_env_int("MP_AUDIOCORE", -1);
#endif
        if (core >= 0) {
            cpu_set_t set;
            CPU_ZERO(&set);
            CPU_SET(core, &set);
            sched_setaffinity(0, sizeof(set), &set);
            fprintf(stderr, "midaspinedra: audio thread on core %d\n", core);
        }
    }
    return SDL_SetThreadPriority(p) == 0;
}

Uint64 mp3_GetTicksNS(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (Uint64) (t.tv_sec - s_T0.tv_sec) * SDL_NS_PER_SECOND + (Uint64) t.tv_nsec - (Uint64) s_T0.tv_nsec;
}

void mp3_DelayNS(Uint64 ns)
{
    struct timespec t = { (time_t) (ns / SDL_NS_PER_SECOND), (long) (ns % SDL_NS_PER_SECOND) };
    while (nanosleep(&t, &t) != 0 && errno == EINTR) {
    }
}

/* sleep to about 1 ms short of the deadline, then spin on the clock for the rest */
void mp3_DelayPrecise(Uint64 ns)
{
    const Uint64 end = mp3_GetTicksNS() + ns;
    if (ns > SDL_NS_PER_MS) {
        mp3_DelayNS(ns - SDL_NS_PER_MS);
    }
    while (mp3_GetTicksNS() < end) {
    }
}

bool mp3_GetCurrentTime(SDL_Time *t)
{
    struct timespec ts;
    if (t == NULL || clock_gettime(CLOCK_REALTIME, &ts) != 0) {
        return false;
    }
    *t = (SDL_Time) ts.tv_sec * (SDL_Time) SDL_NS_PER_SECOND + ts.tv_nsec;
    return true;
}

bool mp3_TimeToDateTime(SDL_Time t, SDL_DateTime *dt, bool local)
{
    struct tm tm;
    time_t secs = (time_t) (t / (SDL_Time) SDL_NS_PER_SECOND);
    if (dt == NULL || (local ? localtime_r(&secs, &tm) : gmtime_r(&secs, &tm)) == NULL) {
        return false;
    }
    dt->year = tm.tm_year + 1900;
    dt->month = tm.tm_mon + 1;
    dt->day = tm.tm_mday;
    dt->hour = tm.tm_hour;
    dt->minute = tm.tm_min;
    dt->second = tm.tm_sec;
    dt->nanosecond = (int) (t % (SDL_Time) SDL_NS_PER_SECOND);
    dt->day_of_week = tm.tm_wday;
    dt->utc_offset = (int) tm.tm_gmtoff;
    return true;
}

/* ---------------------------------------------------------------- init, misc */

static void mp3_defaults(void)
{
    static int done;
    if (done) {
        return;
    }
    done = 1;
    /* SDL3 names face buttons by position (SOUTH, EAST...); SDL2 by label on Nintendo pads unless
     * told otherwise */
    (SDL_SetHint)(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, "0");
}

bool mp3_Init(Uint32 flags)
{
    mp3_defaults();
    return (SDL_Init)(flags) == 0;
}

bool mp3_InitSubSystem(Uint32 flags)
{
    mp3_defaults();
    return (SDL_InitSubSystem)(flags) == 0;
}

bool mp3_ShowSimpleMessageBox(Uint32 flags, const char *title, const char *msg, SDL_Window *w)
{
    return (SDL_ShowSimpleMessageBox)(flags, title, msg, w) == 0;
}

bool mp3_CreateDirectory(const char *path)
{
    struct stat st;
    if (path == NULL) {
        return false;
    }
    if (mkdir(path, 0777) == 0 || (errno == EEXIST && stat(path, &st) == 0 && S_ISDIR(st.st_mode))) {
        return true;
    }
    SDL_SetError("can't create %s: %s", path, strerror(errno));
    return false;
}

int mp3_setenv(const char *name, const char *value, int overwrite) { return setenv(name, value, overwrite); }

void mp3_ShowOpenFileDialog(SDL_DialogFileCallback cb, void *ud, SDL_Window *w,
                            const SDL_DialogFileFilter *filters, int nfilters, const char *dir, bool many)
{
    (void) w; (void) filters; (void) nfilters; (void) dir; (void) many;
    SDL_SetError("no file dialogs on this system");
    if (cb != NULL) {
        cb(ud, NULL, -1);
    }
}

SDL_Surface *mp3_ConvertSurface(SDL_Surface *s, SDL_PixelFormat fmt) { return SDL_ConvertSurfaceFormat(s, fmt, 0); }

SDL_Surface *mp3_LoadPNG(const char *path)
{
    SDL_SetError("PNG loading is not available here (%s)", path ? path : "");
    return NULL;
}

/* ---------------------------------------------------------------- properties */

#define MP3_MAXPROPSETS 64
#define MP3_MAXPROPS 16
typedef struct {
    char name[48];
    int kind; /* 1 number, 2 string, 3 boolean */
    Sint64 num;
    char *str;
} mp3_prop;
typedef struct {
    int used;
    int n;
    mp3_prop p[MP3_MAXPROPS];
} mp3_propset;
static mp3_propset s_Props[MP3_MAXPROPSETS];
static SDL_SpinLock s_PropLock;

SDL_PropertiesID mp3_CreateProperties(void)
{
    int i;
    SDL_AtomicLock(&s_PropLock);
    for (i = 0; i < MP3_MAXPROPSETS; i++) {
        if (!s_Props[i].used) {
            memset(&s_Props[i], 0, sizeof(s_Props[i]));
            s_Props[i].used = 1;
            SDL_AtomicUnlock(&s_PropLock);
            return (SDL_PropertiesID) (i + 1);
        }
    }
    SDL_AtomicUnlock(&s_PropLock);
    SDL_SetError("out of property sets");
    return 0;
}

static mp3_propset *mp3_props(SDL_PropertiesID id)
{
    return (id >= 1 && id <= MP3_MAXPROPSETS && s_Props[id - 1].used) ? &s_Props[id - 1] : NULL;
}

void mp3_DestroyProperties(SDL_PropertiesID id)
{
    mp3_propset *ps = mp3_props(id);
    int i;
    if (ps == NULL) {
        return;
    }
    for (i = 0; i < ps->n; i++) {
        free(ps->p[i].str);
    }
    ps->used = 0;
}

static mp3_prop *mp3_prop_find(SDL_PropertiesID id, const char *name, int create)
{
    mp3_propset *ps = mp3_props(id);
    int i;
    if (ps == NULL || name == NULL) {
        return NULL;
    }
    for (i = 0; i < ps->n; i++) {
        if (strcmp(ps->p[i].name, name) == 0) {
            return &ps->p[i];
        }
    }
    if (!create || ps->n >= MP3_MAXPROPS) {
        return NULL;
    }
    i = ps->n++;
    memset(&ps->p[i], 0, sizeof(ps->p[i]));
    SDL_strlcpy(ps->p[i].name, name, sizeof(ps->p[i].name));
    return &ps->p[i];
}

bool mp3_SetNumberProperty(SDL_PropertiesID id, const char *name, Sint64 v)
{
    mp3_prop *p = mp3_prop_find(id, name, 1);
    if (p == NULL) {
        return false;
    }
    p->kind = 1;
    p->num = v;
    return true;
}

bool mp3_SetBooleanProperty(SDL_PropertiesID id, const char *name, bool v)
{
    mp3_prop *p = mp3_prop_find(id, name, 1);
    if (p == NULL) {
        return false;
    }
    p->kind = 3;
    p->num = v ? 1 : 0;
    return true;
}

bool mp3_SetStringProperty(SDL_PropertiesID id, const char *name, const char *v)
{
    mp3_prop *p = mp3_prop_find(id, name, 1);
    if (p == NULL) {
        return false;
    }
    free(p->str);
    p->str = v ? strdup(v) : NULL;
    p->kind = 2;
    return true;
}

Sint64 mp3_GetNumberProperty(SDL_PropertiesID id, const char *name, Sint64 def)
{
    mp3_prop *p = mp3_prop_find(id, name, 0);
    return (p != NULL && (p->kind == 1 || p->kind == 3)) ? p->num : def;
}

const char *mp3_GetStringProperty(SDL_PropertiesID id, const char *name, const char *def)
{
    mp3_prop *p = mp3_prop_find(id, name, 0);
    return (p != NULL && p->kind == 2) ? p->str : def;
}

bool mp3_GetBooleanProperty(SDL_PropertiesID id, const char *name, bool def)
{
    mp3_prop *p = mp3_prop_find(id, name, 0);
    return (p != NULL && (p->kind == 1 || p->kind == 3)) ? p->num != 0 : def;
}

/* ---------------------------------------------------------------- joysticks (instance ids) */

static int mp3_index_of(SDL_JoystickID id)
{
    int i, n = SDL_NumJoysticks();
    for (i = 0; i < n; i++) {
        if (SDL_JoystickGetDeviceInstanceID(i) == id) {
            return i;
        }
    }
    SDL_SetError("no joystick with instance id %d", (int) id);
    return -1;
}

SDL_JoystickID *mp3_GetJoysticks(int *count)
{
    int i, n = SDL_NumJoysticks();
    SDL_JoystickID *ids;
    if (n < 0) {
        n = 0;
    }
    ids = (SDL_JoystickID *) SDL_malloc(sizeof(*ids) * (size_t) (n + 1));
    if (ids == NULL) {
        if (count) *count = 0;
        return NULL;
    }
    for (i = 0; i < n; i++) {
        ids[i] = SDL_JoystickGetDeviceInstanceID(i);
    }
    ids[n] = 0;
    if (count) *count = n;
    return ids;
}

bool mp3_IsGamepad(SDL_JoystickID id)
{
    int i = mp3_index_of(id);
    return i >= 0 && SDL_IsGameController(i);
}

SDL_Gamepad *mp3_OpenGamepad(SDL_JoystickID id)
{
    int i = mp3_index_of(id);
    return i >= 0 ? SDL_GameControllerOpen(i) : NULL;
}

SDL_Joystick *mp3_OpenJoystick(SDL_JoystickID id)
{
    int i = mp3_index_of(id);
    return i >= 0 ? SDL_JoystickOpen(i) : NULL;
}

const char *mp3_GetJoystickNameForID(SDL_JoystickID id)
{
    int i = mp3_index_of(id);
    return i >= 0 ? SDL_JoystickNameForIndex(i) : NULL;
}

const char *mp3_GetGamepadNameForID(SDL_JoystickID id)
{
    int i = mp3_index_of(id);
    return i >= 0 ? SDL_GameControllerNameForIndex(i) : NULL;
}

SDL_GUID mp3_GetJoystickGUIDForID(SDL_JoystickID id)
{
    int i = mp3_index_of(id);
    SDL_GUID none;
    if (i >= 0) {
        return SDL_JoystickGetDeviceGUID(i);
    }
    memset(&none, 0, sizeof(none));
    return none;
}

Uint16 mp3_GetJoystickVendorForID(SDL_JoystickID id)
{
    int i = mp3_index_of(id);
    return i >= 0 ? SDL_JoystickGetDeviceVendor(i) : 0;
}

Uint16 mp3_GetJoystickProductForID(SDL_JoystickID id)
{
    int i = mp3_index_of(id);
    return i >= 0 ? SDL_JoystickGetDeviceProduct(i) : 0;
}

SDL_JoystickType mp3_GetJoystickTypeForID(SDL_JoystickID id)
{
    int i = mp3_index_of(id);
    return i >= 0 ? SDL_JoystickGetDeviceType(i) : SDL_JOYSTICK_TYPE_UNKNOWN;
}

/* SDL2 and SDL3 number the buttons alike up to the touchpad (SDL2's paddles 1-4 are SDL3's
 * right 1, left 1, right 2, left 2); SDL2 has no MISC2-6. */
bool mp3_GetGamepadButton(SDL_Gamepad *g, SDL_GamepadButton b)
{
    if ((int) b < 0 || (int) b >= SDL_CONTROLLER_BUTTON_MAX) {
        return false;
    }
    return SDL_GameControllerGetButton(g, (SDL_GameControllerButton) b) != 0;
}

const char *mp3_GetGamepadStringForButton(SDL_GamepadButton b)
{
    static const char *const more[] = { "misc2", "misc3", "misc4", "misc5", "misc6" };
    if ((int) b >= SDL_CONTROLLER_BUTTON_MAX && (int) b < SDL_GAMEPAD_BUTTON_COUNT) {
        return more[(int) b - SDL_CONTROLLER_BUTTON_MAX];
    }
    return SDL_GameControllerGetStringForButton((SDL_GameControllerButton) b);
}

SDL_GamepadButton mp3_GetGamepadButtonFromString(const char *s)
{
    static const char *const pos[] = { "south", "east", "west", "north" };
    int i;
    if (s == NULL) {
        return SDL_GAMEPAD_BUTTON_INVALID;
    }
    for (i = 0; i < 4; i++) {
        if (SDL_strcasecmp(s, pos[i]) == 0) {
            return (SDL_GamepadButton) i;
        }
    }
    return (SDL_GamepadButton) SDL_GameControllerGetButtonFromString(s);
}

SDL_GamepadType mp3_GetGamepadType(SDL_Gamepad *g)
{
    switch (SDL_GameControllerGetType(g)) {
    case SDL_CONTROLLER_TYPE_XBOX360: return SDL_GAMEPAD_TYPE_XBOX360;
    case SDL_CONTROLLER_TYPE_XBOXONE: return SDL_GAMEPAD_TYPE_XBOXONE;
    case SDL_CONTROLLER_TYPE_PS3: return SDL_GAMEPAD_TYPE_PS3;
    case SDL_CONTROLLER_TYPE_PS4: return SDL_GAMEPAD_TYPE_PS4;
    case SDL_CONTROLLER_TYPE_PS5: return SDL_GAMEPAD_TYPE_PS5;
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO: return SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO;
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT: return SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT;
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: return SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT;
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR;
    case SDL_CONTROLLER_TYPE_UNKNOWN: return g != NULL ? SDL_GAMEPAD_TYPE_STANDARD : SDL_GAMEPAD_TYPE_UNKNOWN;
    default: return SDL_GAMEPAD_TYPE_STANDARD;
    }
}

const char *mp3_GetGamepadStringForType(SDL_GamepadType t)
{
    switch (t) {
    case SDL_GAMEPAD_TYPE_STANDARD: return "standard";
    case SDL_GAMEPAD_TYPE_XBOX360: return "xbox360";
    case SDL_GAMEPAD_TYPE_XBOXONE: return "xboxone";
    case SDL_GAMEPAD_TYPE_PS3: return "ps3";
    case SDL_GAMEPAD_TYPE_PS4: return "ps4";
    case SDL_GAMEPAD_TYPE_PS5: return "ps5";
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO: return "switchpro";
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT: return "joyconleft";
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: return "joyconright";
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return "joyconpair";
    case SDL_GAMEPAD_TYPE_GAMECUBE: return "gamecube";
    case SDL_GAMEPAD_TYPE_STEAM: return "steam";
    default: return NULL;
    }
}

/* The mapping string read back as bindings: "a:b0", "leftx:a0", "lefttrigger:+a2", "dpup:h0.1",
 * "-lefty:a1~" ... (input prefix +/- = half axis, suffix ~ = inverted; output prefix +/- = half
 * of an output axis). */
static int mp3_parse_binding(const char *key, const char *val, SDL_GamepadBinding *b)
{
    int half_out = 0, half_in = 0, invert = 0;
    memset(b, 0, sizeof(*b));
    if (*key == '+' || *key == '-') {
        half_out = (*key == '+') ? 1 : -1;
        key++;
    }
    if (*val == '+' || *val == '-') {
        half_in = (*val == '+') ? 1 : -1;
        val++;
    }
    if (val[0] == 'b' && val[1] >= '0' && val[1] <= '9') {
        b->input_type = SDL_GAMEPAD_BINDTYPE_BUTTON;
        b->input.button = SDL_atoi(val + 1);
    } else if (val[0] == 'a' && val[1] >= '0' && val[1] <= '9') {
        b->input_type = SDL_GAMEPAD_BINDTYPE_AXIS;
        b->input.axis.axis = SDL_atoi(val + 1);
        invert = SDL_strchr(val, '~') != NULL;
        b->input.axis.axis_min = half_in > 0 ? 0 : -32768;
        b->input.axis.axis_max = half_in < 0 ? 0 : 32767;
        if (half_in < 0) {
            b->input.axis.axis_min = 0;
            b->input.axis.axis_max = -32768;
        }
        if (invert) {
            int t = b->input.axis.axis_min;
            b->input.axis.axis_min = b->input.axis.axis_max;
            b->input.axis.axis_max = t;
        }
    } else if (val[0] == 'h' && val[1] >= '0' && val[1] <= '9') {
        const char *dot = SDL_strchr(val, '.');
        b->input_type = SDL_GAMEPAD_BINDTYPE_HAT;
        b->input.hat.hat = SDL_atoi(val + 1);
        b->input.hat.hat_mask = dot ? SDL_atoi(dot + 1) : 0;
    } else {
        return 0;
    }
    {
        SDL_GameControllerAxis ax = SDL_GameControllerGetAxisFromString(key);
        if (ax != SDL_CONTROLLER_AXIS_INVALID) {
            const int trig = (ax == SDL_CONTROLLER_AXIS_TRIGGERLEFT || ax == SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
            b->output_type = SDL_GAMEPAD_BINDTYPE_AXIS;
            b->output.axis.axis = (SDL_GamepadAxis) ax;
            b->output.axis.axis_min = (trig || half_out > 0) ? 0 : -32768;
            b->output.axis.axis_max = half_out < 0 ? -32768 : 32767;
            if (half_out < 0) {
                b->output.axis.axis_min = 0;
            }
            return 1;
        }
    }
    {
        SDL_GamepadButton bt = mp3_GetGamepadButtonFromString(key);
        if (bt != SDL_GAMEPAD_BUTTON_INVALID) {
            b->output_type = SDL_GAMEPAD_BINDTYPE_BUTTON;
            b->output.button = bt;
            return 1;
        }
    }
    return 0;
}

SDL_GamepadBinding **mp3_GetGamepadBindings(SDL_Gamepad *g, int *count)
{
    char *map = g ? SDL_GameControllerMapping(g) : NULL;
    SDL_GamepadBinding tmp[64];
    SDL_GamepadBinding **out;
    int n = 0, i, field = 0;
    char *save = NULL, *tok;
    if (count) *count = 0;
    if (map == NULL) {
        return NULL;
    }
    for (tok = strtok_r(map, ",", &save); tok != NULL && n < 64; tok = strtok_r(NULL, ",", &save), field++) {
        char *colon;
        if (field < 2) { /* guid, name */
            continue;
        }
        colon = strchr(tok, ':');
        if (colon == NULL) {
            continue;
        }
        *colon = '\0';
        if (strcmp(tok, "platform") == 0 || strcmp(tok, "crc") == 0 || strcmp(tok, "type") == 0 ||
            strcmp(tok, "hint") == 0 || strcmp(tok, "sdk>=") == 0 || strcmp(tok, "sdk<=") == 0) {
            continue;
        }
        if (mp3_parse_binding(tok, colon + 1, &tmp[n])) {
            n++;
        }
    }
    SDL_free(map);
    /* one block: the pointer array (NULL-terminated), then the bindings; one SDL_free frees it */
    out = (SDL_GamepadBinding **) SDL_malloc(sizeof(*out) * (size_t) (n + 1) + sizeof(tmp[0]) * (size_t) n);
    if (out == NULL) {
        return NULL;
    }
    {
        SDL_GamepadBinding *body = (SDL_GamepadBinding *) (out + n + 1);
        for (i = 0; i < n; i++) {
            body[i] = tmp[i];
            out[i] = &body[i];
        }
        out[n] = NULL;
    }
    if (count) *count = n;
    return out;
}

/* one property set per open device, filled with what SDL2 says it can do */
#define MP3_MAXDEVPROPS 16
static struct { void *dev; SDL_PropertiesID id; } s_DevProps[MP3_MAXDEVPROPS];

static SDL_PropertiesID mp3_dev_props(void *dev, SDL_Joystick *j, SDL_Gamepad *g)
{
    int i, spare = -1;
    SDL_PropertiesID id;
    if (dev == NULL) {
        return 0;
    }
    for (i = 0; i < MP3_MAXDEVPROPS; i++) {
        if (s_DevProps[i].dev == dev && mp3_props(s_DevProps[i].id) != NULL) {
            id = s_DevProps[i].id;
            goto fill;
        }
        if (s_DevProps[i].dev == NULL && spare < 0) {
            spare = i;
        }
    }
    id = mp3_CreateProperties();
    if (id == 0) {
        return 0;
    }
    if (spare < 0) {
        spare = 0;
        mp3_DestroyProperties(s_DevProps[0].id);
    }
    s_DevProps[spare].dev = dev;
    s_DevProps[spare].id = id;
fill: /* refreshed on every ask: cheap, and right after a pad is swapped at the same address */
    mp3_SetBooleanProperty(id, SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, SDL_JoystickHasRumble(j) != 0);
    mp3_SetBooleanProperty(id, SDL_PROP_GAMEPAD_CAP_TRIGGER_RUMBLE_BOOLEAN, SDL_JoystickHasRumbleTriggers(j) != 0);
    mp3_SetBooleanProperty(id, SDL_PROP_GAMEPAD_CAP_RGB_LED_BOOLEAN, SDL_JoystickHasLED(j) != 0);
    mp3_SetBooleanProperty(id, SDL_PROP_GAMEPAD_CAP_PLAYER_LED_BOOLEAN, false);
    (void) g;
    return id;
}

SDL_PropertiesID mp3_GetGamepadProperties(SDL_Gamepad *g)
{
    return g ? mp3_dev_props(g, SDL_GameControllerGetJoystick(g), g) : 0;
}

SDL_PropertiesID mp3_GetJoystickProperties(SDL_Joystick *j)
{
    return j ? mp3_dev_props(j, j, NULL) : 0;
}

SDL_PowerState mp3_GetJoystickPowerInfo(SDL_Joystick *j, int *pct)
{
    if (pct) *pct = -1;
    switch (j ? SDL_JoystickCurrentPowerLevel(j) : SDL_JOYSTICK_POWER_UNKNOWN) {
    case SDL_JOYSTICK_POWER_EMPTY: if (pct) *pct = 5; return SDL_POWERSTATE_ON_BATTERY;
    case SDL_JOYSTICK_POWER_LOW: if (pct) *pct = 20; return SDL_POWERSTATE_ON_BATTERY;
    case SDL_JOYSTICK_POWER_MEDIUM: if (pct) *pct = 70; return SDL_POWERSTATE_ON_BATTERY;
    case SDL_JOYSTICK_POWER_FULL: if (pct) *pct = 100; return SDL_POWERSTATE_ON_BATTERY;
    case SDL_JOYSTICK_POWER_WIRED: return SDL_POWERSTATE_NO_BATTERY;
    default: return SDL_POWERSTATE_UNKNOWN;
    }
}

int mp3_AddGamepadMappingsFromIO(SDL_IOStream *io, bool closeio)
{
    return SDL_GameControllerAddMappingsFromRW(io, closeio ? 1 : 0);
}

/* ---------------------------------------------------------------- keyboard, mouse */

const bool *mp3_GetKeyboardState(int *n)
{
    /* SDL2's array holds 0/1 bytes, the same as a C bool array */
    return (const bool *) (SDL_GetKeyboardState)(n);
}

SDL_Scancode mp3_GetScancodeFromKey(SDL_Keycode k, Uint16 *mod)
{
    if (mod) *mod = 0;
    return (SDL_GetScancodeFromKey)(k);
}

bool mp3_StartTextInput(SDL_Window *w) { (void) w; (SDL_StartTextInput)(); return true; }
bool mp3_StopTextInput(SDL_Window *w) { (void) w; (SDL_StopTextInput)(); return true; }

SDL_MouseButtonFlags mp3_GetMouseState(float *x, float *y)
{
    int ix = 0, iy = 0;
    Uint32 b = (SDL_GetMouseState)(&ix, &iy);
    if (x) *x = (float) ix;
    if (y) *y = (float) iy;
    return b;
}

SDL_MouseButtonFlags mp3_GetRelativeMouseState(float *x, float *y)
{
    int ix = 0, iy = 0;
    Uint32 b = (SDL_GetRelativeMouseState)(&ix, &iy);
    if (x) *x = (float) ix;
    if (y) *y = (float) iy;
    return b;
}

bool mp3_ShowCursor(void) { return (SDL_ShowCursor)(SDL_ENABLE) >= 0; }
bool mp3_HideCursor(void) { return (SDL_ShowCursor)(SDL_DISABLE) >= 0; }
bool mp3_CursorVisible(void) { return (SDL_ShowCursor)(SDL_QUERY) == SDL_ENABLE; }

/* SDL2 has one merged keyboard and mouse: they are device 1 */
SDL_KeyboardID *mp3_GetKeyboards(int *n)
{
    SDL_KeyboardID *ids = (SDL_KeyboardID *) SDL_malloc(sizeof(*ids) * 2);
    if (ids) { ids[0] = 1; ids[1] = 0; }
    if (n) *n = ids ? 1 : 0;
    return ids;
}

SDL_MouseID *mp3_GetMice(int *n)
{
    SDL_MouseID *ids = (SDL_MouseID *) SDL_malloc(sizeof(*ids) * 2);
    if (ids) { ids[0] = 1; ids[1] = 0; }
    if (n) *n = ids ? 1 : 0;
    return ids;
}

const char *mp3_GetKeyboardNameForID(SDL_KeyboardID id) { return id ? "Keyboard" : NULL; }
const char *mp3_GetMouseNameForID(SDL_MouseID id) { return id ? "Mouse" : NULL; }

/* ---------------------------------------------------------------- events */

#define MP3_TEXTSLOTS 16
static char s_Text[MP3_TEXTSLOTS][SDL_TEXTINPUTEVENT_TEXT_SIZE];
static SDL_atomic_t s_TextNext;

static Uint64 mp3_ts(Uint32 ms_ts)
{
    (void) ms_ts;
    return mp3_GetTicksNS();
}

/* SDL2 event -> SDL3 event; 0 = nothing SDL3 code would see */
static int mp3_convert(const mp2_Event *a, SDL_Event *b)
{
    memset(b, 0, sizeof(*b));
    b->common.timestamp = mp3_ts(a->common.timestamp);
    switch (a->type) {
    case SDL_QUIT:
        b->type = SDL_EVENT_QUIT;
        return 1;
    case SDL_KEYDOWN:
    case SDL_KEYUP:
        b->type = a->type == SDL_KEYDOWN ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
        b->key.windowID = a->key.windowID;
        b->key.which = 1;
        b->key.scancode = a->key.keysym.scancode;
        b->key.key = a->key.keysym.sym;
        b->key.mod = a->key.keysym.mod;
        b->key.down = a->key.state == SDL_PRESSED;
        b->key.repeat = a->key.repeat != 0;
        return 1;
    case SDL_TEXTINPUT: {
        const int slot = SDL_AtomicAdd(&s_TextNext, 1) & (MP3_TEXTSLOTS - 1);
        SDL_strlcpy(s_Text[slot], a->text.text, sizeof(s_Text[slot]));
        b->type = SDL_EVENT_TEXT_INPUT;
        b->text.windowID = a->text.windowID;
        b->text.text = s_Text[slot];
        return 1;
    }
    case SDL_MOUSEMOTION:
        if (a->motion.which == SDL_TOUCH_MOUSEID) {
            return 0;
        }
        b->type = SDL_EVENT_MOUSE_MOTION;
        b->motion.windowID = a->motion.windowID;
        b->motion.which = 1;
        b->motion.state = a->motion.state;
        b->motion.x = (float) a->motion.x;
        b->motion.y = (float) a->motion.y;
        b->motion.xrel = (float) a->motion.xrel;
        b->motion.yrel = (float) a->motion.yrel;
        return 1;
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP:
        if (a->button.which == SDL_TOUCH_MOUSEID) {
            return 0;
        }
        b->type = a->type == SDL_MOUSEBUTTONDOWN ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
        b->button.windowID = a->button.windowID;
        b->button.which = 1;
        b->button.button = a->button.button;
        b->button.down = a->button.state == SDL_PRESSED;
        b->button.clicks = a->button.clicks;
        b->button.x = (float) a->button.x;
        b->button.y = (float) a->button.y;
        return 1;
    case SDL_MOUSEWHEEL: {
        const int flip = a->wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1 : 1;
        b->type = SDL_EVENT_MOUSE_WHEEL;
        b->wheel.windowID = a->wheel.windowID;
        b->wheel.which = 1;
        b->wheel.x = a->wheel.preciseX * (float) flip;
        b->wheel.y = a->wheel.preciseY * (float) flip;
        b->wheel.integer_x = a->wheel.x * flip;
        b->wheel.integer_y = a->wheel.y * flip;
        b->wheel.mouse_x = (float) a->wheel.mouseX;
        b->wheel.mouse_y = (float) a->wheel.mouseY;
        return 1;
    }
    case SDL_JOYDEVICEADDED: /* which: a device index in SDL2, an instance id in SDL3 */
        b->type = SDL_EVENT_JOYSTICK_ADDED;
        b->jdevice.which = SDL_JoystickGetDeviceInstanceID(a->jdevice.which);
        return 1;
    case SDL_JOYDEVICEREMOVED:
        b->type = SDL_EVENT_JOYSTICK_REMOVED;
        b->jdevice.which = a->jdevice.which;
        return 1;
    case SDL_CONTROLLERDEVICEADDED:
        b->type = SDL_EVENT_GAMEPAD_ADDED;
        b->gdevice.which = SDL_JoystickGetDeviceInstanceID(a->cdevice.which);
        return 1;
    case SDL_CONTROLLERDEVICEREMOVED:
        b->type = SDL_EVENT_GAMEPAD_REMOVED;
        b->gdevice.which = a->cdevice.which;
        return 1;
    case SDL_CONTROLLERDEVICEREMAPPED:
        b->type = SDL_EVENT_GAMEPAD_REMAPPED;
        b->gdevice.which = a->cdevice.which;
        return 1;
    case SDL_JOYBATTERYUPDATED: {
        SDL_Joystick *j = SDL_JoystickFromInstanceID(a->jbattery.which);
        b->type = SDL_EVENT_JOYSTICK_BATTERY_UPDATED;
        b->jbattery.which = a->jbattery.which;
        b->jbattery.state = mp3_GetJoystickPowerInfo(j, &b->jbattery.percent);
        return 1;
    }
    case SDL_JOYAXISMOTION:
        b->type = SDL_EVENT_JOYSTICK_AXIS_MOTION;
        b->jaxis.which = a->jaxis.which;
        b->jaxis.axis = a->jaxis.axis;
        b->jaxis.value = a->jaxis.value;
        return 1;
    case SDL_JOYBUTTONDOWN:
    case SDL_JOYBUTTONUP:
        b->type = a->type == SDL_JOYBUTTONDOWN ? SDL_EVENT_JOYSTICK_BUTTON_DOWN : SDL_EVENT_JOYSTICK_BUTTON_UP;
        b->jbutton.which = a->jbutton.which;
        b->jbutton.button = a->jbutton.button;
        b->jbutton.down = a->jbutton.state == SDL_PRESSED;
        return 1;
    case SDL_JOYHATMOTION:
        b->type = SDL_EVENT_JOYSTICK_HAT_MOTION;
        b->jhat.which = a->jhat.which;
        b->jhat.hat = a->jhat.hat;
        b->jhat.value = a->jhat.value;
        return 1;
    case SDL_CONTROLLERAXISMOTION:
        b->type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
        b->gaxis.which = a->caxis.which;
        b->gaxis.axis = a->caxis.axis;
        b->gaxis.value = a->caxis.value;
        return 1;
    case SDL_CONTROLLERBUTTONDOWN:
    case SDL_CONTROLLERBUTTONUP:
        b->type = a->type == SDL_CONTROLLERBUTTONDOWN ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
        b->gbutton.which = a->cbutton.which;
        b->gbutton.button = a->cbutton.button;
        b->gbutton.down = a->cbutton.state == SDL_PRESSED;
        return 1;
    case SDL_CONTROLLERTOUCHPADDOWN:
    case SDL_CONTROLLERTOUCHPADMOTION:
    case SDL_CONTROLLERTOUCHPADUP:
        b->type = a->type == SDL_CONTROLLERTOUCHPADDOWN ? SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN
                : a->type == SDL_CONTROLLERTOUCHPADUP ? SDL_EVENT_GAMEPAD_TOUCHPAD_UP : SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION;
        b->gtouchpad.which = a->ctouchpad.which;
        b->gtouchpad.touchpad = a->ctouchpad.touchpad;
        b->gtouchpad.finger = a->ctouchpad.finger;
        b->gtouchpad.x = a->ctouchpad.x;
        b->gtouchpad.y = a->ctouchpad.y;
        b->gtouchpad.pressure = a->ctouchpad.pressure;
        return 1;
    case SDL_CONTROLLERSENSORUPDATE:
        b->type = SDL_EVENT_GAMEPAD_SENSOR_UPDATE;
        b->gsensor.which = a->csensor.which;
        b->gsensor.sensor = a->csensor.sensor;
        b->gsensor.data[0] = a->csensor.data[0];
        b->gsensor.data[1] = a->csensor.data[1];
        b->gsensor.data[2] = a->csensor.data[2];
        b->gsensor.sensor_timestamp = a->csensor.timestamp_us * 1000u;
        return 1;
    case SDL_WINDOWEVENT:
        b->window.windowID = a->window.windowID;
        b->window.data1 = a->window.data1;
        b->window.data2 = a->window.data2;
        switch (a->window.event) {
        case SDL_WINDOWEVENT_SHOWN: b->type = SDL_EVENT_WINDOW_SHOWN; return 1;
        case SDL_WINDOWEVENT_HIDDEN: b->type = SDL_EVENT_WINDOW_HIDDEN; return 1;
        case SDL_WINDOWEVENT_EXPOSED: b->type = SDL_EVENT_WINDOW_EXPOSED; return 1;
        case SDL_WINDOWEVENT_MOVED: b->type = SDL_EVENT_WINDOW_MOVED; return 1;
        case SDL_WINDOWEVENT_RESIZED: b->type = SDL_EVENT_WINDOW_RESIZED; return 1;
        case SDL_WINDOWEVENT_SIZE_CHANGED: b->type = SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED; return 1;
        case SDL_WINDOWEVENT_MINIMIZED: b->type = SDL_EVENT_WINDOW_MINIMIZED; return 1;
        case SDL_WINDOWEVENT_MAXIMIZED: b->type = SDL_EVENT_WINDOW_MAXIMIZED; return 1;
        case SDL_WINDOWEVENT_RESTORED: b->type = SDL_EVENT_WINDOW_RESTORED; return 1;
        case SDL_WINDOWEVENT_ENTER: b->type = SDL_EVENT_WINDOW_MOUSE_ENTER; return 1;
        case SDL_WINDOWEVENT_LEAVE: b->type = SDL_EVENT_WINDOW_MOUSE_LEAVE; return 1;
        case SDL_WINDOWEVENT_FOCUS_GAINED: b->type = SDL_EVENT_WINDOW_FOCUS_GAINED; return 1;
        case SDL_WINDOWEVENT_FOCUS_LOST: b->type = SDL_EVENT_WINDOW_FOCUS_LOST; return 1;
        case SDL_WINDOWEVENT_CLOSE: b->type = SDL_EVENT_WINDOW_CLOSE_REQUESTED; return 1;
        case SDL_WINDOWEVENT_DISPLAY_CHANGED: b->type = SDL_EVENT_WINDOW_DISPLAY_CHANGED; b->window.data1 = a->window.data1 + 1; return 1;
        default: return 0;
        }
    case SDL_DISPLAYEVENT:
        b->display.displayID = a->display.display + 1;
        b->display.data1 = a->display.data1;
        switch (a->display.event) {
        case SDL_DISPLAYEVENT_CONNECTED: b->type = SDL_EVENT_DISPLAY_ADDED; return 1;
        case SDL_DISPLAYEVENT_DISCONNECTED: b->type = SDL_EVENT_DISPLAY_REMOVED; return 1;
        case SDL_DISPLAYEVENT_MOVED: b->type = SDL_EVENT_DISPLAY_MOVED; return 1;
        default: return 0;
        }
    default:
        if (a->type >= SDL_USEREVENT) {
            b->type = SDL_EVENT_USER + (a->type - SDL_USEREVENT);
            b->user.windowID = a->user.windowID;
            b->user.code = a->user.code;
            b->user.data1 = a->user.data1;
            b->user.data2 = a->user.data2;
            return 1;
        }
        return 0;
    }
}

/* SDL3 events pushed by the program, other than quit: SDL2 has no slot for them, so they wait here */
#define MP3_PUSHQ 32
static SDL_Event s_PushQ[MP3_PUSHQ];
static int s_PushHead, s_PushTail;
static SDL_SpinLock s_PushLock;

bool mp3_PushEvent(SDL_Event *e)
{
    mp2_Event q;
    if (e == NULL) {
        return false;
    }
    if (e->type == SDL_EVENT_QUIT) {
        memset(&q, 0, sizeof(q));
        q.type = SDL_QUIT;
        return (SDL_PushEvent)(&q) >= 0;
    }
    SDL_AtomicLock(&s_PushLock);
    if (((s_PushTail + 1) % MP3_PUSHQ) == s_PushHead) {
        SDL_AtomicUnlock(&s_PushLock);
        SDL_SetError("event queue full");
        return false;
    }
    s_PushQ[s_PushTail] = *e;
    s_PushTail = (s_PushTail + 1) % MP3_PUSHQ;
    SDL_AtomicUnlock(&s_PushLock);
    return true;
}

bool mp3_PollEvent(SDL_Event *e)
{
    mp2_Event a;
    SDL_AtomicLock(&s_PushLock);
    if (s_PushHead != s_PushTail) {
        if (e != NULL) {
            *e = s_PushQ[s_PushHead];
            s_PushHead = (s_PushHead + 1) % MP3_PUSHQ;
        }
        SDL_AtomicUnlock(&s_PushLock);
        return true;
    }
    SDL_AtomicUnlock(&s_PushLock);
    if (e == NULL) {
        return (SDL_PollEvent)(NULL) != 0;
    }
    while ((SDL_PollEvent)(&a)) {
        if (mp3_convert(&a, e)) {
            return true;
        }
    }
    return false;
}

#define MP3_WATCHES 8
static struct { SDL_EventFilter fn; void *ud; } s_Watch[MP3_WATCHES];

static int SDLCALL mp3_watch_tramp(void *slot, mp2_Event *a)
{
    const int i = (int) (intptr_t) slot;
    SDL_Event b;
    if (s_Watch[i].fn != NULL && mp3_convert(a, &b)) {
        (void) s_Watch[i].fn(s_Watch[i].ud, &b);
    }
    return 1;
}

bool mp3_AddEventWatch(SDL_EventFilter fn, void *ud)
{
    int i;
    for (i = 0; i < MP3_WATCHES; i++) {
        if (s_Watch[i].fn == NULL) {
            s_Watch[i].fn = fn;
            s_Watch[i].ud = ud;
            (SDL_AddEventWatch)(mp3_watch_tramp, (void *) (intptr_t) i);
            return true;
        }
    }
    SDL_SetError("too many event watches");
    return false;
}

void mp3_RemoveEventWatch(SDL_EventFilter fn, void *ud)
{
    int i;
    for (i = 0; i < MP3_WATCHES; i++) {
        if (s_Watch[i].fn == fn && s_Watch[i].ud == ud) {
            SDL_DelEventWatch(mp3_watch_tramp, (void *) (intptr_t) i);
            s_Watch[i].fn = NULL;
        }
    }
}

/* ---------------------------------------------------------------- audio */

/* SDL3's audio stream bound to a device, over an SDL2 device opened in the stream's own format
 * (SDL2 converts to what the hardware wants). The device callback reads a FIFO of input frames,
 * stepping through it at the frequency ratio with linear interpolation (the ratio stays near 1:
 * Midas uses it to follow the device's clock). */
struct SDL_AudioStream {
    SDL_AudioDeviceID dev;
    SDL_AudioSpec src;      /* what PutAudioStreamData receives */
    SDL_AudioSpec devspec;  /* what the SDL2 device was opened with */
    int devframes;
    SDL_mutex *lock;
    Uint8 *fifo;            /* input bytes */
    int cap, head, len;     /* ring buffer */
    float ratio;
    double pos;             /* fractional read position, in input frames, from head */
};

#define MP3_MAXSTREAMS 4
static SDL_AudioStream *s_Streams[MP3_MAXSTREAMS];

static int mp3_frame_bytes(const SDL_AudioSpec *s) { return (int) (SDL_AUDIO_BITSIZE(s->format) / 8) * s->channels; }

static void mp3_fifo_drop(SDL_AudioStream *s, int bytes)
{
    if (bytes > s->len) bytes = s->len;
    s->head = (s->head + bytes) % s->cap;
    s->len -= bytes;
}

static Sint16 mp3_fifo_s16(SDL_AudioStream *s, int frame, int ch)
{
    const int fb = mp3_frame_bytes(&s->src);
    const int off = (s->head + frame * fb + ch * 2) % s->cap;
    Sint16 v;
    memcpy(&v, s->fifo + off, 2); /* frames never straddle the end: cap is a multiple of fb */
    return v;
}

static void SDLCALL mp3_audio_cb(void *ud, Uint8 *out, int len)
{
    SDL_AudioStream *s = (SDL_AudioStream *) ud;
    const int fb = mp3_frame_bytes(&s->src);
    const int ch = s->src.channels;
    const int frames_out = len / fb;
    int i, c;
    SDL_LockMutex(s->lock);
    if (s->src.format != AUDIO_S16SYS) { /* only 16-bit input is resampled; others play straight */
        int take = len < s->len ? len : s->len;
        int first = take < s->cap - s->head ? take : s->cap - s->head;
        memcpy(out, s->fifo + s->head, (size_t) first);
        memcpy(out + first, s->fifo, (size_t) (take - first));
        memset(out + take, 0, (size_t) (len - take));
        mp3_fifo_drop(s, take);
        SDL_UnlockMutex(s->lock);
        return;
    }
    for (i = 0; i < frames_out; i++) {
        const int avail = s->len / fb;
        const int f0 = (int) s->pos;
        const float t = (float) (s->pos - f0);
        Sint16 *o = (Sint16 *) (out + i * fb);
        if (f0 + 1 >= avail) { /* underrun: silence for the rest */
            memset(o, 0, (size_t) ((frames_out - i) * fb));
            break;
        }
        for (c = 0; c < ch; c++) {
            const float a = mp3_fifo_s16(s, f0, c), b = mp3_fifo_s16(s, f0 + 1, c);
            o[c] = (Sint16) (a + (b - a) * t);
        }
        s->pos += s->ratio;
        if (s->pos >= 1.0) {
            const int whole = (int) s->pos;
            mp3_fifo_drop(s, whole * fb);
            s->pos -= whole;
        }
    }
    SDL_UnlockMutex(s->lock);
}

static int mp3_fifo_grow(SDL_AudioStream *s, int need)
{
    const int fb = mp3_frame_bytes(&s->src);
    int ncap = s->cap ? s->cap : fb * 4096;
    Uint8 *n;
    int first;
    if (s->len + need <= s->cap) {
        return 1;
    }
    while (ncap < s->len + need) ncap *= 2;
    ncap -= ncap % fb;
    n = (Uint8 *) malloc((size_t) ncap);
    if (n == NULL) {
        return 0;
    }
    first = s->len < s->cap - s->head ? s->len : s->cap - s->head;
    if (s->len) {
        memcpy(n, s->fifo + s->head, (size_t) first);
        memcpy(n + first, s->fifo, (size_t) (s->len - first));
    }
    free(s->fifo);
    s->fifo = n;
    s->cap = ncap;
    s->head = 0;
    return 1;
}

static int mp3_open_device(SDL_AudioStream *s)
{
    mp2_AudioSpec want, have;
    const char *frames = (SDL_GetHint)(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES);
    const char *env = getenv("SDL_AUDIO_DEVICE_SAMPLE_FRAMES");
    int n = env && *env ? atoi(env) : frames && *frames ? atoi(frames) : 0;
    SDL_zero(want);
    want.freq = s->src.freq;
    want.format = s->src.format;
    want.channels = (Uint8) s->src.channels;
    want.samples = (Uint16) (n > 0 && n <= 8192 ? n : 512);
    want.callback = mp3_audio_cb;
    want.userdata = s;
    s->dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (s->dev == 0) {
        return 0;
    }
    s->devspec.format = have.format;
    s->devspec.channels = have.channels;
    s->devspec.freq = have.freq;
    s->devframes = have.samples;
    return 1;
}

SDL_AudioStream *mp3_OpenAudioDeviceStream(SDL_AudioDeviceID dev, const SDL_AudioSpec *spec,
                                           SDL_AudioStreamCallback cb, void *ud)
{
    SDL_AudioStream *s;
    int i;
    (void) dev;
    if (cb != NULL) {
        (void) ud;
        SDL_SetError("audio stream callbacks are not supported here");
        return NULL;
    }
    s = (SDL_AudioStream *) calloc(1, sizeof(*s));
    if (s == NULL) {
        return NULL;
    }
    if (spec != NULL) {
        s->src = *spec;
    } else {
        s->src.format = AUDIO_S16SYS;
        s->src.channels = 2;
        s->src.freq = 48000;
    }
    s->ratio = 1.0f;
    s->lock = SDL_CreateMutex();
    if (s->lock == NULL || !mp3_open_device(s)) {
        if (s->lock) SDL_DestroyMutex(s->lock);
        free(s);
        return NULL;
    }
    for (i = 0; i < MP3_MAXSTREAMS; i++) {
        if (s_Streams[i] == NULL) {
            s_Streams[i] = s;
            break;
        }
    }
    return s; /* paused, as SDL3 leaves it */
}

bool mp3_SetAudioStreamFormat(SDL_AudioStream *s, const SDL_AudioSpec *src, const SDL_AudioSpec *dst)
{
    (void) dst; /* the device side is SDL2's business */
    if (s == NULL) {
        return false;
    }
    if (src != NULL && (src->format != s->src.format || src->channels != s->src.channels || src->freq != s->src.freq)) {
        SDL_CloseAudioDevice(s->dev);
        SDL_LockMutex(s->lock);
        s->src = *src;
        s->head = s->len = 0;
        s->pos = 0;
        free(s->fifo);
        s->fifo = NULL;
        s->cap = 0;
        SDL_UnlockMutex(s->lock);
        return mp3_open_device(s) != 0;
    }
    return true;
}

SDL_AudioDeviceID mp3_GetAudioStreamDevice(SDL_AudioStream *s) { return s ? s->dev : 0; }

bool mp3_GetAudioDeviceFormat(SDL_AudioDeviceID dev, SDL_AudioSpec *spec, int *frames)
{
    int i;
    for (i = 0; i < MP3_MAXSTREAMS; i++) {
        if (s_Streams[i] != NULL && s_Streams[i]->dev == dev) {
            if (spec) *spec = s_Streams[i]->devspec;
            if (frames) *frames = s_Streams[i]->devframes;
            return true;
        }
    }
    SDL_SetError("no such audio device");
    return false;
}

bool mp3_PutAudioStreamData(SDL_AudioStream *s, const void *buf, int len)
{
    int first, tail;
    if (s == NULL || buf == NULL || len < 0) {
        return false;
    }
    SDL_LockMutex(s->lock);
    if (!mp3_fifo_grow(s, len)) {
        SDL_UnlockMutex(s->lock);
        return SDL_OutOfMemory() == 0;
    }
    tail = (s->head + s->len) % s->cap;
    first = len < s->cap - tail ? len : s->cap - tail;
    memcpy(s->fifo + tail, buf, (size_t) first);
    memcpy(s->fifo, (const Uint8 *) buf + first, (size_t) (len - first));
    s->len += len;
    SDL_UnlockMutex(s->lock);
    return true;
}

int mp3_GetAudioStreamQueued(SDL_AudioStream *s)
{
    int n;
    if (s == NULL) {
        return -1;
    }
    SDL_LockMutex(s->lock);
    n = s->len;
    SDL_UnlockMutex(s->lock);
    return n;
}

bool mp3_ClearAudioStream(SDL_AudioStream *s)
{
    if (s == NULL) {
        return false;
    }
    SDL_LockMutex(s->lock);
    s->head = s->len = 0;
    s->pos = 0;
    SDL_UnlockMutex(s->lock);
    return true;
}

bool mp3_SetAudioStreamFrequencyRatio(SDL_AudioStream *s, float ratio)
{
    if (s == NULL || !(ratio > 0.01f && ratio <= 100.0f)) {
        return SDL_SetError("bad frequency ratio") == 0;
    }
    SDL_LockMutex(s->lock);
    s->ratio = ratio;
    SDL_UnlockMutex(s->lock);
    return true;
}

bool mp3_ResumeAudioStreamDevice(SDL_AudioStream *s)
{
    if (s == NULL) return false;
    SDL_PauseAudioDevice(s->dev, 0);
    return true;
}

bool mp3_PauseAudioStreamDevice(SDL_AudioStream *s)
{
    if (s == NULL) return false;
    SDL_PauseAudioDevice(s->dev, 1);
    return true;
}

void mp3_DestroyAudioStream(SDL_AudioStream *s)
{
    int i;
    if (s == NULL) {
        return;
    }
    SDL_CloseAudioDevice(s->dev);
    for (i = 0; i < MP3_MAXSTREAMS; i++) {
        if (s_Streams[i] == s) s_Streams[i] = NULL;
    }
    SDL_DestroyMutex(s->lock);
    free(s->fifo);
    free(s);
}

SDL_AudioDeviceID *mp3_GetAudioPlaybackDevices(int *count)
{
    int i, n = SDL_GetNumAudioDevices(0);
    SDL_AudioDeviceID *ids;
    if (n < 0) n = 0;
    ids = (SDL_AudioDeviceID *) SDL_malloc(sizeof(*ids) * (size_t) (n + 1));
    if (ids == NULL) {
        if (count) *count = 0;
        return NULL;
    }
    for (i = 0; i < n; i++) ids[i] = (SDL_AudioDeviceID) (0x10000 + i); /* names only: index + 0x10000 */
    ids[n] = 0;
    if (count) *count = n;
    return ids;
}

const char *mp3_GetAudioDeviceName(SDL_AudioDeviceID id)
{
    if (id >= 0x10000) {
        return (SDL_GetAudioDeviceName)((int) (id - 0x10000), 0);
    }
    return NULL;
}

/* ---------------------------------------------------------------- OpenGL */

/* With the refresh wait (port/src/mp_refresh.c, MP_REFRESHWAIT) the wait before the pad read paces the
 * frames, and the swap must not wait for the vertical sync as well (docs/05-driver-calls.md of the
 * SDK, "Less input delay"): every swap interval the game asks for becomes 0. */
bool mp3_GL_SetSwapInterval(int interval)
{
    if (interval != 0 && portRefreshWaitOn()) {
        interval = 0;
    }
    return (SDL_GL_SetSwapInterval)(interval) == 0;
}

/* ---------------------------------------------------------------- displays, windows */

#define MP3_MAXDISPLAYS 8
#define MP3_MAXMODES 64
static SDL_DisplayMode s_Cur[MP3_MAXDISPLAYS], s_Desk[MP3_MAXDISPLAYS];

static void mp3_mode3(const mp2_DisplayMode *a, SDL_DisplayID id, SDL_DisplayMode *b)
{
    memset(b, 0, sizeof(*b));
    b->displayID = id;
    b->format = a->format;
    b->w = a->w;
    b->h = a->h;
    b->pixel_density = 1.0f;
    b->refresh_rate = (float) a->refresh_rate;
    b->refresh_rate_numerator = a->refresh_rate;
    b->refresh_rate_denominator = 1;
}

SDL_DisplayID *mp3_GetDisplays(int *count)
{
    int i, n = SDL_GetNumVideoDisplays();
    SDL_DisplayID *ids;
    if (n < 0) n = 0;
    ids = (SDL_DisplayID *) SDL_malloc(sizeof(*ids) * (size_t) (n + 1));
    if (ids == NULL) {
        if (count) *count = 0;
        return NULL;
    }
    for (i = 0; i < n; i++) ids[i] = (SDL_DisplayID) (i + 1);
    ids[n] = 0;
    if (count) *count = n;
    return ids;
}

const SDL_DisplayMode *mp3_GetCurrentDisplayMode(SDL_DisplayID id)
{
    mp2_DisplayMode m;
    if (id < 1 || id > MP3_MAXDISPLAYS || (SDL_GetCurrentDisplayMode)((int) id - 1, &m) != 0) {
        return NULL;
    }
    mp3_mode3(&m, id, &s_Cur[id - 1]);
    return &s_Cur[id - 1];
}

const SDL_DisplayMode *mp3_GetDesktopDisplayMode(SDL_DisplayID id)
{
    mp2_DisplayMode m;
    if (id < 1 || id > MP3_MAXDISPLAYS || (SDL_GetDesktopDisplayMode)((int) id - 1, &m) != 0) {
        return NULL;
    }
    mp3_mode3(&m, id, &s_Desk[id - 1]);
    return &s_Desk[id - 1];
}

SDL_DisplayMode **mp3_GetFullscreenDisplayModes(SDL_DisplayID id, int *count)
{
    int i, n = (id >= 1) ? SDL_GetNumDisplayModes((int) id - 1) : -1;
    SDL_DisplayMode **out;
    SDL_DisplayMode *body;
    if (count) *count = 0;
    if (n < 0) {
        return NULL;
    }
    if (n > MP3_MAXMODES) n = MP3_MAXMODES;
    out = (SDL_DisplayMode **) SDL_malloc(sizeof(*out) * (size_t) (n + 1) + sizeof(*body) * (size_t) n);
    if (out == NULL) {
        return NULL;
    }
    body = (SDL_DisplayMode *) (out + n + 1);
    for (i = 0; i < n; i++) {
        mp2_DisplayMode m;
        (SDL_GetDisplayMode)((int) id - 1, i, &m);
        mp3_mode3(&m, id, &body[i]);
        out[i] = &body[i];
    }
    out[n] = NULL;
    if (count) *count = n;
    return out;
}

bool mp3_GetClosestFullscreenDisplayMode(SDL_DisplayID id, int w, int h, float hz, bool hd, SDL_DisplayMode *out)
{
    mp2_DisplayMode want, got;
    (void) hd;
    SDL_zero(want);
    want.w = w;
    want.h = h;
    want.refresh_rate = (int) (hz + 0.5f);
    if (id < 1 || (SDL_GetClosestDisplayMode)((int) id - 1, &want, &got) == NULL) {
        return false;
    }
    if (out) mp3_mode3(&got, id, out);
    return true;
}

#define MP3_MAXWINDOWS 8
static struct { SDL_Window *w; SDL_DisplayMode fs; int has_fs; } s_Win[MP3_MAXWINDOWS];

static void mp3_track(SDL_Window *w)
{
    int i;
    for (i = 0; w != NULL && i < MP3_MAXWINDOWS; i++) {
        if (s_Win[i].w == NULL) {
            s_Win[i].w = w;
            s_Win[i].has_fs = 0;
            return;
        }
    }
}

static int mp3_slot(SDL_Window *w)
{
    int i;
    for (i = 0; w != NULL && i < MP3_MAXWINDOWS; i++) {
        if (s_Win[i].w == w) return i;
    }
    return -1;
}

static Uint32 mp3_wflags(Uint64 f)
{
    /* SDL3's fullscreen without a chosen mode is borderless desktop: SDL2's FULLSCREEN_DESKTOP */
    Uint32 g = (Uint32) f;
    if (g & SDL_WINDOW_FULLSCREEN) {
        g |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    }
    return g;
}

SDL_Window *mp3_CreateWindow(const char *title, int w, int h, Uint64 flags)
{
    SDL_Window *win = (SDL_CreateWindow)(title, SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, w, h, mp3_wflags(flags));
    mp3_track(win);
    return win;
}

SDL_Window *mp3_CreateWindowWithProperties(SDL_PropertiesID p)
{
    const char *title = mp3_GetStringProperty(p, SDL_PROP_WINDOW_CREATE_TITLE_STRING, "");
    const int x = (int) mp3_GetNumberProperty(p, SDL_PROP_WINDOW_CREATE_X_NUMBER, SDL_WINDOWPOS_UNDEFINED);
    const int y = (int) mp3_GetNumberProperty(p, SDL_PROP_WINDOW_CREATE_Y_NUMBER, SDL_WINDOWPOS_UNDEFINED);
    const int w = (int) mp3_GetNumberProperty(p, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, 640);
    const int h = (int) mp3_GetNumberProperty(p, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, 480);
    const Uint64 f = (Uint64) mp3_GetNumberProperty(p, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, 0);
    SDL_Window *win = (SDL_CreateWindow)(title, x, y, w, h, mp3_wflags(f));
    mp3_track(win);
    return win;
}

void mp3_DestroyWindow(SDL_Window *w)
{
    const int i = mp3_slot(w);
    if (i >= 0) s_Win[i].w = NULL;
    (SDL_DestroyWindow)(w);
}

SDL_Window **mp3_GetWindows(int *count)
{
    int i, n = 0;
    SDL_Window **out = (SDL_Window **) SDL_malloc(sizeof(*out) * (MP3_MAXWINDOWS + 1));
    if (out == NULL) {
        if (count) *count = 0;
        return NULL;
    }
    for (i = 0; i < MP3_MAXWINDOWS; i++) {
        if (s_Win[i].w != NULL) out[n++] = s_Win[i].w;
    }
    out[n] = NULL;
    if (count) *count = n;
    return out;
}

bool mp3_SetWindowFullscreenMode(SDL_Window *w, const SDL_DisplayMode *m)
{
    const int i = mp3_slot(w);
    if (i < 0) {
        return SDL_SetError("unknown window") == 0;
    }
    if (m == NULL) {
        s_Win[i].has_fs = 0;
        return true;
    }
    {
        mp2_DisplayMode d;
        SDL_zero(d);
        d.format = m->format;
        d.w = m->w;
        d.h = m->h;
        d.refresh_rate = (int) (m->refresh_rate + 0.5f);
        if ((SDL_SetWindowDisplayMode)(w, &d) != 0) {
            return false;
        }
    }
    s_Win[i].fs = *m;
    s_Win[i].has_fs = 1;
    return true;
}

const SDL_DisplayMode *mp3_GetWindowFullscreenMode(SDL_Window *w)
{
    const int i = mp3_slot(w);
    return (i >= 0 && s_Win[i].has_fs) ? &s_Win[i].fs : NULL;
}

bool mp3_SetWindowFullscreen(SDL_Window *w, bool on)
{
    const int i = mp3_slot(w);
    Uint32 f = 0;
    if (on) {
        f = (i >= 0 && s_Win[i].has_fs) ? SDL_WINDOW_FULLSCREEN : SDL_WINDOW_FULLSCREEN_DESKTOP;
    }
    return (SDL_SetWindowFullscreen)(w, f) == 0;
}

float mp3_GetWindowPixelDensity(SDL_Window *w)
{
    int ww = 0, wh = 0, pw = 0, ph = 0;
    (SDL_GetWindowSize)(w, &ww, &wh);
    SDL_GL_GetDrawableSize(w, &pw, &ph);
    return (ww > 0 && pw > 0) ? (float) pw / (float) ww : 1.0f;
}
