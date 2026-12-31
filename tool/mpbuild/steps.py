"""The build: prepare the work tree, build with CMake, package a standalone Pinedra port.

Everything here runs in the work folder (outside the repository). The repository contributes
only its own files: overlay/ (new sources), cmake/ (the hook and the compiler wrapper) and
patches.json (edits of Midas files that carry no Midas text, see patches.py).
"""
import hashlib
import json
import os
import shutil
import stat
import subprocess
import zipfile

from . import inputs, patches, toolchain

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PORT_NAME = "MidasPinedra"          # MiSTer setname: <= 19 chars, no p_ prefix
PORT_DIR = "midaspinedra"          # folder below /media/fat
SETUP_NAME = "midaspinedra_setup.sh"
SETTINGS_NAME = "midaspinedra_settings.sh"   # the settings menu (tool/mpbuild/settings.sh)
MENU_DIR = "/media/fat/_Pinedra Ports"
SHORTCUT = "GE (Midas)"            # the menu entry's name
# The game's names for the buttons in MiSTer's button dialog (OSD, Define buttons), in MiSTer's
# order A, B, X, Y, L, R, Select, Start, L2, R2, L3, R3: the N64 layout of the "n64" pad profile
# (tool/mpbuild/mister_layouts.txt). "-" leaves a button out of the dialog. The SDK's setup.sh
# writes them into an arcade-kind menu entry (.mra), which is where MiSTer takes button names
# from (SDK docs/08-shipping.md, "The game's names for the buttons"). MiSTer always asks for the
# right stick.
BUTTON_NAMES = ("A", "B", "C-Left", "C-Up", "L", "R", "-", "Start", "Z", "Z", "C-Down", "C-Right")
MISTER_BUTTONS = ("A", "B", "X", "Y", "L", "R", "Select", "Start", "L2", "R2", "L3", "R3")
ARM_FLAGS = "-mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -ffp-contract=off"


def run(cmd, cwd=None, env=None, log=print):
    log("  $ " + " ".join(cmd))
    r = subprocess.run(cmd, cwd=cwd, env=env)
    if r.returncode != 0:
        raise RuntimeError("command failed (%d): %s" % (r.returncode, " ".join(cmd)))


def _host_tools():
    missing = [t for t in ("make", "gcc", "python3", "cmake") if shutil.which(t) is None]
    if missing:
        raise RuntimeError("missing on this machine: " + ", ".join(missing))


def _stamp(path, data=None):
    if data is None:
        try:
            with open(path) as f:
                return f.read()
        except OSError:
            return None
    with open(path, "w") as f:
        f.write(data)


def prepare(work, midas_path, midas_info, rom_z64, jobs, log=print):
    """Unpacks Midas into work/src, extracts the assets from the ROM, lays the overlay over it."""
    _host_tools()
    src = os.path.join(work, "src")
    # the edits are part of the key: a tree patched with another edit set (an older patches.json,
    # changed local extras) cannot take the new one, so it is prepared again from the sources
    edits = hashlib.sha1()
    for p in (patches.DATA, os.path.join(LOCAL_EXTRAS, "patches.json")):
        if os.path.exists(p):
            with open(p, "rb") as f:
                edits.update(f.read())
    key = json.dumps({"tree": midas_info["tree"], "rom": hashlib.sha1(rom_z64).hexdigest(),
                      "edits": edits.hexdigest()})
    if _stamp(os.path.join(work, "src.ok")) != key:
        log("== preparing the Midas tree")
        if os.path.exists(src):
            shutil.rmtree(src)
        if midas_info["kind"] == "zip":
            tmp = os.path.join(work, "unzip")
            shutil.rmtree(tmp, ignore_errors=True)
            with zipfile.ZipFile(midas_path) as z:
                for i in z.infolist():
                    if ".." in i.filename.split("/") or i.filename.startswith("/"):
                        raise RuntimeError("unsafe path in Midas zip: " + i.filename)
                z.extractall(tmp)
                for i in z.infolist():  # keep the executable bits of the scripts
                    mode = (i.external_attr >> 16) & 0o777
                    if mode & 0o111 and not i.is_dir():
                        os.chmod(os.path.join(tmp, i.filename), mode)
            tops = os.listdir(tmp)
            os.replace(os.path.join(tmp, tops[0]) if len(tops) == 1 else tmp, src)
            shutil.rmtree(tmp, ignore_errors=True)
        else:
            shutil.copytree(midas_path, src, ignore=shutil.ignore_patterns(".git"), symlinks=True)
        with open(os.path.join(src, "baserom.u.z64"), "wb") as f:
            f.write(rom_z64)
        log("== extracting assets from your ROM")
        run(["bash", "scripts/extract_baserom.u.sh"], cwd=src, log=log)
        run(["make", "-j%d" % jobs, "convert_props", "convert_chrs", "convert_guns", "combine_images"],
            cwd=src, log=log)
        _stamp(os.path.join(work, "src.ok"), key)
    compat_fixes(src, log)
    overlay(src, log)
    return src


