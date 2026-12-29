"""tool/mpprof.py: naming MP_PROF samples (addr2line output parsing, library attribution)."""
import io
import os
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from unittest import mock

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "tool"))
import mpprof  # noqa: E402

# addr2line -a -f -i output for 0x1000 (helper inlined into outer), 0x2000 (unknown), 0x3000 (plain)
A2L = "\n".join([
    "0x00001000", "helper", "/src/a.cpp:10", "outer", "/src/a.cpp:99",
    "0x00002000", "??", "??:0",
    "0x00003000", "plain", "/src/b.cpp:5",
]) + "\n"


class MpProfTest(unittest.TestCase):
    def test_symbolize_inline_chain_and_unknown(self):
        with mock.patch.object(subprocess, "run", return_value=mock.Mock(stdout=A2L)):
            names = mpprof.symbolize({0x1000, 0x2000, 0x3000}, "elf", "addr2line")
        self.assertEqual(names[0x1000], ("helper", "outer", "a.cpp:10"))
        self.assertEqual(names[0x2000][0], "??")
        self.assertEqual(names[0x3000], ("plain", "plain", "b.cpp:5"))

    def test_library_samples_charged_to_caller(self):
        with tempfile.TemporaryDirectory() as d:
            s = os.path.join(d, "p.txt")
            with open(s, "w") as f:
                f.write("00001000 00003000\n00001000 00003000\n40000010 00003004\n")
            with open(s + ".maps", "w") as f:
                f.write("00000000-00010000 r-xp 0 0:0 0 /x/ProjectMidas\n")
                f.write("40000000-40100000 r-xp 0 0:0 0 /lib/libc-2.31.so\n")
            a2l = A2L.replace("0x00003000", "0x00003004")
            out = io.StringIO()
            with mock.patch.object(subprocess, "run", return_value=mock.Mock(stdout=a2l)), \
                    mock.patch.object(sys, "argv", ["mpprof", s, "--elf", "/x/ProjectMidas"]), redirect_stdout(out):
                code = mpprof.main()
            self.assertEqual(code, 0)
            text = out.getvalue()
            self.assertIn("helper", text)
            self.assertIn("outer", text)
            self.assertIn("[libc-2.31.so] from plain", text)
            self.assertIn("libc-2.31.so", text.split("shared libraries")[1])


if __name__ == "__main__":
    unittest.main()
