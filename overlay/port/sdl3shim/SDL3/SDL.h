/*
 * MidasPinedra: the part of the SDL3 API that Project Midas uses, on top of SDL2.
 *
 * The Pinedra SDK ships SDL2 (its own build, with the Pinedra video, audio and input drivers);
 * Midas 1.1.0 is written for SDL3. This header stands in for <SDL3/SDL.h>: it includes the SDK's
 * SDL2, then gives the SDL3 names Midas uses, as macros onto SDL2 where both mean the same, and as
 * functions in mp_sdl3.c where they differ (bool results, instance-id based joystick calls, the
 * event layout, audio streams, displays, properties). Original code, not derived from SDL3.
 * It covers what Midas calls, not the whole SDL3 API.
 */
#ifndef MP_SDL3_SHIM_H
#define MP_SDL3_SHIM_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/* SDL2 names whose SDL3 namesakes have another layout or signature: SDL2's own declarations get
 * these names instead, and the SDL3 versions are declared below. */
#define SDL_Event              mp2_Event
#define SDL_CommonEvent        mp2_CommonEvent
#define SDL_KeyboardEvent      mp2_KeyboardEvent
#define SDL_MouseMotionEvent   mp2_MouseMotionEvent
#define SDL_MouseButtonEvent   mp2_MouseButtonEvent
#define SDL_MouseWheelEvent    mp2_MouseWheelEvent
#define SDL_TextInputEvent     mp2_TextInputEvent
#define SDL_WindowEvent        mp2_WindowEvent
#define SDL_DisplayEvent       mp2_DisplayEvent
#define SDL_QuitEvent          mp2_QuitEvent
#define SDL_JoyDeviceEvent     mp2_JoyDeviceEvent
#define SDL_JoyBatteryEvent    mp2_JoyBatteryEvent
#define SDL_EventFilter        mp2_EventFilter
#define SDL_AudioSpec          mp2_AudioSpec
#define SDL_AudioStream        mp2_AudioStream
#define SDL_DisplayMode        mp2_DisplayMode
#define SDL_JoyAxisEvent       mp2_JoyAxisEvent
#define SDL_JoyButtonEvent     mp2_JoyButtonEvent
#define SDL_JoyHatEvent        mp2_JoyHatEvent
#define SDL_UserEvent          mp2_UserEvent
#define SDL_EventType          mp2_EventType
#define SDL_WindowFlags        mp2_WindowFlags
#define SDL_PixelFormat        mp2_PixelFormat
#include <SDL.h>
#include <SDL_hidapi.h>
#undef SDL_Event
#undef SDL_CommonEvent
#undef SDL_KeyboardEvent
#undef SDL_MouseMotionEvent
#undef SDL_MouseButtonEvent
#undef SDL_MouseWheelEvent
#undef SDL_TextInputEvent
#undef SDL_WindowEvent
#undef SDL_DisplayEvent
#undef SDL_QuitEvent
#undef SDL_JoyDeviceEvent
#undef SDL_JoyBatteryEvent
#undef SDL_EventFilter
#undef SDL_AudioSpec
#undef SDL_AudioStream
#undef SDL_DisplayMode
#undef SDL_JoyAxisEvent
#undef SDL_JoyButtonEvent
#undef SDL_JoyHatEvent
#undef SDL_UserEvent
#undef SDL_EventType
#undef SDL_WindowFlags
#undef SDL_PixelFormat