LOCAL_EXTRAS = os.path.join(REPO, "local", "extras")


def compat_fixes(src, log=print):
    """Applies the build's edits of Midas files (patches.json, see patches.py), then the optional
    local extras: plain-text edits in local/extras/patches.json, which live outside the repository
    (the 4-player bot harness and the state hash for determinism runs need them; the port does not)."""
    patches.apply(src, patches.load(), log=log)
    extra = os.path.join(LOCAL_EXTRAS, "patches.json")
    if os.path.exists(extra):
        with open(extra) as f:
            patches.apply_text(src, json.load(f), log=log)


def overlay(src, log=print):
    """Copies the repository's own sources into the tree (new files only, never over Midas's),
    then the optional local extras' sources (local/extras/overlay)."""
    for base in (os.path.join(REPO, "overlay"), os.path.join(LOCAL_EXTRAS, "overlay")):
        if os.path.isdir(base):
            _copy_overlay(base, src)


def _copy_overlay(base, src):
    for root, _, files in os.walk(base):
        for f in files:
            if f.endswith((".pyc",)):
                continue
            rel = os.path.relpath(os.path.join(root, f), base)
            dst = os.path.join(src, rel)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copy2(os.path.join(root, f), dst)


def button_names():
    """The SHORTCUTS names part: twelve names, MiSTer's order (see BUTTON_NAMES)."""
    if len(BUTTON_NAMES) != len(MISTER_BUTTONS):
        raise RuntimeError("BUTTON_NAMES needs %d names" % len(MISTER_BUTTONS))
    for n in BUTTON_NAMES:
        if not n or len(n) > 31 or any(c in n for c in ',"&<>|'):
            raise RuntimeError("button name not allowed by the SDK's setup: %r" % n)
    return ",".join(BUTTON_NAMES)


def core_copy():
    """Where the SDK's setup copies the core for the arcade-kind entry (relative to /media/fat):
    the folder "cores" of the menu folder, under the core's own file name."""
    top = MENU_DIR[len("/media/fat/"):].split("/")[0]
    return "%s/cores/%s.rbf" % (top, PORT_NAME)


