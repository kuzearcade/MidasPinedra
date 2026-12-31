# Performance on the MiSTer

All figures are from a DE10-Nano running the Pinedra core at a **1000 MHz** CPU clock, measured in
December 2026. "gfx_run" is the render thread's time per frame (300-frame means, `GE_ROCSTATS=1`).
The budget is 16.7 ms.

## Midas 1.1.0

Measured on December 30, 2026, at 1000 MHz on the same board, with the scripted route (`tool/detroute.py`), `GE_FIXEDTICK=1` and `GE_SEED=1234`.
Midas 1.1.0 changed some game behaviour, so after a few hundred ticks the route no longer plays the same
in the two versions. The comparison uses the stretch where both draw the same frames, timed per
presented frame (`MP_FRAMES`, below).

- In the first 600 ticks of all 20 single-player levels, the work per frame (frame time minus the
  limiter's wait) is the same or lower on 17 levels. It is 0.3–0.5 ms higher on stages 26 and 30.
- Stage 41's heaviest views: 25.1 ms a frame, as on `adfbbf8` (25.0–25.2 ms).
- Armed 4-player matches (stage 38's arena, ticks 600–1750): 17.8 ms a frame against 21.6 ms. Frames
  over 25 ms: 6 against 189.
- 1.1.0 mixes sound on its own thread. On core 0 that thread preempts the game in the middle of a
  frame, and heavy views took 27.1 ms. The port therefore moves it to core 1, beside the GPU driver
  (`MP_AUDIOCORE`, default 1; `-1` leaves it on core 0). Its priority makes no measurable difference.
- 1.1.0's `gfx_run` figure includes the frame limiter's wait. It is not comparable with the
  `adfbbf8` figures below.

## Single player

| Level | Result |
|---|---|
| Stages 9, 20, 22, 23, 24, 25, 26, 27, 28, 30, 34, 36 and 39 | 60 fps after loading |
| Stage 33 | 60 |
| Stages 29 and 32 | mostly 60, with brief dips to the mid-50s |
| Stage 43 | 60 (two 100 s runs on 2026-12-28; an earlier run held about 37 fps and did not reproduce) |
| Stage 35 | 44–45 fps in the heaviest views (**accepted**) |
| Stage 37 | about 53 fps (**accepted**) |
| Stage 41 | 42–47 fps (**accepted**) |

## Video modes (stages 41, 35 and 37)

Drops are frames over 18 ms in a run of about 95 s.

| Mode | Stage 41 gfx_run | Stage 41 drops | Stage 35 gfx_run | Stage 35 drops | Stage 37 gfx_run | Stage 37 drops |
|---|---|---|---|---|---|---|
| 480i (15 kHz default) | 15.56 ms | 392 | – | – | – | – |
| 240p (`PND_240P=1`) | 14.57 ms | 207 | 15.05 ms | 267 | 14.28 ms | 346 |
| 480p (31 kHz) | 15.21 ms | 385 | 15.55 ms | 378 | 14.83 ms | 510 |

240p draws half the lines and is the fastest mode. All three modes render the same picture.

## Four players (bots on every pad, `GE_MPBOTS=1`)

| Map | Result |
|---|---|
| Stages 31, 50, 34 and 38 (bots mostly unarmed) | 60 fps |
| Stage 31, every bot armed (`GE_MPBOTS_ARM=1`) | 48–58 fps (render 15.1 ms a frame) |
| Stage 38, every bot armed | 45–52 fps (render 14.8–15.7 ms) |
| Stage 50, every bot armed | 43–50 fps (render 16.9 ms) |

Armed matches are the heavy case. Since 2026-12-28 a firing gun keeps one cached copy per
distinct content (up to 8), instead of dropping to the interpreter. That cut the render time by
about 3 ms on stage 38 (from 18–19 ms) and 2 ms on stage 31. What is left, per frame on the game
core:
- render: about 50% of the frame. About 2,400 triangles still go through the interpreter:
  rocket and explosion smoke through the see-through sorter (~600, replay ~1.9 ms), four HUDs
  (~840), unregistered lists (~830) and shiny (view-dependent) surfaces;
- game logic: about 14% (~2.7 ms);
- audio mixing: about 6% (~1.2 ms). Moving the mixer to core 1 freed it here but slowed the GPU
  driver on that core by as much, so it was dropped.

A separate render thread is much worse here (24–28 fps), because it shares core 1 with the GPU
driver.

## Where the time goes in the heavy scenes

- The game simulation takes about 3 ms a frame on core 0 and is not the limit.
- The render thread is the limit. On stages 35, 37 and 41 it needs 14–15.5 ms to prepare a
  frame, close to the budget, so any extra work drops a frame. Its main costs:
  - triangles that can't be cached (fogged and animated parts);
  - the see-through surface sorter: about 1.4 ms on stage 41, 0.5 ms with plane grouping off;
  - the GL 1.x driver's per-draw cost.
- Tried without a gain (details in the project's notes): a second-core room helper, a separate
  render thread layout, compiled part walks (`MP_PARTPROG=1`, still in the build but off), and
  faster sorter tests.

## At 800 MHz

This is the clock to set in `run.ini` for boards that can't run at 1000 MHz. Every level runs and plays correctly,
but heavy scenes run below 60 fps. There is no 60 fps target at this clock.

## Input delay

Since SDK 0.5.89 the game paces itself to the screen's refreshes (`overlay/port/src/mp_refresh.c`).
Once a tick, where the pump used to sleep on its 60.00 Hz timer, it calls the driver's
`pnd_gl_wait_before_refresh(usec)`; the game reads the pads right after it; the frame limiter
stands aside and every swap interval the game asks for becomes 0, so the frame is swapped as soon as
it is built and shown at the first refresh after the GPU has drawn it. Before, the limiter slept
between drawing and the swap (3-9 ms a frame in light scenes), with input that was already old, and
its 60.00 Hz drifted against a 59.94/59.97 Hz screen.

**The wait** (`MP_REFRESHWAIT=auto`, the default). With swap interval 0 a frame is shown at the first
refresh after it is done. A wait that is too short makes frames late; one that is much too long
makes quick frames land before the refresh one earlier. Either way, frames that land now on one side
of a refresh and now on the other replace their neighbours: one frame is skipped and one shown
twice. The time from the pump to the GPU being done (R) spreads over more than one refresh in this
game (about 9 ms in light views, 30 in heavy ones), so no fixed wait suits every scene. Measured
with `MP_FRAMEINFO=2` (stage 33, 1000 MHz; `pnd_gl_frame_info` for every frame):

| Fixed wait | Frames shown a refresh late | Frames not shown at all |
|---|---|---|
| 23 ms | 94 of 600 in the steady part | 11 in 2,000 |
| 27 ms | 65 of 600 | 28 in 2,000, mostly light frames done just before the refresh one earlier |
| 31 ms | 54 of 600 | 21 in 2,000 |

So the wait follows the game: every 8 frames it is set from the main thread's time from the pump
to the swap over the last 64 frames, the third longest plus 14 ms (`MP_REFRESHGPU`: the GPU's time
after the swap, 5.5 to 14 ms, 99 % within 12 ms), unless the quickest frames would then be done
before the refresh one earlier; then halfway. It goes up when it is 0.5 ms short and down when it
is 1.5 ms long, within 6 to 32 ms. While the driver doesn't know the refreshes (the first tenth of a
second, a moment after a mode change, variable refresh) or they are far from 60 Hz, the old timer
paces.

**Results** (DE10-Nano, 1000 MHz, HDMI; new build unless noted):

| | Old pacing | Refresh wait |
|---|---|---|
| `inputlag 30 0 pad hat`, stage 33, press to refresh: median / mean / 90th | 33.2 / 40.3 / 50.2 ms (SDK 0.5.83 build); 34.0 / 40.8 / 50.3 ms (`MP_REFRESHWAIT=0`) | 32.7 / 34.6 / 33.8 ms |
| `MP_FRAMEINFO=2`, pump to the refresh that shows the frame, mean (stages 33 ×3, 22, 23) | 32.3-34.5, 31.9, 30.7 ms | 27.5-29.7, 28.4, 25.1 ms |
| the same, 90th percentile | 37-45 ms | 27-32 ms |
| Stage 41 (route, 70 s) | 51.8 fps | 51.9 fps |
| Stage 35 / 37 (standing, 37 s) | 57.5 / 55.8 fps | 58.1 / 55.6 fps |
| Stages 9, 20, 22-30, 32 (standing, 25 s each) | 59.7-59.8 fps (22, 23, 26) | 59.1-60.0 fps |
| Skipped plus repeated refreshes, stage 33, about 25 s (3 runs each) | 28, 26, 9 | 37, 24, 17 |

`inputlag` presses just after a refresh, so its samples sit on whole refreshes (33 or 50 ms before,
33 ms now). For presses at random times add half a refresh (8.3 ms) and the 1 ms to the core's ring
to the pump-to-refresh figures. The skipped and repeated refreshes come mostly from slow game frames
(loading, hitches), which both pacings show; between runs of one build they vary by a factor of 3.
`MP_FRAMES` intervals now follow the moment of each swap, which moves with the frame's work: they
spread around 16.7 ms instead of sitting on it, so count drops from `MP_FRAMEINFO` instead.

Checked with the refresh wait as well: 480p and 480i (core OSD, 31 kHz and 15 kHz), 240p
(`PND_240P=1`), and 480i with the vertical sync following the analog output (a 16.674 ms refresh):
all paced by the wait, 59-60 fps at stage 33.

## Measuring

On the board, with the game started by `run.sh` (or by hand from `/media/fat/midaspinedra`):

```sh
GE_STAGE=<level id> GE_ROCSTATS=1 GE_HITCHMS=18 ./ProjectMidas 2>&1 | grep -E "per frame|hitch"
```

`tool/proflines.py` sums a `perf` profile by source line.

`MP_FRAMES=<file>` writes one line per presented frame at exit: tick, frame interval, gfx_run, swap
and limiter wait, in microseconds. With the same seed and input, two builds compare frame by frame.
`MP_FRAMEINFO=1` prints, every 600 frames and at exit, the time from the pump to the GPU being done
and to the refresh that showed each frame, and how many frames were never shown
(`pnd_gl_frame_info`, 3 to 5 % of a core: measuring only); `MP_FRAMEINFO=2` also writes every pump
and frame to `/tmp/mp_frameinfo.txt`.
`MP_PROF_CLOCK=wall` makes the `MP_PROF` sampler count waiting time too, and `MP_PROF_SCAN=1` names the first
game function on the stack when the sample lands in a library.

### Comparing two builds in armed four-player

Armed bot matches vary too much from run to run to compare frame-rate summaries. The repeatable
benchmark plays the same match every time and compares it tick by tick:

```
setarch linux32 -R ./ProjectMidas   # with this environment:
GE_MP=<arena> GE_MPPLAYERS=4 GE_MPBOTS=1 GE_MPBOTS_ARM=1 GE_MPWSET=random \
GE_SEED=1234 GE_FIXEDTICK=1 GE_STATEHASH=60 GE_FRAMES=3000 MP_BENCH=/tmp/base.txt
```

`<arena>` is the arena name Midas's `GE_MP` takes; the numbers below use stage 38's arena. The bots
(`GE_MPBOTS`), the state hash (`GE_STATEHASH`) and the repeatable weapon rolls (`GE_SEED`) come from
optional test extras that name game internals, so they live in the git-ignored `local/extras/`
folder and are not part of the repository. Without them the port builds and runs as usual, and these
settings do nothing.

Run it once per build (or per setting), then on the PC:

```
tool/mpbench.py base.txt new.txt --logs base.log new.log
```

- `GE_SEED` pins the game's random numbers and the random weapon-set roll, and `GE_FIXEDTICK=1`
  runs one game tick per rendered frame. `--logs` compares the state hashes of the two runs: if
  they differ, the runs did not play the same match and the comparison is void.
- `setarch linux32 -R` turns off address randomisation. With it on, the renderer's caches
  (keyed by pointers) behave differently every run, and its work differs from tick 150 on.
- The tool compares the main thread's CPU time per frame, not the frame's wall time: wall time
  also holds the wait for the display refresh, which varies by several ms between runs. It also
  reports whether both runs made the same draws on every tick.
- Two runs of the same build agree within about 0.05-0.07 ms per frame (ticks 600-1750).
- `MP_SHOTTICK=<tick>` saves a screenshot at that game tick, for a pixel comparison of the same frame.

### Finding where the main thread's time goes

`MP_PROF=<file>` samples the main thread's program counter about every millisecond of its CPU time,
between game ticks `MP_PROF_FROM` and `MP_PROF_TO` (600 and 1750 by default, the benchmark window;
`MP_PROF_US` changes the interval). It adds about 0.7 ms per frame, so use it to find costs, not
to measure them. At exit it writes the samples and the process's memory map; on the PC:

```
tool/mpprof.py prof.txt --elf build-arm-video-release/ProjectMidas \
    --addr2line <toolchain>/bin/arm-buildroot-linux-gnueabihf-addr2line \
    [--match gfx_dxlu] [--within gfx_sp_tri1]
```

It lists functions by samples, both with inlined helpers split out and folded into the function
that holds them, and charges shared-library samples (memcpy, libm) to their caller. `--within`
breaks one function down by inlined helper and source line. Subtract two profiles (for example a
setting on and off) to see where a difference comes from.

Results in armed stage 38, 2026-12-28 (main-thread CPU time per frame, equal matches):

- The planner cache saves 0.85-0.89 ms (`MP_CCUNI=0` turns it off).
- The see-through sort costs about 0.8 ms (`GE_NOXLUSORT=1` turns it off). It is spread over
  capture, eye distances, replay and copies; the sort and its plane pass are only about 0.1 ms.
- The console-workload estimate made for every triangle is now skipped when neither Hardware
  pacing (`tickhz=hw`) nor `GE_HWCAL` reads it: -0.52 ms (`MP_HWFILL=1` keeps it on).
- See-through runs still contiguous after the sort draw without a copy: -0.13 ms
  (`MP_DXLUDIRECT=0` turns it off).
- Together the last two take the frame from 19.2 to 18.5 ms, with identical draws and a
  pixel-identical screenshot.
- `gfx_sp_tri1` re-derived the full draw state for 96% of triangles: a texture-changed flag left on
  a slot the current combiner does not sample (it is cleared only when sampled) defeated the
  per-triangle state hoist. Such a flag no longer forces the recompute: 32% of triangles now
  recompute (nearly all are the first triangle of a 2D rectangle, after a state change), -0.31 ms,
  identical draws and screenshots (`MP_TEXFLAGOLD=1` restores the old rule). The counters behind
  this are printed at exit of an `MP_BENCH` run ("mp-tri:").
- A rectangle's second triangle now copies the two corners it shares with the first instead of
  rebuilding them (1.5 M of 8.5 M vertices in a 3000-frame run): -0.23 and -0.33 ms in two
  alternating pairs, identical draws and screenshots (`MP_RECTMEMO=0` turns it off).
- Every rectangle recompute (759 k per 3000-frame run) came from the serial bump that the run loop
  made for each `G_TEXRECT` (623 k) and `G_FILLRECT` (104 k). Those commands no longer bump it:
  what they change is restored before the next command or goes through the value-sensitive
  combiner setter, whose restore now bumps when it changes the value. The hoist key now holds the
  outcome of the rectangle's one-copy-or-tiling test instead of its raw texture span. Recomputes
  fall from 895 k to 441 k: -0.05 and -0.16 ms in two alternating pairs, with identical draws and
  pixel-identical screenshots in armed stage 38 and single-player stages 33 and 35
  (`MP_RECTHOT=0 MP_RECTFPOLD=1` restores the old rules). The rest are real changes between
  rectangles: combiner (124 k), texture load (115 k) and tile size (34 k).
- 3D triangles rarely reuse vertices because consecutive triangle commands are seldom adjacent
  (646 k triangles follow a vertex load or another command); detail/sky draws (5 k) and cache
  capture (33 k) matter little.
- Armed four-player is about 17.9-18.0 ms per frame after these changes, still above the 16.6 ms budget.
