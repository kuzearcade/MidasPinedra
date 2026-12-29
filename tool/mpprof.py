#!/usr/bin/env python3
"""Name the functions in an MP_PROF sample file (see overlay/port/src/mp_simprof.c).

    mpprof.py samples.txt --elf build-arm-video-release/ProjectMidas [--addr2line PATH] [--top 40]
              [--match dxlu]

Each sample is the main thread's pc and lr. Samples inside the game binary are named with
addr2line -f -i (innermost inlined function, and the outermost real function that holds it);
samples in a shared library are named by library and charged to the function the lr points into.
Prints the self share of the innermost and of the outermost functions, the library shares and,
with --match, every innermost function whose name contains the given text.
Original code, MIT licensed.
"""
import argparse
import collections
import subprocess
import sys


def load_maps(path):
    maps = []
    try:
        for line in open(path, errors="replace"):
            parts = line.split()
            if len(parts) < 6 or "x" not in parts[1]:
                continue
            lo, hi = (int(x, 16) for x in parts[0].split("-"))
            maps.append((lo, hi, parts[5].rsplit("/", 1)[-1]))
    except OSError:
        pass
    return maps


def lib_of(maps, addr):
    for lo, hi, name in maps:
        if lo <= addr < hi:
            return name
    return "?"


def symbolize(addrs, elf, a2l):
    """addr -> (innermost function, outermost function, file:line of innermost)"""
    out = {}
    addrs = sorted(addrs)
    for k in range(0, len(addrs), 4000):
        chunk = addrs[k:k + 4000]
        res = subprocess.run([a2l, "-a", "-f", "-i", "-C", "-e", elf], input="\n".join("%x" % x for x in chunk) + "\n",
                             capture_output=True, text=True, check=True).stdout.splitlines()
        cur, frames, i = None, [], 0
        while i <= len(res):
            line = res[i] if i < len(res) else None
            if line is None or (line.startswith("0x") and (i + 1 >= len(res) or not res[i + 1].startswith("0x"))):
                if cur is not None:
                    if not frames:
                        frames = [("??", "??")]
                    out[cur] = (frames[0][0], frames[-1][0], frames[0][1])
                if line is None:
                    break
                cur, frames = int(line, 16), []
                i += 1
                continue
            frames.append((line, res[i + 1].rsplit("/", 1)[-1] if i + 1 < len(res) else "??"))
            i += 2
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("samples")
    ap.add_argument("--elf", required=True)
    ap.add_argument("--addr2line", default="addr2line")
    ap.add_argument("--maps", help="default: <samples>.maps")
    ap.add_argument("--top", type=int, default=40)
    ap.add_argument("--match", action="append", default=[])
    ap.add_argument("--within", action="append", default=[],
                    help="break the samples whose outermost function contains this text down by innermost function and line")
    a = ap.parse_args()

    samples = []
    for line in open(a.samples):
        p = line.split()
        if len(p) >= 2:
            samples.append((int(p[0], 16), int(p[1], 16)))
    if not samples:
        print("no samples")
        return 1
    maps = load_maps(a.maps or a.samples + ".maps")
    exe = None
    for lo, hi, name in maps:
        if name == a.elf.rsplit("/", 1)[-1]:
            exe = (lo, hi) if exe is None else (min(exe[0], lo), max(exe[1], hi))

    def in_exe(x):
        return exe is None and x < 0x10000000 or exe is not None and exe[0] <= x < exe[1]

    need = set()
    for pc, lr in samples:
        if in_exe(pc):
            need.add(pc)
        elif in_exe(lr & ~1):
            need.add(lr & ~1)
    names = symbolize(need, a.elf, a.addr2line)

    n = len(samples)
    inner, outer, libs, callers, lines = (collections.Counter() for _ in range(5))
    within = {w: collections.Counter() for w in a.within}
    for pc, lr in samples:
        if in_exe(pc):
            fi, fo, loc = names[pc]
            inner[fi] += 1
            outer[fo] += 1
            lines[(fi, loc)] += 1
            for w in within:
                if w in fo:
                    within[w][(fi, loc)] += 1
        else:
            lib = lib_of(maps, pc)
            libs[lib] += 1
            if in_exe(lr & ~1):
                fi, fo, _ = names[lr & ~1]
                callers[(lib, fi)] += 1
                for w in within:
                    if w in fo:
                        within[w][("[%s]" % lib, "")] += 1
                inner["[%s] from %s" % (lib, fi)] += 1
                outer[fo] += 1
            else:
                inner["[%s]" % lib] += 1
                outer["[%s]" % lib] += 1

    def show(title, c, top):
        print("\n%s (%d samples)" % (title, n))
        for k, v in c.most_common(top):
            print("  %5.1f%%  %6d  %s" % (100.0 * v / n, v, k if isinstance(k, str) else "%s  %s" % k))

    show("innermost function (self, inlined helpers split out)", inner, a.top)
    show("outermost function (inlined helpers folded in)", outer, a.top)
    show("shared libraries", libs, 12)
    for m in a.match:
        sub = collections.Counter({k: v for k, v in lines.items() if m in k[0]})
        tot = sum(v for k, v in inner.items() if m in k)
        print("\n'%s': %.1f%% of samples" % (m, 100.0 * tot / n))
        for k, v in sub.most_common(a.top):
            print("  %5.1f%%  %6d  %s  %s" % (100.0 * v / n, v, k[0], k[1]))
    for w, c in within.items():
        print("\nwithin '%s': %.1f%% of samples" % (w, 100.0 * sum(c.values()) / n))
        byfn = collections.Counter()
        for (fi, _), v in c.items():
            byfn[fi] += v
        for k, v in byfn.most_common(a.top):
            print("  %5.1f%%  %6d  %s" % (100.0 * v / n, v, k))
        print("  by line:")
        for k, v in c.most_common(a.top):
            print("  %5.1f%%  %6d  %s  %s" % (100.0 * v / n, v, k[0], k[1]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
