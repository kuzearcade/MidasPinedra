# MidasPinedra

A build tool that turns **your own GE (USA) cartridge dump** and **your own copy of
Project Midas** (the PC port of the decompilation) into a standalone port for the MiSTer FPGA,
running on the Pinedra GPU core (Pinedra SDK 0.5.89).

This repository has only the tool and original code: the build steps, text edits applied to the
Midas sources at build time, a GL 1.x renderer backend for Pinedra, packaging scripts and tests.
**No game data, assets or disassembly is in it, and none may be added** (see
[Clean-room rules](#clean-room-rules)).

## What you need

- Linux (x86-64) with Python 3.8 or newer, CMake 3.16 or newer, Ninja, `tar` and `ssh`.
- **Your ROM**: GE (USA), as `.z64`, `.v64` or `.n64`. Any byte order works; it is
  checked by SHA1 (`abe01e4a…cfde83` in `.z64` order). Other regions are refused.
- **Project Midas 1.1.0**: the release zip (tag `v1.1.0`, commit `9930e8c`), or a checkout of it.
  Other revisions are refused unless you pass `--allow-other-midas` (unsupported: the edits may not
  apply).
- Internet access for the first build only. The tool downloads and checks the Bootlin GCC 10.2
  toolchains (ARMv7 for the MiSTer, i686 for reference runs) and the Pinedra SDK 0.5.89 into
  `~/.cache/midas-pinedra`.
- A MiSTer with the Pinedra core's needs met (a DE10-Nano; 1000 MHz CPU clock for 60 fps, see
  [Speed](#speed)).

## Build and install

```sh
./mpbuild check --rom path/to/rom.z64 --midas path/to/Project-Midas-v1.1.0.zip
./mpbuild build --rom path/to/rom.z64 --midas path/to/Project-Midas-v1.1.0.zip --out dist
./mpbuild deploy --out dist --host <mister-ip>        # or set MISTER_HOST; or: build ... --deploy <mister-ip>
```

`dist/` mirrors the SD card's `/media/fat`:

- `midaspinedra/`: the game, the core (`core/MidasPinedra.rbf`), libraries, `run.sh`, `run.ini`,
  `midas.ini`, and `Data/baserom.u.z64`. Your ROM is copied in, normalised to `.z64`.
- `Scripts/midaspinedra_setup.sh`: run once from the MiSTer's Scripts menu. It adds
  **GE (Midas)** under `_Pinedra Ports` in the main menu. The entry is of MiSTer's arcade kind
  (`GE (Midas).mra`), the kind MiSTer takes the game's button names from (see [Playing](#playing)),
  and MiSTer loads its core from `_Pinedra Ports/cores/MidasPinedra.rbf`, a copy the setup makes;
  `run.sh` and `mpbuild deploy` keep that copy the same as `midaspinedra/core/`. Coming from an
  older version, run the setup again: it replaces the old `GE (Midas).mgl`. Being an arcade entry,
  a `[arcade]` section in your `MiSTer.ini` applies to it; a `[MidasPinedra]` section further
  down takes a setting back.

Without `deploy`, copy `dist/` onto the card's root yourself (over the network share, or with the
card in a reader). The build runs in `~/.cache/midas-pinedra/work`. Use `--work` to put it
somewhere else. Other build options: `--target host` builds the i686 reference,
`--target x64` builds the port for this machine with its own gcc, SDL2 and OpenGL (it needs the
SDL2 and GL development files; for comparing against Midas's own x64 build, see
[Tests](#tests)),
`--headless` builds with no renderer or sound (for timing and determinism runs), `--debug` builds
without optimisation, and `-j` sets the job count.

## Playing

- **Controller**: the first pad MiSTer sees is player 1, and players 2 to 4 take the next pads.
  Map each pad's buttons once in MiSTer's own menu. Keyboard and mouse work as well. `PAD_PROFILE`
  in `run.ini` picks how every pad plays:
  - `n64` (the default): the N64 controller's layout and the game's original control styles
    (1.1–2.4, picked in the game's Options): stick, A, B, Z on either trigger, L and R on the
    shoulders, Start, and the C buttons on the right stick. Use it with an N64 pad or adapter, or to
    play a modern pad the original way. MiSTer can't put buttons on the right stick, so with a real
    N64 pad (or a raphnet adapter) the C buttons go on spare buttons: C-up on **Y**, C-left on
    **X**, C-down on **L3** and C-right on **R3**, and Z on **L2** (R2 works too). MiSTer's button
    dialog (OSD → Define buttons) asks for them by their N64 names: A, B, C-Left, C-Up, L, R, Start,
    Z, Z again (R2: the dual-stick profile fires there), C-Down, C-Right, then the d-pad and the
    sticks. It skips Select. It also asks for the
    right stick, which an N64 pad doesn't have: MiSTer's main program needs that step. A raphnet
    GC/N64 adapter (also built into some modified N64 pads) needs no mapping: the package brings this
    one for it, installed when the pad has none yet.
  - `dualstick`, for PlayStation or Xbox style pads: the left stick moves, the right stick turns
    the view directly, the right trigger fires, the left trigger aims. The d-pad moves too, and the
    face buttons are reload (X), use (A), next gadget (B) and previous gadget (Y). The shoulders
    change weapon, and clicking a stick crouches. Set `PAD_PROFILE=dualstick` in `run.ini` for it.

  With `PAD_PROFILE` commented out, the pad keeps whatever the game's Options → Controls menu set.
  Under `dualstick`, `PAD_LOOK=natural` gives back the game's own stick response, which eases in
  over a few frames, instead of direct turning.
- **Quit**: leave through the MiSTer menu (OSD → load another core / main menu). Progress is saved
  as you earn it (at the end of each mission) and settings when you leave, and every save is
  written straight to the SD card, so switching the MiSTer off afterwards loses nothing.
- **Video**: the game draws 640×480. The core shows it as:
  - **480p**: core OSD → Video → Analog video: **31 kHz (480p)**.
  - **480i**: the default on a 15 kHz setup (Analog video: Auto or 15 kHz; 15 kHz lines: Auto or
    Interlaced).
  - **240p** (15 kHz, progressive): set `PND_240P=1` in `midaspinedra/run.ini`. The game then draws
    640×240, half the lines.

  OSD choices are kept in `/media/fat/config/MidasPinedra.CFG`.
- **`run.ini`** (in `midaspinedra/`) holds the start settings, as `KEY=VALUE` lines:
  - `PND_240P=1`: 240p, as above.
  - `PND_CPU_MHZ=1000` (the default), `800` or `1200`: the CPU clock (see below).
  - `PAD_PROFILE=n64|dualstick` (`n64` by default) and `PAD_LOOK=direct|natural`: the controller
    profile, as above.
  - `PND_HUD=1`: the SDK's overlay with the frame rate and frame times.
  - `MP_REFRESHWAIT=0`: the old frame pacing (see [Input delay](#input-delay)).
- **Settings menu**: `midaspinedra_settings` in MiSTer's Scripts menu changes `run.ini` without a
  text editor: the controller profile, dual-stick look, the 15 kHz picture, the CPU clock and the
  overlay. Use a keyboard, or a pad:
  up and down choose, A (Enter) picks, B (Esc) goes back. It changes only those lines, keeps a copy
  of the old file as `run.ini.bak`, and the changes apply the next time the game starts.
- **`midas.ini`** holds Midas's own settings. Its `[display]` section is set for the MiSTer
  (`room_cache=2`, `maxfps=60`, `tickhz=60`). Leave those three as they are.

## Speed

The target is 60 fps with no drops at **1000 MHz**, the clock `run.ini` sets (`PND_CPU_MHZ`). A board
that can't take that overclock freezes until it is restarted. Then set 800 in `run.ini` or the
settings menu: the game runs, but heavy scenes run below 60 fps. 1200 MHz is a stronger overclock
that fewer boards take.

Measured on a DE10-Nano at 1000 MHz:

| Level | Result |
|---|---|
| 17 of 20 single-player levels | 60 fps (stages 29 and 32 dip briefly to the mid-50s) |
| Stages 35, 37 and 41 | **Accepted below 60**: 42–53 fps in the heaviest views. The render thread needs about 14–15.5 ms a frame there, against a 16.7 ms budget. |
| 4 players, bots mostly unarmed | 60 fps |
| 4 players, every bot firing | 43–58 fps: not yet at 60 |

These were measured on Midas `adfbbf8`. On 1.1.0 (December 30, 2026, same board), the frames both
versions draw alike take the same time or less on 17 of 20 levels, and armed 4-player matches got
faster; see [docs/performance.md](docs/performance.md).

### Input delay

The game reads the controllers as late as the frame can still make the screen's next refresh, and
the frame goes to the screen as soon as the GPU has drawn it. Pinedra's driver says when the
refreshes come (`pnd_gl_wait_before_refresh`, SDK 0.5.89), and the port moves the wait with the
game's own frame time (`overlay/port/src/mp_refresh.c`). Before, a 60 Hz timer paced the game and
the frame waited before it went out, so a press took 33 or 50 ms to the screen, depending on how the
timer drifted against the refresh.

Measured on a DE10-Nano at 1000 MHz over HDMI, with the SDK's `inputlag` (30 d-pad presses that turn
the view, stage 33): from the press to the refresh that shows it, median 33.2 → 32.7 ms, mean
40.3 → 34.6 ms, 90th percentile 50.2 → 33.8 ms. Frame rates are unchanged. `MP_REFRESHWAIT=0` in
`run.ini` brings back the old pacing. Details in [docs/performance.md](docs/performance.md#input-delay).

## Tests

```sh
python3 -m unittest discover -s tests/host -p "test_*.py"
```

- `test_guard`: the clean-room guard, on synthetic data.
- `test_inputs`: ROM byte orders, size and region checks, and that a Midas zip and the same files in
  a folder hash alike.
- `test_recipes`: every edit in `tool/mpbuild/patches.json` finds its place exactly once in the
  pinned Midas and gives a tree that builds the same way, and the game-name check passes. It needs `MPBUILD_MIDAS=<zip or dir>`, or
  `midas/Project-Midas-v1.1.0.zip`, and is skipped otherwise.
- `test_cc`: the Pinedra colour-combiner translation, compiled and run on the host.
- `test_package`: the setup script's settings and the game's button names (against the N64 pad
  layout), the core copy `run.sh` keeps current, and the pinned SDK.

**Determinism** (x86 against ARM). Feed the same synthetic input script to the headless builds and
compare per-tick state hashes: player 1's facing and position, and the game's random seeds. The
state hash (`GE_STATEHASH`) reads game internals, so it is an optional local extra kept in the
git-ignored `local/extras/` folder; without it the setting does nothing.

```sh
python3 tool/detroute.py route.txt --ticks 3600
GE_STAGE=35 GE_SEED=1234 GE_FIXEDTICK=1 GE_INPUTPLAY=route.txt GE_STATEHASH=60 GE_FRAMES=3700 \
    ./ProjectMidas > run.log 2>&1          # once with each build
python3 tool/dethash.py x86.log arm.log
```

`GE_FIXEDTICK=1` is required. Without it the number of sim steps per frame follows the wall clock,
and even two runs of one build drift apart. The i686 build uses SSE single-precision floats like
Midas's own PC build; with x87 math it parts from ARM within three seconds.

Result (December 2026, stage 35, 3,600 ticks of scripted input): on Midas `adfbbf8` the i686 and
ARM builds gave the same hash at all 61 checkpoints, and so did two runs of each. On 1.1.0 the
i686, x64 and ARM builds agree at all 61 checkpoints, and so do two ARM runs.

**Pictures** (against Midas's own renderer). Build stock Midas 1.1.0 for x64 as its README says
and `./mpbuild build --target x64`. Then take the same frame with both:

```sh
SDL_VIDEODRIVER=offscreen GE_ROM=<rom> GE_STAGE=<stage> GE_FIXEDTICK=1 GE_SEED=7 \
    GE_FRAMES=700 GE_SHOT=300 GE_SHOTRANGE=300,300 ./ProjectMidas   # writes shot_00300.bmp
```

The offscreen driver draws on the GPU without opening a window. On eight stages the port's
picture differs from stock's by 0.4 to 1.5 levels in 255 on average. What remains is what
fixed-function GL can't do (three-point filtering, mip chains, per-pixel fog).

## Clean-room rules

The ROM, the Midas sources and anything built from them stay outside the repository, and so does
any text of the game: no code, no identifiers, no file names. `.gitignore` keeps out `n64_roms/`,
`midas/`, `build/`, `work/`, `dist/`, `out/`, `local/` and ROM files. The
guard checks what would be committed:

```sh
./mpbuild guard --rom <rom> --midas <midas zip>   # build the indexes once (kept in ~/.cache/midas-pinedra/guard)
./mpbuild guard --install-hook                     # run it on every commit (pre-commit hook)
./mpbuild guard                                    # check the work tree now
```

It refuses a file if it:

- is a ROM, binary, archive, media or ELF file, or larger than 512 KB;
- is a unified diff;
- shares any 32-byte run with the ROM, in either byte order or written as a C number list;
- is an exact copy of a Midas file;
- holds 4 or more lines in a row from Midas's `src/`, `include/`, `assets/` or `ld/`;
- names any identifier or file name of the decompiled game (built from your Midas copy: names in
  its game sources that its renderer, libultra's headers, its tools and the system headers lack).

The build still has to change a few Midas files. `tool/mpbuild/patches.json` holds those edits
without quoting Midas: each finds its place by hashes of the file path, the line and the replaced
text, and builds its replacement from our own text plus character ranges copied out of the text it
replaces (see `tool/mpbuild/patches.py`). Prototypes the hard-float ABI needs are generated at build
time from the definitions in your tree. The readable edit list it is compiled from stays in the
git-ignored `local/` folder:

```sh
./mpbuild patches --midas <midas zip>   # local/patches_src.json -> tool/mpbuild/patches.json
```

The compiler checks that the hashed edits reproduce the readable ones byte for byte, and that our
own text in them names nothing of the game. `local/extras/` may hold optional test harnesses that
do name game internals (the 4-player bots, the state hash); the build uses them when present and
runs without them.

## Layout

| Path | What |
|---|---|
| `mpbuild`, `tool/mpbuild/` | the build tool: input checks, toolchain fetch, source edits, CMake, packaging, deploy, guard |
| `overlay/` | original sources laid over the Midas tree: `port/pinedra/` (the GL 1.x backend), `port/sdl3shim/` (the SDL3 calls Midas 1.1.0 makes, on the SDK's SDL2) and `port/src/mp_*.c` (sim profiler, frame pacing to the screen's refreshes, stand-ins for the local extras) |
| `local/` (git-ignored) | the readable edit list, optional test extras and backups: never committed |
| `cmake/` | the CMake hook that swaps in the Pinedra backend, and the compiler wrapper |
| `package/` | `run.sh`, `run.ini` and `midas.ini` as they go on the card |
| `tool/mpbuild/settings.sh` | the settings menu, packaged as `Scripts/midaspinedra_settings.sh` |
| `tool/mpbuild/mister_layouts.txt`, `tool/mpbuild/inputs/` | the MiSTer pad layouts and the preset controller maps |
| `tests/` | host tests |
| `tool/*.py` | profiling and determinism helpers |

## Known limits

- Stages 35, 37 and 41 drop below 60 fps in their heaviest views, even at 1000 MHz.
- 4-player matches where every player is firing run at 43–58 fps.
- Boards that can't run at 1000 MHz need 800 MHz set in `run.ini`, and heavy scenes are slower there.
- Only the US ROM is supported.
- 480i, 480p (31 kHz) and 240p were checked on SDK 0.5.89 by the frame rate and the pacing only
  (the test board has no CRT attached), with the core's 15 kHz and 31 kHz settings, and in 480i
  also with the vertical sync following the analog output (59.97 Hz).
- Standalone only for now. It is not part of a Pinedra ports collection.

## Credits

MidasPinedra only builds on the work of others:

- **[Project Midas](https://github.com/murkantor)** by murkantor and the Project Midas
  contributors: the PC port of the game that this tool builds for the MiSTer. Its own
  acknowledgements list the projects it builds on.
- **[The GE decompilation](https://github.com/n64decomp/007)** by KholdFuzion and
  contributors, which Project Midas is built from.
- **[Fast3D](https://github.com/Emill/n64-fast3d-engine)** by Emill and MaikelChan: the renderer in
  Project Midas that our Pinedra backend plugs into.
- **[Pinedra](https://github.com/catallo/pinedra-gpu)** by catallo: the GPU core, driver, SDL2
  runtime and SDK that run the port on the MiSTer.
- **[MiSTer FPGA](https://github.com/MiSTer-devel)** by Sorgelig and the MiSTer developers: the
  platform, its main program and its scripts.
- **[SDL2](https://github.com/libsdl-org/SDL)** by Sam Lantinga and contributors, in the Pinedra
  runtime, and **[SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB)**, shipped
  with Project Midas.
- **[Bootlin](https://toolchains.bootlin.com)** for the GCC toolchains the build downloads.
- **[raphnet-tech](https://www.raphnet-tech.com)**, whose GC/N64 to USB adapter the preset
  controller map is for.

## Legal

- **Not affiliated:** MidasPinedra is an unofficial fan project. It is not affiliated with or
  endorsed by Nintendo, Rare, MGM, EON Productions or any other rights holder of GE,
  nor by Project Midas, Pinedra or MiSTer FPGA. GE and all related names and trademarks
  belong to their owners.
- **No game content:** this repository contains no ROM, game assets, decompiled code or game text,
  and the guard refuses them. You supply your own cartridge dump and your own copy of Project
  Midas, and the build runs on your own machine.
- **Don't share what you build:** the packaged port contains a copy of your ROM
  (`midaspinedra/Data/`) and code built from the decompilation. Keep it for your own use; don't
  upload or distribute it.
- **This project's licence:** MidasPinedra's own files are under the GNU General Public License,
  version 3 ([LICENSE](LICENSE)). That covers this repository only, not Project Midas, the game or
  anything else the build uses.
- **Licences of what the port uses:**
  - Project Midas's own port code is under the MIT licence. That licence doesn't cover the
    decompiled game code, the game itself or its assets, and it doesn't license the name "Project
    Midas".
  - Fast3D is under the MIT licence; SDL2 and SDL_GameControllerDB under the zlib licence.
  - The Pinedra driver and runtime (the package's `lib/`) are under the GNU LGPL version 3, and the
    Pinedra core (`core/`) under the GNU GPL version 3. They ship unchanged, and their source is at
    [github.com/catallo/pinedra-gpu](https://github.com/catallo/pinedra-gpu).
  - The Bootlin toolchains are used to build the port on your machine.
- **No warranty:** the software comes as it is, without any warranty. The 1000 and 1200 MHz CPU
  clocks are overclocks: a board that doesn't take one freezes until it's restarted (then set 800 MHz
  in `run.ini`). Use them at your own risk.
