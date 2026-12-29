"""mpbuild command line."""
import argparse
import os
import sys

from . import inputs, steps, toolchain


def _common(p):
    p.add_argument("--rom", required=True, help="your GE (USA) ROM (.z64, .v64 or .n64)")
    p.add_argument("--midas", required=True,
                   help="your Project Midas sources: the %s release zip (commit %s) or a checkout" % (inputs.MIDAS_VERSION, inputs.MIDAS_COMMIT[:7]))
    p.add_argument("--allow-other-midas", action="store_true", help="build other Midas revisions (unsupported)")


def main(argv=None):
    ap = argparse.ArgumentParser(prog="mpbuild", description="Builds the Pinedra (MiSTer) port of Project Midas from your own ROM and Midas sources.")
    sub = ap.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("check", help="check the ROM and the Midas sources only")
    _common(c)
    b = sub.add_parser("build", help="build the port")
    _common(b)
    b.add_argument("--out", help="where the port is laid out (mirrors the SD card's /media/fat)")
    b.add_argument("--work", help="work folder (default: the cache)")
    b.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 4)
    b.add_argument("--target", choices=["arm", "host", "x64"], default="arm",
                   help="arm: the MiSTer (default); host: i686 reference; x64: this machine's SDL2 and OpenGL")
    b.add_argument("--headless", action="store_true", help="no renderer, no sound (timing and determinism runs)")
    b.add_argument("--debug", action="store_true", help="unoptimised build")
    b.add_argument("--deploy", metavar="HOST", help="copy the result to this MiSTer when done")
    g = sub.add_parser("guard", help="check that nothing from the ROM or the Midas sources would be committed")
    g.add_argument("--staged", action="store_true", help="check the files staged for the next commit (the pre-commit hook)")
    g.add_argument("--rom", help="your ROM: (re)build the ROM index from it first")
    g.add_argument("--midas", help="your Midas sources: (re)build the Midas index from them first")
    g.add_argument("--install-hook", action="store_true", help="install the guard as this repository's git pre-commit hook")
    pc = sub.add_parser("patches", help="compile tool/mpbuild/patches.json from a readable edit list kept outside the repository")
    pc.add_argument("--src", default=os.path.join("local", "patches_src.json"), help="the readable edit list (default: local/patches_src.json)")
    pc.add_argument("--midas", required=True, help="your Midas sources (the edits are checked against them)")
    d = sub.add_parser("deploy", help="copy a built port to a MiSTer")
    d.add_argument("--out", help="the folder given to build --out")
    d.add_argument("--host", default=os.environ.get("MISTER_HOST"), help="the MiSTer's address (default: $MISTER_HOST)")
    a = ap.parse_args(argv)

    cache = toolchain.cache_dir()
    out = os.path.abspath(getattr(a, "out", None) or os.path.join(cache, "out"))
    try:
        if a.cmd == "guard":
            from . import guard
            root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
            if a.install_hook:
                print("guard: installed %s" % guard.install_hook(root))
            return 1 if guard.run(root, a.staged, a.rom, a.midas) else 0
        if a.cmd == "patches":
            from . import patchc, patches
            patchc.compile_patches(a.src, a.midas, patches.DATA)
            return 0
        if a.cmd == "deploy":
            from . import deploy
            if not a.host:
                print("mpbuild: deploy needs the MiSTer's address: --host <address>, or set MISTER_HOST")
                return 2
            deploy.deploy(out, a.host)
            return 0
        print("== checking your inputs")
        rom, order = inputs.check_rom(a.rom)
        print("  ROM: GE (USA), %s order, SHA1 %s" % (order, inputs.ROM_SHA1_US))
        mi = inputs.check_midas(a.midas, a.allow_other_midas)
        print("  Midas: %s, tree %s%s" % (mi["kind"], mi["tree"][:16], "" if mi["pinned"] else " (NOT the supported revision)"))
        if a.cmd == "check":
            return 0
        work = os.path.abspath(a.work or os.path.join(cache, "work"))
        os.makedirs(work, exist_ok=True)
        src = steps.prepare(work, a.midas, mi, rom, a.jobs)
        exe = steps.configure_build(work, src, a.target, not a.headless,
                                    "Debug" if a.debug else "Release", a.jobs)
        if a.target == "arm" and not a.headless:
            port = steps.package(out, exe, src, rom)
            print("== done: %s (copy %s and Scripts/ to the SD card's top folder, then run %s from MiSTer's Scripts menu)" % (
                port, steps.PORT_DIR, steps.SETUP_NAME))
            if a.deploy:
                from . import deploy
                deploy.deploy(out, a.deploy)
        else:
            print("== done: %s" % exe)
        return 0
    except (inputs.InputError, RuntimeError, ImportError) as e:
        print("mpbuild: error: %s" % e, file=sys.stderr)
        return 1