def setup_script(sdk_setup):
    """The SDK's standalone/setup.sh with this port's settings: its folder, core, menu folder and
    entry (with the game's button names), plus the preset controller maps."""
    setup = sdk_setup.split("\n")
    repl = {
        "PORT_DIR=": "PORT_DIR=/media/fat/%s" % PORT_DIR,
        "CORE=": 'CORE="%s/core/%s"' % (PORT_DIR, PORT_NAME),
        "MENU_DIR=": 'MENU_DIR="%s"' % MENU_DIR,
        "SHORTCUTS=": 'SHORTCUTS=("%s|%s|%s")' % (SHORTCUT, PORT_NAME, button_names()),
    }
    done = set()
    for i, line in enumerate(setup):
        for k, v in repl.items():
            if line.startswith(k) and k not in done:
                setup[i] = v
                done.add(k)
    if len(done) != len(repl):
        raise RuntimeError("the SDK's setup.sh lacks %s" % ", ".join(sorted(set(repl) - done)))
    at = next(i for i, line in enumerate(setup) if line.startswith('mkdir -p "$MENU_DIR"'))
    setup[at:at] = [
        "# MidasPinedra: preset controller maps for pads that have none yet (a player's own map stays)",
        'if [ -d "$PORT_DIR/inputs" ]; then',
        '    mkdir -p /media/fat/config/inputs',
        '    for m in "$PORT_DIR"/inputs/*.map; do',
        '        [ -f "$m" ] && [ ! -e "/media/fat/config/inputs/${m##*/}" ] && cp "$m" /media/fat/config/inputs/',
        '    done',
        'fi',
    ]
    return "\n".join(setup)


def _write_exec(path, text):
    with open(path, "w") as f:
        f.write(text)
    os.chmod(path, os.stat(path).st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)


def configure_build(work, src, target, video, build_type, jobs, extra_defs=(), log=print):
    """target: 'arm' (MiSTer), 'host' (i686 reference, headless determinism runs) or 'x64' (this
    machine's gcc, SDL2 and OpenGL: the port's renderer on a desktop, for comparisons with stock
    Midas). Returns the built executable."""
    if target == "x64":
        return _configure_build_x64(work, src, video, build_type, jobs, extra_defs, log)
    tcname = "armv7" if target == "arm" else "i686"
    tc = toolchain.ensure(tcname, log)
    sdk = toolchain.ensure("sdk", log)
    cfg = "%s-%s-%s" % (target, "video" if video else "headless", build_type.lower())
    bdir = os.path.join(work, "build-" + cfg)
    os.makedirs(bdir, exist_ok=True)
    prefix = "arm-linux-" if target == "arm" else "i686-linux-"
    # the i686 reference keeps Midas's SSE scalar floats (the wrapper drops them for ARM's sake):
    # x87's 80-bit intermediates part from the ARM build within seconds of a determinism run
    extra = ARM_FLAGS if target == "arm" else "-m32 -msse2 -mfpmath=sse -ffp-contract=off"
    wrapper = open(os.path.join(REPO, "cmake", "mp-cc.in")).read()
    changed = False
    for name, real in (("mp-cc", "gcc"), ("mp-c++", "g++")):
        text = wrapper.replace("@REAL@", os.path.join(tc, "bin", prefix + real)).replace("@EXTRA@", extra)
        path = os.path.join(bdir, name)
        if os.path.exists(path) and open(path).read() != text:
            changed = True
        _write_exec(path, text)
    if changed and os.path.exists(os.path.join(bdir, "build.ninja")):
        # ninja can't see flags the wrapper adds: objects built with the old ones must go
        log("== compiler flags changed: cleaning " + bdir)
        run(["cmake", "--build", bdir, "--target", "clean"], log=log)
    tcfile = os.path.join(bdir, "toolchain.cmake")
    sysroot = os.path.join(tc, ("arm-buildroot-linux-gnueabihf" if target == "arm" else "i686-buildroot-linux-gnu"), "sysroot")
    with open(tcfile, "w") as f:
        f.write("set(CMAKE_SYSTEM_NAME Linux)\n")
        f.write("set(CMAKE_SYSTEM_PROCESSOR %s)\n" % ("arm" if target == "arm" else "i686"))
        f.write("set(CMAKE_C_COMPILER %s/mp-cc)\n" % bdir)
        f.write("set(CMAKE_CXX_COMPILER %s/mp-c++)\n" % bdir)
        f.write("set(CMAKE_OBJCOPY %s)\n" % os.path.join(tc, "bin", prefix + "objcopy"))
        f.write("set(CMAKE_FIND_ROOT_PATH %s %s)\n" % (sysroot, sdk))
        f.write("set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)\n")
    gen = ["-G", "Ninja"] if shutil.which("ninja") else []
    defs = ["-DCMAKE_TOOLCHAIN_FILE=" + tcfile,
            "-DCMAKE_PROJECT_INCLUDE=" + os.path.join(REPO, "cmake", "mp_project_include.cmake"),
            "-DCMAKE_BUILD_TYPE=" + build_type,
            "-DMP_SDK=" + sdk, "-DMP_TARGET=" + target,
            "-DGE_VIDEO=" + ("ON" if video else "OFF"),
            "-DGE_HEADLESS=" + ("OFF" if video else "ON")] + list(extra_defs)
    log("== configuring %s" % cfg)
    run(["cmake"] + gen + ["-S", src, "-B", bdir] + defs, log=log)
    log("== building %s" % cfg)
    run(["cmake", "--build", bdir, "-j%d" % jobs], log=log)
    return os.path.join(bdir, "ProjectMidas")


