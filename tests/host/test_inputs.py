"""Host tests of the input checks (tool/mpbuild/inputs.py) on synthetic files: nothing here comes
from a ROM or from the Midas sources."""
import hashlib
import os
import sys
import tempfile
import unittest
import zipfile

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "tool"))
from mpbuild import inputs  # noqa: E402

Z64 = b"\x80\x37\x12\x40" + bytes(range(4, 64))


def to_v64(b):
    o = bytearray(b)
    o[0::2], o[1::2] = b[1::2], b[0::2]
    return bytes(o)


def to_n64(b):
    o = bytearray(b)
    o[0::4], o[1::4], o[2::4], o[3::4] = b[3::4], b[2::4], b[1::4], b[0::4]
    return bytes(o)


class RomOrder(unittest.TestCase):
    def test_every_order_normalises_to_z64(self):
        for data, order in ((Z64, "z64"), (to_v64(Z64), "v64"), (to_n64(Z64), "n64")):
            z, got = inputs.normalise_rom(data)
            self.assertEqual(got, order)
            self.assertEqual(z, Z64)

    def test_not_a_rom(self):
        with self.assertRaises(inputs.InputError):
            inputs.normalise_rom(b"PK\x03\x04" + bytes(60))


class RomFile(unittest.TestCase):
    def write(self, data):
        f = tempfile.NamedTemporaryFile(delete=False, suffix=".z64")
        f.write(data)
        f.close()
        self.addCleanup(os.unlink, f.name)
        return f.name

    def test_missing(self):
        with self.assertRaises(inputs.InputError):
            inputs.check_rom("/nonexistent/rom.z64")

    def test_wrong_size(self):
        with self.assertRaisesRegex(inputs.InputError, "bytes"):
            inputs.check_rom(self.write(Z64))

    def test_wrong_game(self):
        data = Z64 + bytes(inputs.ROM_SIZE - len(Z64))
        with self.assertRaisesRegex(inputs.InputError, "not GE"):
            inputs.check_rom(self.write(data))
        with self.assertRaisesRegex(inputs.InputError, "not GE"):
            inputs.check_rom(self.write(to_v64(data)))


class MidasTree(unittest.TestCase):
    FILES = {"a.txt": b"one\n", "dir/b.c": b"int b;\n", "dir/sub/c.h": b"#define C 1\n"}

    def test_zip_and_dir_agree_and_differ_from_pinned(self):
        with tempfile.TemporaryDirectory() as d:
            top = os.path.join(d, "tree")
            for rel, data in self.FILES.items():
                p = os.path.join(top, rel)
                os.makedirs(os.path.dirname(p), exist_ok=True)
                with open(p, "wb") as f:
                    f.write(data)
            zp = os.path.join(d, "t.zip")
            with zipfile.ZipFile(zp, "w") as z:
                for rel, data in self.FILES.items():
                    z.writestr("Project-Midas-main/" + rel, data)
            self.assertEqual(inputs.tree_hash_zip(zp), inputs.tree_hash_dir(top))
            expect = hashlib.sha256("".join("%s  %s\n" % (hashlib.sha256(v).hexdigest(), k)
                                            for k, v in sorted(self.FILES.items())).encode()).hexdigest()
            self.assertEqual(inputs.tree_hash_dir(top), expect)
            with self.assertRaisesRegex(inputs.InputError, "not the revision"):
                inputs.check_midas(zp)
            self.assertFalse(inputs.check_midas(zp, allow_other=True)["pinned"])


if __name__ == "__main__":
    unittest.main()
