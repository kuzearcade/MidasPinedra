#!/usr/bin/env python3
"""Compares two MP_BENCH frame logs tick by tick (original code, MIT licensed).

A run with GE_SEED=<n> GE_FIXEDTICK=1 renders the same frames every time, so two builds (or one
build with a setting on and off) can be compared on the same ticks: the paired difference has far
less noise than two means. Each log holds "tick us" lines (overlay port/src/mp_simprof.c); the
spans of one tick are summed. The comparison uses the main thread's CPU time (the third column),
which leaves out waits on the GPU driver and the display: the wall time of a frame also holds a
wait whose length depends on where the frame fell against the display refresh, and that varies from
run to run by several ms. --wall compares the wall times instead.

    tool/mpbench.py base.txt new.txt [--skip 600] [--logs base.log new.log]

--skip drops the first ticks (level load, first texture uploads); --until ends the window (on armed
stage 38 with GE_SEED=1234 the renderer's work stays identical until about tick 1800). Run the game
with address randomisation off (setarch linux32 -R): with it on, the renderer's pointer-keyed caches
collide differently every run and its work differs from tick 150 on. --logs also compares the
GE_STATEHASH lines of the two runs' logs: if those differ, the runs did not play the same match and
the comparison is void. Ticks over 100 ms (loading) are left out of both runs.
"""
import argparse
import math
import re
import sys


def load(path, col):
    t = {}
    with open(path) as f:
        for line in f:
            p = line.split()
            if len(p) > col:
                k = int(p[0])
                t[k] = t.get(k, 0) + int(p[col])
    return t


def draws(path):
    rows = [l.split() for l in open(path)]
    rows = [(int(r[0]), int(r[3])) for r in rows if len(r) >= 4]
    out = {}
    for (_, prev), (k, cur) in zip(rows, rows[1:]):
        out[k] = out.get(k, 0) + ((cur - prev) & 0xFFFFFFFF)
    return out


def pct(v, q):
    s = sorted(v)
    return s[min(len(s) - 1, int(q * len(s)))]


def hashes(path):
    return [l.split("statehash", 1)[1].split()[:4] for l in open(path, errors="replace") if "statehash tick" in l]  # tick T hash H


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("base")
    ap.add_argument("new")
    ap.add_argument("--skip", type=int, default=600)
    ap.add_argument("--until", type=int, default=1750, help="last tick compared (0: all)")
    ap.add_argument("--logs", nargs=2)
    ap.add_argument("--wall", action="store_true", help="compare wall time, not main-thread CPU time")
    a = ap.parse_args(argv)
    ok = True
    if a.logs:
        ha, hb = hashes(a.logs[0]), hashes(a.logs[1])
        n = min(len(ha), len(hb))
        bad = next((i for i in range(n) if ha[i] != hb[i]), None)
        if n == 0:
            print("state hash: no statehash lines (run with GE_STATEHASH=60)")
        elif bad is None:
            print("state hash: the runs match at all %d checkpoints" % n)
        else:
            ok = False
            print("state hash: the runs part at %s (checkpoint %d of %d): comparison void" % (" ".join(ha[bad][:2]), bad + 1, n))
    col = 1 if a.wall else 2
    A, B = load(a.base, col), load(a.new, col)
    if not A or not B:
        print("no CPU-time column in a log (an older build): use --wall")
        return 1
    print("comparing %s per frame" % ("wall time" if a.wall else "main-thread CPU time"))
    ticks = sorted(k for k in A if k in B and k >= a.skip and (a.until == 0 or k <= a.until)
                   and A[k] < 100000 and B[k] < 100000)
    if len(open(a.base).readline().split()) >= 4:
        da, db = draws(a.base), draws(a.new)
        same = sum(1 for k in ticks if da.get(k) == db.get(k))
        print("same draw count on %d of %d ticks%s" % (same, len(ticks), "" if same == len(ticks) else
              " (the renderer did not do the same work on every tick: see --until)"))
    if len(ticks) < 30:
        print("only %d common ticks" % len(ticks))
        return 1
    va = [A[k] for k in ticks]
    vb = [B[k] for k in ticks]
    d = [y - x for x, y in zip(va, vb)]
    n = len(d)
    md = sum(d) / n
    sd = math.sqrt(sum((x - md) ** 2 for x in d) / (n - 1))
    ci = 1.96 * sd / math.sqrt(n)
    for name, v in (("base", va), ("new ", vb)):
        print("%s  mean %6.0f us  p50 %6d  p95 %6d  p99 %6d  over 16.6 ms %5.1f%%" % (
            name, sum(v) / n, pct(v, .5), pct(v, .95), pct(v, .99), 100.0 * sum(1 for x in v if x > 16600) / n))
    print("new - base: %+.0f us per frame (95%% interval %+.0f .. %+.0f) over %d ticks" % (md, md - ci, md + ci, n))
    return 0 if ok else 2


if __name__ == "__main__":
    sys.exit(main())