# GCC 14 and later make these errors; Midas's decompiled C still has them (its own x64 builds
# use older compilers). The ARM and i686 toolchains are GCC 10, where they are warnings.
X64_C_FLAGS = "-Wno-error=int-conversion -Wno-error=incompatible-pointer-types -Wno-error=implicit-function-declaration"


def _configure_build_x64(work, src, video, build_type, jobs, extra_defs, log):
    for tool in ("gcc", "g++"):
        if shutil.which(tool) is None:
            raise RuntimeError("the x64 target needs %s on this machine" % tool)
    cfg = "x64-%s-%s" % ("video" if video else "headless", build_type.lower())
    bdir = os.path.join(work, "build-" + cfg)
    os.makedirs(bdir, exist_ok=True)
    wrapper = open(os.path.join(REPO, "cmake", "mp-cc.in")).read()
    changed = False
    for name, real, extra in (("mp-cc", "gcc", "-ffp-contract=off " + X64_C_FLAGS),
                              ("mp-c++", "g++", "-ffp-contract=off")):
        text = wrapper.replace("@REAL@", shutil.which(real)).replace("@EXTRA@", extra)
        path = os.path.join(bdir, name)
        if os.path.exists(path) and open(path).read() != text:
            changed = True
        _write_exec(path, text)
    if changed and os.path.exists(os.path.join(bdir, "build.ninja")):
        log("== compiler flags changed: cleaning " + bdir)
        run(["cmake", "--build", bdir, "--target", "clean"], log=log)
    gen = ["-G", "Ninja"] if shutil.which("ninja") else []
    defs = ["-DCMAKE_C_COMPILER=" + os.path.join(bdir, "mp-cc"),
            "-DCMAKE_CXX_COMPILER=" + os.path.join(bdir, "mp-c++"),
            "-DCMAKE_PROJECT_INCLUDE=" + os.path.join(REPO, "cmake", "mp_project_include.cmake"),
            "-DCMAKE_BUILD_TYPE=" + build_type, "-DMP_TARGET=x64",
            "-DGE_VIDEO=" + ("ON" if video else "OFF"),
            "-DGE_HEADLESS=" + ("OFF" if video else "ON")] + list(extra_defs)
    log("== configuring %s" % cfg)
    run(["cmake"] + gen + ["-S", src, "-B", bdir] + defs, log=log)
    log("== building %s" % cfg)
    run(["cmake", "--build", bdir, "-j%d" % jobs], log=log)
    return os.path.join(bdir, "ProjectMidas")


def _add_mister_layouts(path):
    """Puts tool/mpbuild/mister_layouts.txt above the first layout line of Midas's
    gamecontrollerdefault.txt: the game seeds a new pad with the first layout that matches."""
    ours = open(os.path.join(REPO, "tool", "mpbuild", "mister_layouts.txt")).read()
    if not os.path.exists(path):
        open(path, "w").write(ours)
        return
    lines = open(path).read().split("\n")
    at = next((i for i, l in enumerate(lines) if l.strip() and not l.lstrip().startswith("#")), len(lines))
    open(path, "w").write("\n".join(lines[:at] + ours.rstrip("\n").split("\n") + [""] + lines[at:]))


