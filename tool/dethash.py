#!/usr/bin/env python3
"""Compares the statehash lines (GE_STATEHASH) of two runs: dethash.py LOG_A LOG_B
Prints the first tick window where they differ (or that they agree), and exits 1 on a difference."""
import re
import sys

LINE = re.compile(r"ge: statehash tick (\d+) hash ([0-9a-f]+) pos (\S+) (\S+) (\S+) facing (\S+)")


def read(path):
    out = []
    with open(path, errors="replace") as f:
        for l in f:
            m = LINE.search(l)
            if m:
                out.append((int(m.group(1)), m.group(2), m.groups()[2:]))
    return out


def main():
    a, b = read(sys.argv[1]), read(sys.argv[2])
    n = min(len(a), len(b))
    if n == 0:
        print("dethash: no statehash lines in %s" % (sys.argv[1] if not a else sys.argv[2]))
        return 2
    for i in range(n):
        if a[i][:2] != b[i][:2]:
            prev = a[i - 1][0] if i else 0
            print("dethash: the runs part between tick %d and %d" % (prev, a[i][0]))
            print("  A: tick %d hash %s pos %s" % (a[i][0], a[i][1], " ".join(a[i][2])))
            print("  B: tick %d hash %s pos %s" % (b[i][0], b[i][1], " ".join(b[i][2])))
            return 1
    print("dethash: %d windows agree, through tick %d%s" % (n, a[n - 1][0],
          "" if len(a) == len(b) else " (one run has %d more)" % abs(len(a) - len(b))))
    return 0


if __name__ == "__main__":
    sys.exit(main())
