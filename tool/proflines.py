#!/usr/bin/env python3
"""PND_PROF samples of one binary, by source line (addr2line): proflines.py PROF BINARY [-n N] [--func SUBSTR].
A development helper for MidasPinedra's performance work; reads the files PND_PROF writes."""
import argparse, collections, struct, subprocess, os

ap = argparse.ArgumentParser()
ap.add_argument("prof"); ap.add_argument("binary")
ap.add_argument("-n", type=int, default=40)
ap.add_argument("--addr2line", default="addr2line")
a = ap.parse_args()
base = None
for line in open(a.prof + ".maps"):
    p = line.split()
    if len(p) >= 6 and "x" in p[1] and os.path.basename(" ".join(p[5:])) == os.path.basename(a.binary):
        lo = int(p[0].split("-")[0], 16); off = int(p[2], 16)
        if base is None or off == 0: base = (lo, off)
data = open(a.prof, "rb").read()
cnt = collections.Counter(); tot = 0
for i in range(0, len(data) - 11, 12):
    tid, pc, lr = struct.unpack_from("<III", data, i)
    if tid >= 0xFFFFFFFE: continue
    tot += 1
    cnt[pc] += 1
# non-PIE executable: addresses are link addresses already
pcs = [pc for pc in cnt]
out = subprocess.run([a.addr2line, "-e", a.binary, "-f", "-C", "-i"] + ["0x%x" % pc for pc in pcs], capture_output=True, text=True).stdout
# with -i, inline frames add lines; take the first (innermost) file:line per address via -i off
out = subprocess.run([a.addr2line, "-e", a.binary, "-f", "-C"] + ["0x%x" % pc for pc in pcs], capture_output=True, text=True).stdout.split("\n")
byline = collections.Counter()
for k, pc in enumerate(pcs):
    fn, fl = out[2 * k], out[2 * k + 1]
    if fl.startswith("??"): continue
    byline[(fn[:40], fl.split("/")[-1])] += cnt[pc]
for (fn, fl), c in byline.most_common(a.n):
    print("%5.2f%%  %-40s %s" % (100.0 * c / tot, fn, fl))