def package(out, exe, src, rom_z64, log=print):
    """Lays out the standalone port as it goes onto the card (out/ mirrors /media/fat)."""
    sdk = toolchain.ensure("sdk", log)
    port = os.path.join(out, PORT_DIR)
    log("== packaging into %s" % out)
    if os.path.exists(port):
        shutil.rmtree(port)
    for d in ("core", "lib", "Data"):
        os.makedirs(os.path.join(port, d), exist_ok=True)
    os.makedirs(os.path.join(out, "Scripts"), exist_ok=True)
    shutil.copy2(os.path.join(sdk, "core", "Pinedra SDK.rbf"), os.path.join(port, "core", PORT_NAME + ".rbf"))
    libdir = os.path.join(sdk, "lib")
    for f in sorted(os.listdir(libdir)):
        p = os.path.join(libdir, f)
        if os.path.isfile(p) and not os.path.islink(p) and (".so." in f or f == "segv_report.so"):
            shutil.copy2(p, os.path.join(port, "lib", f))
    shutil.copy2(exe, os.path.join(port, "ProjectMidas"))
    for f in ("gamecontrollerdb.txt", "gamecontrollerdefault.txt", "midas_ini_help.txt"):
        p = os.path.join(src, "tools", f)
        if os.path.exists(p):
            shutil.copy2(p, os.path.join(port, f))
    # what Midas 1.1.0 ships beside the game as well: the base shader list (Data/) and the function
    # map its crash reports name stack frames from
    p = os.path.join(src, "tools", "shaders_base.txt")
    if os.path.exists(p):
        shutil.copy2(p, os.path.join(port, "Data", "shaders_base.txt"))
    p = os.path.join(os.path.dirname(exe), "ProjectMidas.syms")
    if os.path.exists(p):
        shutil.copy2(p, os.path.join(port, "ProjectMidas.syms"))
    _add_mister_layouts(os.path.join(port, "gamecontrollerdefault.txt"))
    # preset MiSTer controller maps (see tool/mpbuild/inputs/README.md): installed for pads with none
    maps = os.path.join(REPO, "tool", "mpbuild", "inputs")
    if os.path.isdir(maps):
        os.makedirs(os.path.join(port, "inputs"), exist_ok=True)
        for f in sorted(os.listdir(maps)):
            if f.endswith(".map.hex"):   # kept as text: the repository guard refuses binary files
                text = "".join(l for l in open(os.path.join(maps, f)).read().split("\n") if not l.startswith("#"))
                with open(os.path.join(port, "inputs", f[:-len(".hex")]), "wb") as fh:
                    fh.write(bytes.fromhex(text))
    with open(os.path.join(port, "Data", "baserom.u.z64"), "wb") as f:
        f.write(rom_z64)
    pk = os.path.join(REPO, "package")
    for f in os.listdir(pk):
        shutil.copy2(os.path.join(pk, f), os.path.join(port, f))
    shutil.copy2(os.path.join(sdk, "standalone", "launcher.sh"), os.path.join(port, "launcher.sh"))
    with open(os.path.join(port, "launcher.txt"), "w") as f:
        f.write("%s|run.sh\n" % PORT_NAME)
    setup = setup_script(open(os.path.join(sdk, "standalone", "setup.sh")).read())
    _write_exec(os.path.join(out, "Scripts", SETUP_NAME), setup)
    settings = open(os.path.join(REPO, "tool", "mpbuild", "settings.sh")).read().split("\n")
    settings = ["PORT_DIR=/media/fat/%s" % PORT_DIR if l.startswith("PORT_DIR=") else l for l in settings]
    _write_exec(os.path.join(out, "Scripts", SETTINGS_NAME), "\n".join(settings))
    for f in ("run.sh", "launcher.sh", "ProjectMidas"):
        os.chmod(os.path.join(port, f), 0o755)
    return port
