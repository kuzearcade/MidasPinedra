"""The combiner mapping test (tests/cc/cc_test.cpp, our own code) built with the host C++
compiler and run. Skipped where there is no c++."""
import os
import shutil
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", ".."))


@unittest.skipUnless(shutil.which("c++"), "no host C++ compiler")
class Combiner(unittest.TestCase):
    def test_cc_mapping(self):
        with tempfile.TemporaryDirectory() as d:
            exe = os.path.join(d, "cc_test")
            subprocess.run(["c++", "-std=c++20", "-O1", "-I", os.path.join(REPO, "overlay", "port", "pinedra"),
                            os.path.join(REPO, "tests", "cc", "cc_test.cpp"),
                            os.path.join(REPO, "overlay", "port", "pinedra", "gfx_pinedra_cc.cpp"), "-o", exe],
                           check=True)
            r = subprocess.run([exe], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300)
            self.assertEqual(r.returncode, 0, r.stdout.decode(errors="replace")[-2000:])


if __name__ == "__main__":
    unittest.main()
