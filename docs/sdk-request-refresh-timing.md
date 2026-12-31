# Request: refresh timing from the driver

> **Answered and implemented (2026-12-30).** The Pinedra developer added all three calls in SDK
> 0.5.89 ([issue #1](https://github.com/kuzearcade/MidasPinedra/issues/1),
> [release](https://github.com/catallo/pinedra-gpu/releases/tag/driver-v0.5.89)):
> `pnd_gl_refresh_info` with the signature below, `pnd_gl_frame_info` (swap, finished and shown times,
> for measuring), and `pnd_gl_wait_before_refresh`, the one meant for a released game. The port now
> pins SDK 0.5.89 and paces with the wait, just before the pad read, at swap interval 0, with a wait
> that follows the game's frame time (`overlay/port/src/mp_refresh.c`). Press to screen went from a
> mean of 40.3 ms (33 or 50 ms) to 34.6 ms (33 ms, 90th percentile 33.8) at unchanged frame rates:
> [performance.md, "Input delay"](performance.md#input-delay). On the side question: the GPU can't
> start drawing pixels before the swap; it sorts the triangles while the frame is built, but needs
> the whole frame first.
>
> The request as sent follows.

To: the Pinedra SDK developers
From: the MidasPinedra port (Project Midas on Pinedra, SDK 0.5.83)
Date: 2026-12-29

## Summary

We'd like the driver to tell a program when the screen's refreshes happen, and when its frames were
finished and shown. With that, a 60 fps game can start each frame so that it finishes just before
the refresh it's meant for. On our port we estimate this would cut the mean press-to-screen time
from about 40 ms to about 34 ms, and remove the presses that take an extra frame. The docs say to
ask for this ("If you need something the driver doesn't offer (the vblank count, which frame is on
screen, timing), ask for it", `09-emulators.md`), so here is the ask.

## What we measured

`tools/arm/inputlag 20 0 pad hat`, on a DE10-Nano at 1000 MHz, HDMI, a heavy indoor scene, the game
at a steady 60 fps. The d-pad turns the view, so the first frame that shows the press is the
game's real reaction.

| Stage | Time |
|---|---|
| Input to the core's ring | about 1 ms |
| Wait for the game's next pad read (once a frame) | 0 to 17 ms |
| Pad read to the core finishing that frame | about 22 ms: ~14.5 ms on the main thread (game logic ~3 ms, GL calls ~9 ms, input and audio), then ~7 ms for the driver thread and the core |
| Frame finished to the refresh that shows it | 0 to 17 ms |
| **Input to the screen's refresh (`shown_ms`)** | **median 33 ms, mean 40.5 ms; every sample was 33, 49 to 51, or 67 ms** |

Why the samples split into 33 and 50 ms: the program paces itself with a timer at 60.00 Hz, while
the 60 Hz modes refresh at about 59.97 Hz (`09-emulators.md`). The phase between the two drifts.
Per sample, the frame finished 24 to 31 ms after the press when it made the 33 ms refresh, and 33 to
38 ms after the press when it missed it and waited until 50 ms.

What we tried without the driver's help:

| Change | Result |
|---|---|
| No timer, let the vsync swap pace the loop | Worse: mean 46.5 ms. The program runs ahead into the driver's queue, and the swap blocks ~3 ms. |
| Sleep 4 or 8 ms after the swap, to start the next frame later | The frame rate falls to 57 and 46 fps: only about 2 ms of the main thread's frame is free. |
| `PND_THREAD=0` | 59 fps, so not usable. |
| `PND_FRAMES_AHEAD=0`, `PND_CORE_AHEAD=1` | No change. The driver already keeps the queues short here. |

So the only gain left on our side is to start each frame at the right point relative to the
refresh. For that we need to know where the refreshes are, and the program can't see them now.
`pnd_gl_get_stats()` gives a frame count, but no times, and nothing about the screen. We won't read
the core's registers ourselves, as the docs ask.

## What we're asking for

Any of these would work. They're listed from most to least useful to us.

### 1. Refresh timing (the main ask)

```c
/* The screen's refresh timing as the core scans out now: *LAST_NS is when the latest refresh
 * started (CLOCK_MONOTONIC), *PERIOD_NS how long a refresh takes, *COUNT how many refreshes the
 * core has started since the context opened. 1, or 0 when unknown (no context; VRR, where there's
 * no fixed period). */
int pnd_gl_refresh_info(uint64_t *last_ns, uint32_t *period_ns, uint64_t *count);
```

- "Refresh start" should be the moment that matters for the swap: the latest time by which the core
  must have finished a frame for that refresh to show it. If the flip latches some time before the
  first visible line, please either report that time or document the margin.
- CLOCK_MONOTONIC, so it matches `SDL_GetPerformanceCounter()` on Linux and `clock_gettime`.
- Callable from any thread, cheap enough to call once a frame, no system call if possible.
- `*PERIOD_NS` should follow `pnd_gl_set_refresh` / `PND_SCAN_HZ` and `PND_HZ`.

### 2. Frame feedback (very useful for calibrating)

```c
/* For a recent frame, by its number in pnd_gl_counters.frame: when the program swapped it, when the
 * core finished drawing it, and the refresh that first showed it (count and start time, as above).
 * 1, or 0 when that frame is no longer known or not shown yet. */
typedef struct {
    uint64_t swap_ns, done_ns, shown_ns, shown_refresh;
} pnd_gl_frame_times;
int pnd_gl_frame_info(uint32_t frame, pnd_gl_frame_times *out);
```

This is the kind of feedback that `VK_GOOGLE_display_timing` and
`EGL_ANDROID_get_frame_timestamps` give on other systems. With it, a program learns its own "swap to
done" time as it runs (it changes with the scene) and can see when it misses a refresh. Without it,
a program has to guess a fixed margin.

### 3. A wait call (if 1 and 2 are too much)

```c
/* Sleeps until USEC microseconds before the next refresh that a frame swapped now could still
 * make; returns at once if that point has passed. */
void pnd_gl_wait_before_refresh(uint32_t usec);
```

This is simpler, but the program then can't tune its margin from measurements.

## How we'd use it

Per frame, on the main thread:

1. Know R, the time from the pad read to the core finishing the frame. This comes from the frame
   feedback (ask 2), or a fixed estimate with a margin (about 22 ms on our heaviest scenes).
2. Choose the refresh the frame should make: the first one at least R + margin after now.
3. Sleep until that refresh's start minus R minus the margin, then read the pad, run the tick, draw
   and swap. This replaces our timer limiter, which today sleeps between drawing and the swap. That
   wait is time the frame spends holding input that's already old.

Expected effect on our measurement: input to screen ≈ 1 ms + 0 to 17 ms (waiting for the read) +
R + margin. That gives a mean of about 33 to 35 ms instead of 40.5 ms, with the 50 and 67 ms
samples gone. It also gives every game on the SDK a way to pace to the real refresh (59.97 Hz)
instead of a 60.00 Hz timer, which drifts.

## A second, smaller question

After our last GL call and the swap, the core finishes the frame about 7 ms later. Is any of that
something the driver could start earlier, while the frame is still being built? For example, the
core starting to draw as calls arrive rather than at the swap. If that's how it already works,
then the 7 ms is the core's own drawing time and we'll work on drawing less.

## How to reproduce

We can supply a build of the port with test switches (timer limiter off, a fixed frame delay), and
the `inputlag` invocation above. The numbers in this request came from that build.
