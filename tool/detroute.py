#!/usr/bin/env python3
"""Writes a synthetic player-1 input recording for determinism runs (GE_INPUTPLAY): our own
script of pad states, nothing recorded from the game. Usage: detroute.py OUT [--ticks N]

The route: the intro skipped with Start, then walking, turning, strafing (C-left / C-right),
aiming (R), firing (Z), reloading (B) and looking up and down, in a fixed pattern of segments.
"""
import argparse

A, B, Z, START = 0x8000, 0x4000, 0x2000, 0x1000
R = 0x0010
CU, CD, CL, CR = 0x0008, 0x0004, 0x0002, 0x0001

SEGMENTS = [  # (ticks, buttons, stick x, stick y)
    (90, 0, 0, 0),
    (4, START, 0, 0),
    (120, 0, 0, 0),
    (120, 0, 0, 70),          # walk forward
    (40, 0, 60, 40),          # forward, turning right
    (60, Z, 0, 0),            # fire
    (20, B, 0, 0),            # reload
    (80, CL, 0, 50),          # strafe left while walking
    (80, CR, -40, 30),        # strafe right, turning left
    (30, R, 0, 0),            # aim
    (60, R | Z, 20, 10),      # aimed fire, drifting
    (40, CU, 0, 0),           # look up
    (40, CD, 0, 0),           # look down
    (100, 0, -70, 70),        # run a left circle
    (60, Z, 0, -60),          # backpedal firing
    (20, B, 0, 0),
]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--ticks", type=int, default=3600)
    a = ap.parse_args()
    lines = []
    t = 0
    while t < a.ticks:
        for n, btn, sx, sy in SEGMENTS:
            for _ in range(n):
                if t >= a.ticks:
                    break
                lines.append("P %u %x %x %x" % (t, btn, sx & 0xFF, sy & 0xFF))
                t += 1
    with open(a.out, "w") as f:
        f.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
