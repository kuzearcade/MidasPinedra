"""Third-party build tools: fetched once into the cache, each pinned by its SHA256.

Nothing here comes from the game or from Project Midas: a GCC toolchain for the MiSTer's ARM
(Bootlin bleeding-edge 2020.08: GCC 10.2, which Midas's C++20 needs, and glibc 2.31 like the MiSTer's Linux), an i686 one for the PC-side reference runs, and
the Pinedra SDK (core, driver, SDL2 runtime) the port ships with.
"""
import hashlib
import os
import shutil
import sys
import tarfile
import urllib.request

BOOTLIN = "https://toolchains.bootlin.com/downloads/releases/toolchains"
TOOLS = {
    "armv7": {
        "url": BOOTLIN + "/armv7-eabihf/tarballs/armv7-eabihf--glibc--bleeding-edge-2020.08-1.tar.bz2",
        "sha256": "9f5c703cea20834276e1a81e2e54483d0f4fe0e57063ba4d058338ef9c858eb2",
        "dir": "armv7-eabihf--glibc--bleeding-edge-2020.08-1",
    },
    "i686": {
        "url": BOOTLIN + "/x86-i686/tarballs/x86-i686--glibc--bleeding-edge-2020.08-1.tar.bz2",
        "sha256": "9e8c83479dc91e516ee66fe21ff8693afa380cfdb3192c5c1351430a035ab92a",
        "dir": "x86-i686--glibc--bleeding-edge-2020.08-1",
    },
    "sdk": {
        "url": "https://github.com/catallo/pinedra-gpu/releases/download/driver-v0.5.83/pinedra-sdk-0.5.83.tar.gz",
        "sha256": "f37753026ac2592432eeea56f752f6b5e0760d560e8cd40e52c2e4de7b269b8d",
        "dir": "pinedra-sdk-0.5.83",
    },
}


def cache_dir():
    base = os.environ.get("MP_CACHE") or os.path.join(
        os.environ.get("XDG_CACHE_HOME") or os.path.expanduser("~/.cache"), "midas-pinedra")
    os.makedirs(base, exist_ok=True)
    return base


def _sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _download(url, dest, log):
    log("  downloading %s" % url)
    tmp = dest + ".part"
    with urllib.request.urlopen(url) as r, open(tmp, "wb") as f:
        shutil.copyfileobj(r, f)
    os.replace(tmp, dest)


def _safe_extract(tar, dest):
    root = os.path.realpath(dest)
    for m in tar.getmembers():
        target = os.path.realpath(os.path.join(dest, m.name))
        if not (target == root or target.startswith(root + os.sep)):
            raise RuntimeError("unsafe path in archive: %s" % m.name)
    tar.extractall(dest)


def ensure(name, log=print):
    """Returns the folder of tool NAME, fetching and checking it first if needed."""
    t = TOOLS[name]
    base = cache_dir()
    sub = "sdk" if name == "sdk" else "tc"
    dest = os.path.join(base, sub, t["dir"])
    stamp = dest + ".ok"
    if os.path.isdir(dest) and os.path.exists(stamp):
        return dest
    dl = os.path.join(base, "dl")
    os.makedirs(dl, exist_ok=True)
    arc = os.path.join(dl, os.path.basename(t["url"]))
    if not os.path.exists(arc) or _sha256(arc) != t["sha256"]:
        _download(t["url"], arc, log)
    got = _sha256(arc)
    if got != t["sha256"]:
        raise RuntimeError("%s: checksum mismatch (%s, expected %s)" % (arc, got, t["sha256"]))
    log("  unpacking %s" % os.path.basename(arc))
    os.makedirs(os.path.join(base, sub), exist_ok=True)
    with tarfile.open(arc) as tar:
        _safe_extract(tar, os.path.join(base, sub))
    open(stamp, "w").close()
    return dest


def arm_gcc(tc):
    return os.path.join(tc, "bin", "arm-linux-gcc")
