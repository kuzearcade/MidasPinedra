"""tool/mpbench.py: tick-paired comparison of two MP_BENCH frame logs."""
import io
import os
import sys
import tempfile
import unittest
from contextlib import redirect_stdout

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "tool"))
import mpbench  # noqa: E402


def write_log(path, cpu_of_tick, draws=100):
    with open(path, "w") as f:
        total = 0
        for t in range(0, 2000):
            total += draws
            f.write("%d %d %d %d\n" % (t, cpu_of_tick(t) + 500, cpu_of_tick(t), total))


class MpBenchTest(unittest.TestCase):
    def run_tool(self, *args):
        out = io.StringIO()
        with redirect_stdout(out):
            code = mpbench.main(list(args))
        return code, out.getvalue()

    def test_paired_difference(self):
        with tempfile.TemporaryDirectory() as d:
            a, b = os.path.join(d, "a.txt"), os.path.join(d, "b.txt")
            write_log(a, lambda t: 15000 + (t * 7919) % 3000)
            write_log(b, lambda t: 14000 + (t * 7919) % 3000)
            code, out = self.run_tool(a, b)
            self.assertEqual(code, 0)
            self.assertIn("main-thread CPU time", out)
            self.assertIn("same draw count on 1151 of 1151 ticks", out)
            self.assertIn("-1000 us per frame", out)

    def test_draw_count_mismatch_is_reported(self):
        with tempfile.TemporaryDirectory() as d:
            a, b = os.path.join(d, "a.txt"), os.path.join(d, "b.txt")
            write_log(a, lambda t: 15000, draws=100)
            write_log(b, lambda t: 15000, draws=90)
            _, out = self.run_tool(a, b)
            self.assertIn("did not do the same work", out)

    def test_state_hash_mismatch_voids(self):
        with tempfile.TemporaryDirectory() as d:
            a, b = os.path.join(d, "a.txt"), os.path.join(d, "b.txt")
            write_log(a, lambda t: 15000)
            write_log(b, lambda t: 15000)
            la, lb = os.path.join(d, "a.log"), os.path.join(d, "b.log")
            with open(la, "w") as f:
                f.write("ge: statehash tick 60 hash 00000000000000aa pos 0 0 0 facing 0\n")
            with open(lb, "w") as f:
                f.write("ge: statehash tick 60 hash 00000000000000bb pos 0 0 0 facing 0\n")
            code, out = self.run_tool(a, b, "--logs", la, lb)
            self.assertEqual(code, 2)
            self.assertIn("comparison void", out)


if __name__ == "__main__":
    unittest.main()