#ifdef __cplusplus
extern "C" {
#endif

/* ---- basic types and constants ---- */
typedef SDL_atomic_t SDL_AtomicInt;
typedef SDL_mutex SDL_Mutex;
typedef SDL_cond SDL_Condition;
typedef Uint32 SDL_DisplayID;
typedef Uint32 SDL_WindowID;
typedef Uint32 SDL_KeyboardID;
typedef Uint32 SDL_MouseID;
typedef Uint32 SDL_PropertiesID;
typedef Uint32 SDL_PixelFormat;
typedef Uint32 SDL_MouseButtonFlags;
typedef SDL_RWops SDL_IOStream;
typedef SDL_GameController SDL_Gamepad;
typedef Sint64 SDL_Time;
typedef Uint64 SDL_WindowFlags;

#define SDL_NS_PER_SECOND 1000000000ULL
#define SDL_NS_PER_MS     1000000ULL
#define SDL_NS_PER_US     1000ULL
#define SDL_MS_TO_NS(ms)  (((Uint64) (ms)) * SDL_NS_PER_MS)
#define SDL_NS_TO_MS(ns)  ((ns) / SDL_NS_PER_MS)

#define SDL_INIT_GAMEPAD SDL_INIT_GAMECONTROLLER
#define SDL_SCANCODE_COUNT SDL_NUM_SCANCODES
#define SDL_BUTTON_MASK(b) SDL_BUTTON(b)

#define SDL_KMOD_NONE   KMOD_NONE
#define SDL_KMOD_LSHIFT KMOD_LSHIFT
#define SDL_KMOD_RSHIFT KMOD_RSHIFT
#define SDL_KMOD_LCTRL  KMOD_LCTRL
#define SDL_KMOD_RCTRL  KMOD_RCTRL
#define SDL_KMOD_LALT   KMOD_LALT
#define SDL_KMOD_RALT   KMOD_RALT
#define SDL_KMOD_LGUI   KMOD_LGUI
#define SDL_KMOD_RGUI   KMOD_RGUI
#define SDL_KMOD_NUM    KMOD_NUM
#define SDL_KMOD_CAPS   KMOD_CAPS
#define SDL_KMOD_MODE   KMOD_MODE
#define SDL_KMOD_CTRL   KMOD_CTRL
#define SDL_KMOD_SHIFT  KMOD_SHIFT
#define SDL_KMOD_ALT    KMOD_ALT
#define SDL_KMOD_GUI    KMOD_GUI

#define SDL_WINDOW_HIGH_PIXEL_DENSITY SDL_WINDOW_ALLOW_HIGHDPI
#undef SDL_WINDOWPOS_CENTERED_DISPLAY
#define SDL_WINDOWPOS_CENTERED_DISPLAY(id) (SDL_WINDOWPOS_CENTERED_MASK | ((id) ? (int) (id) - 1 : 0))
#undef SDL_WINDOWPOS_UNDEFINED_DISPLAY
#define SDL_WINDOWPOS_UNDEFINED_DISPLAY(id) (SDL_WINDOWPOS_UNDEFINED_MASK | ((id) ? (int) (id) - 1 : 0))

/* hints: SDL3 names onto SDL2's where SDL2 has one; the rest are names SDL2 stores and ignores */
#define SDL_HINT_VIDEO_DRIVER  "SDL_VIDEODRIVER"
#define SDL_HINT_AUDIO_DRIVER  "SDL_AUDIODRIVER"
#define SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES "SDL_AUDIO_DEVICE_SAMPLE_FRAMES"
#ifndef SDL_HINT_HIDAPI_ENUMERATE_ONLY_CONTROLLERS
#define SDL_HINT_HIDAPI_ENUMERATE_ONLY_CONTROLLERS "SDL_HIDAPI_ENUMERATE_ONLY_CONTROLLERS"
#endif
#define SDL_HINT_JOYSTICK_ENHANCED_REPORTS "SDL_JOYSTICK_ENHANCED_REPORTS"
#ifndef SDL_HINT_JOYSTICK_DIRECTINPUT
#define SDL_HINT_JOYSTICK_DIRECTINPUT "SDL_JOYSTICK_DIRECTINPUT"
#endif
#ifndef SDL_HINT_WINDOWS_RAW_KEYBOARD
#define SDL_HINT_WINDOWS_RAW_KEYBOARD "SDL_WINDOWS_RAW_KEYBOARD"
#endif
#ifndef SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN
#define SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN "SDL_WINDOW_ACTIVATE_WHEN_SHOWN"
#endif

/* ---- atomics, locks, threads, time ---- */
#define SDL_GetAtomicInt(a)                 SDL_AtomicGet(a)
#define SDL_SetAtomicInt(a, v)              SDL_AtomicSet((a), (v))
#define SDL_AddAtomicInt(a, v)              SDL_AtomicAdd((a), (v))
#define SDL_CompareAndSwapAtomicInt(a, o, n) ((bool) SDL_AtomicCAS((a), (o), (n)))
#define SDL_LockSpinlock(l)                 SDL_AtomicLock(l)
#define SDL_UnlockSpinlock(l)               SDL_AtomicUnlock(l)
#define SDL_CreateCondition()               SDL_CreateCond()
#define SDL_DestroyCondition(c)             SDL_DestroyCond(c)
#define SDL_SignalCondition(c)              ((void) SDL_CondSignal(c))
#define SDL_BroadcastCondition(c)           ((void) SDL_CondBroadcast(c))
#define SDL_WaitCondition(c, m)             ((void) SDL_CondWait((c), (m)))
#define SDL_WaitConditionTimeout(c, m, ms)  (SDL_CondWaitTimeout((c), (m), (Uint32) (ms)) == 0)
#define SDL_GetCurrentThreadID()            SDL_ThreadID()
bool mp3_IsMainThread(void);
#define SDL_IsMainThread()                  mp3_IsMainThread()
bool mp3_SetCurrentThreadPriority(SDL_ThreadPriority p);
#define SDL_SetCurrentThreadPriority(p)     mp3_SetCurrentThreadPriority(p)
#define SDL_GetTicks()                      SDL_GetTicks64()
Uint64 mp3_GetTicksNS(void);
#define SDL_GetTicksNS()                    mp3_GetTicksNS()
void mp3_DelayNS(Uint64 ns);
void mp3_DelayPrecise(Uint64 ns);
#define SDL_DelayNS(ns)                     mp3_DelayNS(ns)
#define SDL_DelayPrecise(ns)                mp3_DelayPrecise(ns)

typedef struct SDL_DateTime {
    int year, month, day, hour, minute, second, nanosecond, day_of_week, utc_offset;
} SDL_DateTime;
bool mp3_GetCurrentTime(SDL_Time *t);
bool mp3_TimeToDateTime(SDL_Time t, SDL_DateTime *dt, bool local);
#define SDL_GetCurrentTime(t)               mp3_GetCurrentTime(t)
#define SDL_TimeToDateTime(t, dt, local)    mp3_TimeToDateTime((t), (dt), (local))

/* ---- init, hints, errors, files, misc ---- */
bool mp3_Init(Uint32 flags);
bool mp3_InitSubSystem(Uint32 flags);
#define SDL_Init(f)                         mp3_Init(f)
#define SDL_InitSubSystem(f)                mp3_InitSubSystem(f)
bool mp3_ShowSimpleMessageBox(Uint32 flags, const char *title, const char *msg, SDL_Window *w);
#define SDL_ShowSimpleMessageBox(f, t, m, w) mp3_ShowSimpleMessageBox((f), (t), (m), (w))
bool mp3_CreateDirectory(const char *path);
#define SDL_CreateDirectory(p)              mp3_CreateDirectory(p)
int mp3_setenv(const char *name, const char *value, int overwrite);
#define SDL_setenv_unsafe(n, v, o)          mp3_setenv((n), (v), (o))
#define SDL_IOFromFile(p, m)                SDL_RWFromFile((p), (m))
#define SDL_IOFromConstMem(b, n)            SDL_RWFromConstMem((b), (int) (n))
#define SDL_CloseIO(io)                     (SDL_RWclose(io) == 0)

typedef struct SDL_DialogFileFilter { const char *name; const char *pattern; } SDL_DialogFileFilter;
typedef void (*SDL_DialogFileCallback)(void *userdata, const char * const *filelist, int filter);
void mp3_ShowOpenFileDialog(SDL_DialogFileCallback cb, void *ud, SDL_Window *w,
                            const SDL_DialogFileFilter *filters, int nfilters, const char *dir, bool many);
#define SDL_ShowOpenFileDialog(cb, ud, w, f, n, d, m) mp3_ShowOpenFileDialog((cb), (ud), (w), (f), (n), (d), (m))

#define SDL_hid_open_path(p)                SDL_hid_open_path((p), 0)

/* ---- surfaces ---- */
#define SDL_CreateSurfaceFrom(w, h, fmt, px, pitch) SDL_CreateRGBSurfaceWithFormatFrom((px), (w), (h), 32, (pitch), (fmt))
#define SDL_DestroySurface(s)               SDL_FreeSurface(s)
SDL_Surface *mp3_ConvertSurface(SDL_Surface *s, SDL_PixelFormat fmt);
#define SDL_ConvertSurface(s, fmt)          mp3_ConvertSurface((s), (fmt))
SDL_Surface *mp3_LoadPNG(const char *path);
#define SDL_LoadPNG(p)                      mp3_LoadPNG(p)

/* ---- properties (a small store: windows to create, gamepad capabilities) ---- */
#define SDL_PROP_WINDOW_CREATE_TITLE_STRING   "SDL.window.create.title"
#define SDL_PROP_WINDOW_CREATE_X_NUMBER       "SDL.window.create.x"
#define SDL_PROP_WINDOW_CREATE_Y_NUMBER       "SDL.window.create.y"
#define SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER   "SDL.window.create.width"
#define SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER  "SDL.window.create.height"
#define SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER   "SDL.window.create.flags"
#define SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN         "SDL.joystick.cap.rumble"
#define SDL_PROP_GAMEPAD_CAP_TRIGGER_RUMBLE_BOOLEAN "SDL.joystick.cap.trigger_rumble"
#define SDL_PROP_GAMEPAD_CAP_RGB_LED_BOOLEAN        "SDL.joystick.cap.rgb_led"
#define SDL_PROP_GAMEPAD_CAP_PLAYER_LED_BOOLEAN     "SDL.joystick.cap.player_led"
#define SDL_PROP_GAMEPAD_CAP_MONO_LED_BOOLEAN       "SDL.joystick.cap.mono_led"
#define SDL_PROP_JOYSTICK_CAP_RUMBLE_BOOLEAN        SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN
#define SDL_PROP_JOYSTICK_CAP_TRIGGER_RUMBLE_BOOLEAN SDL_PROP_GAMEPAD_CAP_TRIGGER_RUMBLE_BOOLEAN
#define SDL_PROP_DISPLAY_HDR_ENABLED_BOOLEAN        "SDL.display.HDR_enabled"
SDL_PropertiesID mp3_CreateProperties(void);
void mp3_DestroyProperties(SDL_PropertiesID p);
bool mp3_SetNumberProperty(SDL_PropertiesID p, const char *name, Sint64 v);
bool mp3_SetStringProperty(SDL_PropertiesID p, const char *name, const char *v);
bool mp3_SetBooleanProperty(SDL_PropertiesID p, const char *name, bool v);
Sint64 mp3_GetNumberProperty(SDL_PropertiesID p, const char *name, Sint64 def);
const char *mp3_GetStringProperty(SDL_PropertiesID p, const char *name, const char *def);
bool mp3_GetBooleanProperty(SDL_PropertiesID p, const char *name, bool def);
#define SDL_CreateProperties()              mp3_CreateProperties()
#define SDL_DestroyProperties(p)            mp3_DestroyProperties(p)
#define SDL_SetNumberProperty(p, n, v)      mp3_SetNumberProperty((p), (n), (v))
#define SDL_SetStringProperty(p, n, v)      mp3_SetStringProperty((p), (n), (v))
#define SDL_SetBooleanProperty(p, n, v)     mp3_SetBooleanProperty((p), (n), (v))
#define SDL_GetNumberProperty(p, n, d)      mp3_GetNumberProperty((p), (n), (d))
#define SDL_GetStringProperty(p, n, d)      mp3_GetStringProperty((p), (n), (d))
#define SDL_GetBooleanProperty(p, n, d)     mp3_GetBooleanProperty((p), (n), (d))

/* ---- events ---- */
typedef enum SDL_EventType {
    SDL_EVENT_FIRST = 0,
    SDL_EVENT_QUIT = 0x100,
    SDL_EVENT_DISPLAY_ORIENTATION = 0x151, SDL_EVENT_DISPLAY_ADDED, SDL_EVENT_DISPLAY_REMOVED,
    SDL_EVENT_DISPLAY_MOVED, SDL_EVENT_DISPLAY_DESKTOP_MODE_CHANGED, SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED,
    SDL_EVENT_DISPLAY_CONTENT_SCALE_CHANGED,
    SDL_EVENT_WINDOW_SHOWN = 0x202, SDL_EVENT_WINDOW_HIDDEN, SDL_EVENT_WINDOW_EXPOSED, SDL_EVENT_WINDOW_MOVED,
    SDL_EVENT_WINDOW_RESIZED, SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED, SDL_EVENT_WINDOW_METAL_VIEW_RESIZED,
    SDL_EVENT_WINDOW_MINIMIZED, SDL_EVENT_WINDOW_MAXIMIZED, SDL_EVENT_WINDOW_RESTORED,
    SDL_EVENT_WINDOW_MOUSE_ENTER, SDL_EVENT_WINDOW_MOUSE_LEAVE, SDL_EVENT_WINDOW_FOCUS_GAINED,
    SDL_EVENT_WINDOW_FOCUS_LOST, SDL_EVENT_WINDOW_CLOSE_REQUESTED, SDL_EVENT_WINDOW_HIT_TEST,
    SDL_EVENT_WINDOW_ICCPROF_CHANGED, SDL_EVENT_WINDOW_DISPLAY_CHANGED, SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED,
    SDL_EVENT_WINDOW_SAFE_AREA_CHANGED, SDL_EVENT_WINDOW_OCCLUDED, SDL_EVENT_WINDOW_ENTER_FULLSCREEN,
    SDL_EVENT_WINDOW_LEAVE_FULLSCREEN, SDL_EVENT_WINDOW_DESTROYED,
    SDL_EVENT_KEY_DOWN = 0x300, SDL_EVENT_KEY_UP, SDL_EVENT_TEXT_EDITING, SDL_EVENT_TEXT_INPUT,
    SDL_EVENT_KEYMAP_CHANGED, SDL_EVENT_KEYBOARD_ADDED, SDL_EVENT_KEYBOARD_REMOVED,
    SDL_EVENT_MOUSE_MOTION = 0x400, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP,
    SDL_EVENT_MOUSE_WHEEL, SDL_EVENT_MOUSE_ADDED, SDL_EVENT_MOUSE_REMOVED,
    SDL_EVENT_JOYSTICK_AXIS_MOTION = 0x600, SDL_EVENT_JOYSTICK_BALL_MOTION, SDL_EVENT_JOYSTICK_HAT_MOTION,
    SDL_EVENT_JOYSTICK_BUTTON_DOWN, SDL_EVENT_JOYSTICK_BUTTON_UP, SDL_EVENT_JOYSTICK_ADDED,
    SDL_EVENT_JOYSTICK_REMOVED, SDL_EVENT_JOYSTICK_BATTERY_UPDATED, SDL_EVENT_JOYSTICK_UPDATE_COMPLETE,
    SDL_EVENT_GAMEPAD_AXIS_MOTION = 0x650, SDL_EVENT_GAMEPAD_BUTTON_DOWN, SDL_EVENT_GAMEPAD_BUTTON_UP,
    SDL_EVENT_GAMEPAD_ADDED, SDL_EVENT_GAMEPAD_REMOVED, SDL_EVENT_GAMEPAD_REMAPPED,
    SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN, SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION, SDL_EVENT_GAMEPAD_TOUCHPAD_UP,
    SDL_EVENT_GAMEPAD_SENSOR_UPDATE, SDL_EVENT_GAMEPAD_UPDATE_COMPLETE, SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED,
    SDL_EVENT_USER = 0x8000,
    SDL_EVENT_LAST = 0xFFFF
} SDL_EventType;

#define MP3_EVENT_HEAD Uint32 type; Uint32 reserved; Uint64 timestamp
typedef struct SDL_CommonEvent { MP3_EVENT_HEAD; } SDL_CommonEvent;
typedef struct SDL_QuitEvent { MP3_EVENT_HEAD; } SDL_QuitEvent;
typedef struct SDL_DisplayEvent { MP3_EVENT_HEAD; SDL_DisplayID displayID; Sint32 data1, data2; } SDL_DisplayEvent;
typedef struct SDL_WindowEvent { MP3_EVENT_HEAD; SDL_WindowID windowID; Sint32 data1, data2; } SDL_WindowEvent;
typedef struct SDL_KeyboardDeviceEvent { MP3_EVENT_HEAD; SDL_KeyboardID which; } SDL_KeyboardDeviceEvent;
typedef struct SDL_KeyboardEvent {
    MP3_EVENT_HEAD; SDL_WindowID windowID; SDL_KeyboardID which; SDL_Scancode scancode; SDL_Keycode key;
    Uint16 mod; Uint16 raw; bool down; bool repeat;
} SDL_KeyboardEvent;
typedef struct SDL_TextInputEvent { MP3_EVENT_HEAD; SDL_WindowID windowID; const char *text; } SDL_TextInputEvent;
typedef struct SDL_MouseDeviceEvent { MP3_EVENT_HEAD; SDL_MouseID which; } SDL_MouseDeviceEvent;
typedef struct SDL_MouseMotionEvent {
    MP3_EVENT_HEAD; SDL_WindowID windowID; SDL_MouseID which; SDL_MouseButtonFlags state;
    float x, y, xrel, yrel;
} SDL_MouseMotionEvent;
typedef struct SDL_MouseButtonEvent {
    MP3_EVENT_HEAD; SDL_WindowID windowID; SDL_MouseID which; Uint8 button; bool down; Uint8 clicks; Uint8 padding;
    float x, y;
} SDL_MouseButtonEvent;
typedef struct SDL_MouseWheelEvent {
    MP3_EVENT_HEAD; SDL_WindowID windowID; SDL_MouseID which; float x, y; Uint32 direction;
    float mouse_x, mouse_y; Sint32 integer_x, integer_y;
} SDL_MouseWheelEvent;
typedef struct SDL_JoyDeviceEvent { MP3_EVENT_HEAD; SDL_JoystickID which; } SDL_JoyDeviceEvent;
typedef struct SDL_JoyBatteryEvent { MP3_EVENT_HEAD; SDL_JoystickID which; SDL_PowerState state; int percent; } SDL_JoyBatteryEvent;
typedef struct SDL_JoyAxisEvent { MP3_EVENT_HEAD; SDL_JoystickID which; Uint8 axis; Sint16 value; } SDL_JoyAxisEvent;
typedef struct SDL_JoyButtonEvent { MP3_EVENT_HEAD; SDL_JoystickID which; Uint8 button; bool down; } SDL_JoyButtonEvent;
typedef struct SDL_JoyHatEvent { MP3_EVENT_HEAD; SDL_JoystickID which; Uint8 hat; Uint8 value; } SDL_JoyHatEvent;
typedef struct SDL_GamepadDeviceEvent { MP3_EVENT_HEAD; SDL_JoystickID which; } SDL_GamepadDeviceEvent;
typedef struct SDL_GamepadAxisEvent { MP3_EVENT_HEAD; SDL_JoystickID which; Uint8 axis; Sint16 value; } SDL_GamepadAxisEvent;
typedef struct SDL_GamepadButtonEvent { MP3_EVENT_HEAD; SDL_JoystickID which; Uint8 button; bool down; } SDL_GamepadButtonEvent;
typedef struct SDL_GamepadTouchpadEvent {
    MP3_EVENT_HEAD; SDL_JoystickID which; Sint32 touchpad, finger; float x, y, pressure;
} SDL_GamepadTouchpadEvent;
typedef struct SDL_GamepadSensorEvent {
    MP3_EVENT_HEAD; SDL_JoystickID which; Sint32 sensor; float data[3]; Uint64 sensor_timestamp;
} SDL_GamepadSensorEvent;
typedef struct SDL_UserEvent { MP3_EVENT_HEAD; SDL_WindowID windowID; Sint32 code; void *data1, *data2; } SDL_UserEvent;

typedef union SDL_Event {
    Uint32 type;
    SDL_CommonEvent common;
    SDL_QuitEvent quit;
    SDL_DisplayEvent display;
    SDL_WindowEvent window;
    SDL_KeyboardDeviceEvent kdevice;
    SDL_KeyboardEvent key;
    SDL_TextInputEvent text;
    SDL_MouseDeviceEvent mdevice;
    SDL_MouseMotionEvent motion;
    SDL_MouseButtonEvent button;
    SDL_MouseWheelEvent wheel;
    SDL_JoyDeviceEvent jdevice;
    SDL_JoyBatteryEvent jbattery;
    SDL_JoyAxisEvent jaxis;
    SDL_JoyButtonEvent jbutton;
    SDL_JoyHatEvent jhat;
    SDL_GamepadDeviceEvent gdevice;
    SDL_GamepadAxisEvent gaxis;
    SDL_GamepadButtonEvent gbutton;
    SDL_GamepadTouchpadEvent gtouchpad;
    SDL_GamepadSensorEvent gsensor;
    SDL_UserEvent user;
    Uint8 padding[128];
} SDL_Event;

typedef bool (*SDL_EventFilter)(void *userdata, SDL_Event *event);
bool mp3_PollEvent(SDL_Event *e);
bool mp3_PushEvent(SDL_Event *e);
bool mp3_AddEventWatch(SDL_EventFilter fn, void *ud);
void mp3_RemoveEventWatch(SDL_EventFilter fn, void *ud);
#define SDL_PollEvent(e)                    mp3_PollEvent(e)
#define SDL_PushEvent(e)                    mp3_PushEvent(e)
#define SDL_AddEventWatch(fn, ud)           mp3_AddEventWatch((fn), (ud))
#define SDL_RemoveEventWatch(fn, ud)        mp3_RemoveEventWatch((fn), (ud))

/* ---- keyboard and mouse ---- */
const bool *mp3_GetKeyboardState(int *n);
#define SDL_GetKeyboardState(n)             mp3_GetKeyboardState(n)
#define SDL_GetKeyFromScancode(sc, mod, ev) SDL_GetKeyFromScancode(sc)
SDL_Scancode mp3_GetScancodeFromKey(SDL_Keycode k, Uint16 *mod);
#define SDL_GetScancodeFromKey(k, mod)      mp3_GetScancodeFromKey((k), (mod))
bool mp3_StartTextInput(SDL_Window *w);
bool mp3_StopTextInput(SDL_Window *w);
#define SDL_StartTextInput(w)               mp3_StartTextInput(w)
#define SDL_StopTextInput(w)                mp3_StopTextInput(w)
#define SDL_TextInputActive(w)              ((bool) SDL_IsTextInputActive())
SDL_MouseButtonFlags mp3_GetMouseState(float *x, float *y);
SDL_MouseButtonFlags mp3_GetRelativeMouseState(float *x, float *y);
#define SDL_GetMouseState(x, y)             mp3_GetMouseState((x), (y))
#define SDL_GetRelativeMouseState(x, y)     mp3_GetRelativeMouseState((x), (y))
bool mp3_ShowCursor(void);
bool mp3_HideCursor(void);
#define SDL_ShowCursor()                    mp3_ShowCursor()
#define SDL_HideCursor()                    mp3_HideCursor()
bool mp3_CursorVisible(void);
#define SDL_CursorVisible()                 mp3_CursorVisible()
#define SDL_WarpMouseInWindow(w, x, y)      SDL_WarpMouseInWindow((w), (int) (x), (int) (y))
#define SDL_GetWindowRelativeMouseMode(w)   ((void) (w), (bool) SDL_GetRelativeMouseMode())
#define SDL_SetWindowRelativeMouseMode(w, on) ((void) (w), SDL_SetRelativeMouseMode((on) ? SDL_TRUE : SDL_FALSE) == 0)
SDL_KeyboardID *mp3_GetKeyboards(int *n);
SDL_MouseID *mp3_GetMice(int *n);
#define SDL_GetKeyboards(n)                 mp3_GetKeyboards(n)
#define SDL_GetMice(n)                      mp3_GetMice(n)
const char *mp3_GetKeyboardNameForID(SDL_KeyboardID id);
const char *mp3_GetMouseNameForID(SDL_MouseID id);
#define SDL_GetKeyboardNameForID(id)        mp3_GetKeyboardNameForID(id)
#define SDL_GetMouseNameForID(id)           mp3_GetMouseNameForID(id)

/* ---- joysticks and gamepads, by instance id as in SDL3 ---- */
typedef enum SDL_GamepadType {
    SDL_GAMEPAD_TYPE_UNKNOWN = 0, SDL_GAMEPAD_TYPE_STANDARD, SDL_GAMEPAD_TYPE_XBOX360, SDL_GAMEPAD_TYPE_XBOXONE,
    SDL_GAMEPAD_TYPE_PS3, SDL_GAMEPAD_TYPE_PS4, SDL_GAMEPAD_TYPE_PS5, SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO,
    SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT, SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT,
    SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR, SDL_GAMEPAD_TYPE_GAMECUBE, SDL_GAMEPAD_TYPE_STEAM,
    SDL_GAMEPAD_TYPE_COUNT
} SDL_GamepadType;
typedef enum SDL_GamepadButton {
    SDL_GAMEPAD_BUTTON_INVALID = -1, SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST,
    SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_GUIDE, SDL_GAMEPAD_BUTTON_START,
    SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,
    SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN,
    SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, SDL_GAMEPAD_BUTTON_MISC1,
    SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1, SDL_GAMEPAD_BUTTON_LEFT_PADDLE1, SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2,
    SDL_GAMEPAD_BUTTON_LEFT_PADDLE2, SDL_GAMEPAD_BUTTON_TOUCHPAD, SDL_GAMEPAD_BUTTON_MISC2,
    SDL_GAMEPAD_BUTTON_MISC3, SDL_GAMEPAD_BUTTON_MISC4, SDL_GAMEPAD_BUTTON_MISC5, SDL_GAMEPAD_BUTTON_MISC6,
    SDL_GAMEPAD_BUTTON_COUNT
} SDL_GamepadButton;
typedef enum SDL_GamepadAxis {
    SDL_GAMEPAD_AXIS_INVALID = -1, SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, SDL_GAMEPAD_AXIS_RIGHTX,
    SDL_GAMEPAD_AXIS_RIGHTY, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_GAMEPAD_AXIS_COUNT
} SDL_GamepadAxis;
typedef enum SDL_GamepadBindingType {
    SDL_GAMEPAD_BINDTYPE_NONE = 0, SDL_GAMEPAD_BINDTYPE_BUTTON, SDL_GAMEPAD_BINDTYPE_AXIS, SDL_GAMEPAD_BINDTYPE_HAT
} SDL_GamepadBindingType;
typedef struct SDL_GamepadBinding {
    SDL_GamepadBindingType input_type;
    union {
        int button;
        struct { int axis, axis_min, axis_max; } axis;
        struct { int hat, hat_mask; } hat;
    } input;
    SDL_GamepadBindingType output_type;
    union {
        SDL_GamepadButton button;
        struct { SDL_GamepadAxis axis; int axis_min, axis_max; } axis;
    } output;
} SDL_GamepadBinding;

SDL_JoystickID *mp3_GetJoysticks(int *n);
bool mp3_IsGamepad(SDL_JoystickID id);
SDL_Gamepad *mp3_OpenGamepad(SDL_JoystickID id);
SDL_Joystick *mp3_OpenJoystick(SDL_JoystickID id);
const char *mp3_GetJoystickNameForID(SDL_JoystickID id);
const char *mp3_GetGamepadNameForID(SDL_JoystickID id);
SDL_GUID mp3_GetJoystickGUIDForID(SDL_JoystickID id);
Uint16 mp3_GetJoystickVendorForID(SDL_JoystickID id);
Uint16 mp3_GetJoystickProductForID(SDL_JoystickID id);
SDL_JoystickType mp3_GetJoystickTypeForID(SDL_JoystickID id);
#define SDL_GetJoysticks(n)                 mp3_GetJoysticks(n)
#define SDL_IsGamepad(id)                   mp3_IsGamepad(id)
#define SDL_OpenGamepad(id)                 mp3_OpenGamepad(id)
#define SDL_OpenJoystick(id)                mp3_OpenJoystick(id)
#define SDL_GetJoystickNameForID(id)        mp3_GetJoystickNameForID(id)
#define SDL_GetGamepadNameForID(id)         mp3_GetGamepadNameForID(id)
#define SDL_GetJoystickGUIDForID(id)        mp3_GetJoystickGUIDForID(id)
#define SDL_GetJoystickVendorForID(id)      mp3_GetJoystickVendorForID(id)
#define SDL_GetJoystickProductForID(id)     mp3_GetJoystickProductForID(id)
#define SDL_GetJoystickTypeForID(id)        mp3_GetJoystickTypeForID(id)
#define SDL_CloseGamepad(g)                 SDL_GameControllerClose(g)
#define SDL_CloseJoystick(j)                SDL_JoystickClose(j)
#define SDL_GetGamepadJoystick(g)           SDL_GameControllerGetJoystick(g)
#define SDL_GetJoystickID(j)                SDL_JoystickInstanceID(j)
#define SDL_GetGamepadAxis(g, a)            SDL_GameControllerGetAxis((g), (SDL_GameControllerAxis) (a))
#define SDL_GetGamepadButton(g, b)          mp3_GetGamepadButton((g), (b))
bool mp3_GetGamepadButton(SDL_Gamepad *g, SDL_GamepadButton b);
SDL_GamepadType mp3_GetGamepadType(SDL_Gamepad *g);
#define SDL_GetGamepadType(g)               mp3_GetGamepadType(g)
const char *mp3_GetGamepadStringForType(SDL_GamepadType t);
#define SDL_GetGamepadStringForType(t)      mp3_GetGamepadStringForType(t)
#define SDL_GetGamepadStringForAxis(a)      SDL_GameControllerGetStringForAxis((SDL_GameControllerAxis) (a))
const char *mp3_GetGamepadStringForButton(SDL_GamepadButton b);
#define SDL_GetGamepadStringForButton(b)    mp3_GetGamepadStringForButton(b)
#define SDL_GetGamepadAxisFromString(s)     ((SDL_GamepadAxis) SDL_GameControllerGetAxisFromString(s))
SDL_GamepadButton mp3_GetGamepadButtonFromString(const char *s);
#define SDL_GetGamepadButtonFromString(s)   mp3_GetGamepadButtonFromString(s)
#define SDL_GetGamepadName(g)               SDL_GameControllerName(g)
#define SDL_GetJoystickName(j)              SDL_JoystickName(j)
#define SDL_GetGamepadMapping(g)            SDL_GameControllerMapping(g)
SDL_GamepadBinding **mp3_GetGamepadBindings(SDL_Gamepad *g, int *n);
#define SDL_GetGamepadBindings(g, n)        mp3_GetGamepadBindings((g), (n))
SDL_PropertiesID mp3_GetGamepadProperties(SDL_Gamepad *g);
SDL_PropertiesID mp3_GetJoystickProperties(SDL_Joystick *j);
#define SDL_GetGamepadProperties(g)         mp3_GetGamepadProperties(g)
#define SDL_GetJoystickProperties(j)        mp3_GetJoystickProperties(j)
#define SDL_RumbleGamepad(g, lo, hi, ms)    (SDL_GameControllerRumble((g), (lo), (hi), (ms)) == 0)
#define SDL_RumbleGamepadTriggers(g, l, r, ms) (SDL_GameControllerRumbleTriggers((g), (l), (r), (ms)) == 0)
#define SDL_RumbleJoystick(j, lo, hi, ms)   (SDL_JoystickRumble((j), (lo), (hi), (ms)) == 0)
#define SDL_SetGamepadLED(g, r, gr, b)      (SDL_GameControllerSetLED((g), (r), (gr), (b)) == 0)
#define SDL_SetGamepadPlayerIndex(g, i)     (SDL_GameControllerSetPlayerIndex((g), (i)), true)
#define SDL_SendGamepadEffect(g, d, n)      (SDL_GameControllerSendEffect((g), (d), (n)) == 0)
#define SDL_GamepadHasSensor(g, t)          ((bool) SDL_GameControllerHasSensor((g), (t)))
#define SDL_SetGamepadSensorEnabled(g, t, on) (SDL_GameControllerSetSensorEnabled((g), (t), (on) ? SDL_TRUE : SDL_FALSE) == 0)
#define SDL_GetGamepadSensorDataRate(g, t)  SDL_GameControllerGetSensorDataRate((g), (t))
#define SDL_GetNumGamepadTouchpads(g)       SDL_GameControllerGetNumTouchpads(g)
#define SDL_GamepadConnected(g)             ((bool) SDL_GameControllerGetAttached(g))
#define SDL_JoystickConnected(j)            ((bool) SDL_JoystickGetAttached(j))
#define SDL_GetGamepadVendor(g)             SDL_GameControllerGetVendor(g)
#define SDL_GetGamepadProduct(g)            SDL_GameControllerGetProduct(g)
#define SDL_GetGamepadSteamHandle(g)        ((void) (g), (Uint64) 0)
SDL_PowerState mp3_GetJoystickPowerInfo(SDL_Joystick *j, int *pct);
#define SDL_GetJoystickPowerInfo(j, pct)    mp3_GetJoystickPowerInfo((j), (pct))
#define SDL_GetGamepadPowerInfo(g, pct)     mp3_GetJoystickPowerInfo(SDL_GameControllerGetJoystick(g), (pct))
#define SDL_GetNumJoystickAxes(j)           SDL_JoystickNumAxes(j)
#define SDL_GetNumJoystickButtons(j)        SDL_JoystickNumButtons(j)
#define SDL_GetNumJoystickHats(j)           SDL_JoystickNumHats(j)
#define SDL_GetJoystickAxis(j, a)           SDL_JoystickGetAxis((j), (a))
#define SDL_GetJoystickButton(j, b)         ((bool) SDL_JoystickGetButton((j), (b)))
#define SDL_GetJoystickHat(j, h)            SDL_JoystickGetHat((j), (h))
#define SDL_GetJoystickGUID(j)              SDL_JoystickGetGUID(j)
#define SDL_UpdateGamepads()                SDL_GameControllerUpdate()
#define SDL_UpdateJoysticks()               SDL_JoystickUpdate()
int mp3_AddGamepadMappingsFromIO(SDL_IOStream *io, bool closeio);
#define SDL_AddGamepadMappingsFromIO(io, c) mp3_AddGamepadMappingsFromIO((io), (c))
#define SDL_AddGamepadMappingsFromFile(p)   SDL_GameControllerAddMappingsFromFile(p)

/* ---- audio: SDL3's stream-on-a-device model over an SDL2 device ---- */
#define SDL_AUDIO_U8      AUDIO_U8
#define SDL_AUDIO_S8      AUDIO_S8
#define SDL_AUDIO_S16     AUDIO_S16SYS
#define SDL_AUDIO_S16LE   AUDIO_S16LSB
#define SDL_AUDIO_S32     AUDIO_S32SYS
#define SDL_AUDIO_F32     AUDIO_F32SYS
#define SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK ((SDL_AudioDeviceID) 0xFFFFFFFFu)
typedef struct SDL_AudioSpec { SDL_AudioFormat format; int channels; int freq; } SDL_AudioSpec;
typedef struct SDL_AudioStream SDL_AudioStream;
typedef void (*SDL_AudioStreamCallback)(void *userdata, SDL_AudioStream *stream, int additional, int total);
SDL_AudioStream *mp3_OpenAudioDeviceStream(SDL_AudioDeviceID dev, const SDL_AudioSpec *spec,
                                           SDL_AudioStreamCallback cb, void *ud);
bool mp3_SetAudioStreamFormat(SDL_AudioStream *s, const SDL_AudioSpec *src, const SDL_AudioSpec *dst);
SDL_AudioDeviceID mp3_GetAudioStreamDevice(SDL_AudioStream *s);
bool mp3_GetAudioDeviceFormat(SDL_AudioDeviceID dev, SDL_AudioSpec *spec, int *frames);
bool mp3_PutAudioStreamData(SDL_AudioStream *s, const void *buf, int len);
int mp3_GetAudioStreamQueued(SDL_AudioStream *s);
bool mp3_ClearAudioStream(SDL_AudioStream *s);
bool mp3_SetAudioStreamFrequencyRatio(SDL_AudioStream *s, float ratio);
bool mp3_ResumeAudioStreamDevice(SDL_AudioStream *s);
bool mp3_PauseAudioStreamDevice(SDL_AudioStream *s);
void mp3_DestroyAudioStream(SDL_AudioStream *s);
SDL_AudioDeviceID *mp3_GetAudioPlaybackDevices(int *n);
const char *mp3_GetAudioDeviceName(SDL_AudioDeviceID id);
#define SDL_OpenAudioDeviceStream(d, s, cb, ud) mp3_OpenAudioDeviceStream((d), (s), (cb), (ud))
#define SDL_SetAudioStreamFormat(s, a, b)   mp3_SetAudioStreamFormat((s), (a), (b))
#define SDL_GetAudioStreamDevice(s)         mp3_GetAudioStreamDevice(s)
#define SDL_GetAudioDeviceFormat(d, s, f)   mp3_GetAudioDeviceFormat((d), (s), (f))
#define SDL_PutAudioStreamData(s, b, n)     mp3_PutAudioStreamData((s), (b), (n))
#define SDL_GetAudioStreamQueued(s)         mp3_GetAudioStreamQueued(s)
#define SDL_ClearAudioStream(s)             mp3_ClearAudioStream(s)
#define SDL_SetAudioStreamFrequencyRatio(s, r) mp3_SetAudioStreamFrequencyRatio((s), (r))
#define SDL_ResumeAudioStreamDevice(s)      mp3_ResumeAudioStreamDevice(s)
#define SDL_PauseAudioStreamDevice(s)       mp3_PauseAudioStreamDevice(s)
#define SDL_DestroyAudioStream(s)           mp3_DestroyAudioStream(s)
#define SDL_GetAudioPlaybackDevices(n)      mp3_GetAudioPlaybackDevices(n)
#define SDL_GetAudioDeviceName(id)          mp3_GetAudioDeviceName(id)

/* ---- displays and windows ---- */
typedef struct SDL_DisplayMode {
    SDL_DisplayID displayID; SDL_PixelFormat format; int w, h; float pixel_density; float refresh_rate;
    int refresh_rate_numerator, refresh_rate_denominator; void *internal;
} SDL_DisplayMode;
SDL_DisplayID *mp3_GetDisplays(int *n);
#define SDL_GetDisplays(n)                  mp3_GetDisplays(n)
#define SDL_GetPrimaryDisplay()             ((SDL_DisplayID) 1)
const SDL_DisplayMode *mp3_GetCurrentDisplayMode(SDL_DisplayID id);
const SDL_DisplayMode *mp3_GetDesktopDisplayMode(SDL_DisplayID id);
SDL_DisplayMode **mp3_GetFullscreenDisplayModes(SDL_DisplayID id, int *n);
bool mp3_GetClosestFullscreenDisplayMode(SDL_DisplayID id, int w, int h, float hz, bool hd, SDL_DisplayMode *out);
#define SDL_GetCurrentDisplayMode(id)       mp3_GetCurrentDisplayMode(id)
#define SDL_GetDesktopDisplayMode(id)       mp3_GetDesktopDisplayMode(id)
#define SDL_GetFullscreenDisplayModes(id, n) mp3_GetFullscreenDisplayModes((id), (n))
#define SDL_GetClosestFullscreenDisplayMode(id, w, h, hz, hd, out) mp3_GetClosestFullscreenDisplayMode((id), (w), (h), (hz), (hd), (out))
#define SDL_GetDisplayBounds(id, r)         (SDL_GetDisplayBounds((int) (id) - 1, (r)) == 0)
#define SDL_GetDisplayUsableBounds(id, r)   (SDL_GetDisplayUsableBounds((int) (id) - 1, (r)) == 0)
#define SDL_GetDisplayName(id)              SDL_GetDisplayName((int) (id) - 1)
#define SDL_GetDisplayContentScale(id)      ((void) (id), 1.0f)
#define SDL_GetDisplayProperties(id)        ((void) (id), (SDL_PropertiesID) 0)
#define SDL_GetDisplayForWindow(w)          ((SDL_DisplayID) (SDL_GetWindowDisplayIndex(w) + 1))
SDL_Window *mp3_CreateWindow(const char *title, int w, int h, Uint64 flags);
SDL_Window *mp3_CreateWindowWithProperties(SDL_PropertiesID p);
void mp3_DestroyWindow(SDL_Window *w);
SDL_Window **mp3_GetWindows(int *n);
#define SDL_CreateWindow(t, w, h, f)        mp3_CreateWindow((t), (w), (h), (f))
#define SDL_CreateWindowWithProperties(p)   mp3_CreateWindowWithProperties(p)
#define SDL_DestroyWindow(w)                mp3_DestroyWindow(w)
#define SDL_GetWindows(n)                   mp3_GetWindows(n)
bool mp3_SetWindowFullscreen(SDL_Window *w, bool on);
bool mp3_SetWindowFullscreenMode(SDL_Window *w, const SDL_DisplayMode *m);
const SDL_DisplayMode *mp3_GetWindowFullscreenMode(SDL_Window *w);
#define SDL_SetWindowFullscreen(w, on)      mp3_SetWindowFullscreen((w), (on))
#define SDL_SetWindowFullscreenMode(w, m)   mp3_SetWindowFullscreenMode((w), (m))
#define SDL_GetWindowFullscreenMode(w)      mp3_GetWindowFullscreenMode(w)
#define SDL_GetWindowSize(w, x, y)          (SDL_GetWindowSize((w), (x), (y)), true)
#define SDL_GetWindowSizeInPixels(w, x, y)  (SDL_GL_GetDrawableSize((w), (x), (y)), true)
#define SDL_GetWindowPosition(w, x, y)      (SDL_GetWindowPosition((w), (x), (y)), true)
#define SDL_SetWindowPosition(w, x, y)      (SDL_SetWindowPosition((w), (x), (y)), true)
#define SDL_SetWindowSize(w, x, y)          (SDL_SetWindowSize((w), (x), (y)), true)
#define SDL_SetWindowBordered(w, on)        (SDL_SetWindowBordered((w), (on) ? SDL_TRUE : SDL_FALSE), true)
#define SDL_SetWindowResizable(w, on)       (SDL_SetWindowResizable((w), (on) ? SDL_TRUE : SDL_FALSE), true)
#define SDL_SetWindowTitle(w, t)            (SDL_SetWindowTitle((w), (t)), true)
#define SDL_SetWindowIcon(w, s)             (SDL_SetWindowIcon((w), (s)), true)
#define SDL_ShowWindow(w)                   (SDL_ShowWindow(w), true)
#define SDL_HideWindow(w)                   (SDL_HideWindow(w), true)
#define SDL_MaximizeWindow(w)               (SDL_MaximizeWindow(w), true)
#define SDL_RestoreWindow(w)                (SDL_RestoreWindow(w), true)
#define SDL_SyncWindow(w)                   ((void) (w), SDL_PumpEvents(), true)
#define SDL_GetWindowBordersSize(w, t, l, b, r) (SDL_GetWindowBordersSize((w), (t), (l), (b), (r)) == 0)
#define SDL_GetWindowDisplayScale(w)        ((void) (w), 1.0f)
float mp3_GetWindowPixelDensity(SDL_Window *w);
#define SDL_GetWindowPixelDensity(w)        mp3_GetWindowPixelDensity(w)

/* ---- SDL_GPU: not on this system. Midas's window code names these outside its GE_GPU blocks;
 * with no device created they are never reached. ---- */
typedef struct SDL_GPUDevice SDL_GPUDevice;
typedef enum SDL_GPUPresentMode {
    SDL_GPU_PRESENTMODE_VSYNC, SDL_GPU_PRESENTMODE_IMMEDIATE, SDL_GPU_PRESENTMODE_MAILBOX
} SDL_GPUPresentMode;
typedef enum SDL_GPUSwapchainComposition {
    SDL_GPU_SWAPCHAINCOMPOSITION_SDR, SDL_GPU_SWAPCHAINCOMPOSITION_SDR_LINEAR,
    SDL_GPU_SWAPCHAINCOMPOSITION_HDR_EXTENDED_LINEAR, SDL_GPU_SWAPCHAINCOMPOSITION_HDR10_ST2084
} SDL_GPUSwapchainComposition;
static inline bool SDL_ClaimWindowForGPUDevice(SDL_GPUDevice *d, SDL_Window *w) { (void) d; (void) w; return false; }
static inline void SDL_ReleaseWindowFromGPUDevice(SDL_GPUDevice *d, SDL_Window *w) { (void) d; (void) w; }
static inline bool SDL_WindowSupportsGPUSwapchainComposition(SDL_GPUDevice *d, SDL_Window *w, SDL_GPUSwapchainComposition c)
{ (void) d; (void) w; return c == SDL_GPU_SWAPCHAINCOMPOSITION_SDR; }
static inline bool SDL_WindowSupportsGPUPresentMode(SDL_GPUDevice *d, SDL_Window *w, SDL_GPUPresentMode m)
{ (void) d; (void) w; return m == SDL_GPU_PRESENTMODE_VSYNC; }
static inline bool SDL_SetGPUSwapchainParameters(SDL_GPUDevice *d, SDL_Window *w, SDL_GPUSwapchainComposition c, SDL_GPUPresentMode m)
{ (void) d; (void) w; (void) c; (void) m; return false; }

/* ---- OpenGL ---- */
#define SDL_GL_SetAttribute(a, v)           (SDL_GL_SetAttribute((a), (v)) == 0)
#define SDL_GL_MakeCurrent(w, c)            (SDL_GL_MakeCurrent((w), (c)) == 0)
/* mp_sdl3.c: 0 whatever is asked while the refresh wait paces the frames (port/src/mp_refresh.c) */
bool mp3_GL_SetSwapInterval(int interval);
int portRefreshWaitOn(void);       /* port/src/mp_refresh.c: the refresh wait paces the frames */
int portRefreshBeforeSwap(void);   /* ... before each swap; 1: it paced the last pump (no frame limiter) */
#define SDL_GL_SetSwapInterval(i)           mp3_GL_SetSwapInterval(i)
#define SDL_GL_GetSwapInterval(p)           (*(p) = SDL_GL_GetSwapInterval(), true)
#define SDL_GL_SwapWindow(w)                (SDL_GL_SwapWindow(w), true)
#define SDL_GL_DestroyContext(c)            (SDL_GL_DeleteContext(c), true)

#ifdef __cplusplus
}
#endif
#endif
