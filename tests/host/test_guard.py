"""Host tests of the clean-room guard (tool/mpbuild/guard.py), on synthetic data only: random
bytes stand in for the ROM and made-up lines for the Midas sources, so nothing here comes from
either."""
import hashlib
import os
import random
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "tool"))
from mpbuild import guard  # noqa: E402


def fake_rom(n=1 << 16, seed=7):
    r = random.Random(seed)
    return bytes(r.getrandbits(8) for _ in range(n))


def rom_keys(z64):
    v64 = bytearray(z64)
    v64[0::2], v64[1::2] = z64[1::2], z64[0::2]
    keys = set()
    for data in (z64, bytes(v64)):
        for off in range(0, len(data) - guard.WINDOW + 1, guard.STEP):
            w = data[off:off + guard.WINDOW]
            if guard._informative(w):
                keys.add(guard._key(w))
    return keys


class RomChecks(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.rom = fake_rom()
        cls.keys = rom_keys(cls.rom)

    def check(self, data, path="x.c"):
        return guard.check_file(path, data, rom=self.keys)

    def test_clean_text_passes(self):
        self.assertEqual(self.check(b"int main(void) { return 0; }\n" * 50), [])

    def test_any_47_byte_run_is_found(self):
        r = random.Random(1)
        for _ in range(200):
            off = r.randrange(0, len(self.rom) - 47)
            data = b"/* " + self.rom[off:off + 47] + b" */"
            self.assertTrue(any("match the ROM" in w for w in self.check(data, "x.txt")), off)

    def test_byteswapped_run_is_found(self):
        piece = bytearray(self.rom[4096:4096 + 64])
        piece[0::2], piece[1::2] = piece[1::2], piece[0::2]
        self.assertTrue(any("match the ROM" in w for w in self.check(bytes(piece), "x.txt")))

    def test_c_number_list_is_found(self):
        piece = self.rom[8192:8192 + 64]
        text = b"u8 table[] = {" + b", ".join(b"0x%02x" % c for c in piece) + b"};\n"
        self.assertTrue(any("spells bytes of the ROM" in w for w in self.check(text)))
        words = b", ".join(b"0x%08X" % int.from_bytes(piece[i:i + 4], "big") for i in range(0, 64, 4))
        self.assertTrue(any("spells bytes of the ROM" in w for w in self.check(b"u32 t[] = {" + words + b"};")))

    def test_short_or_dull_runs_pass(self):
        self.assertEqual(self.check(b"\0" * 0 + b"x" * 4096, "x.txt"), [])
        self.assertEqual(self.check(b"pad " + self.rom[100:120] .hex().encode(), "x.txt"), [])


class FileRules(unittest.TestCase):
    def test_paths_and_types(self):
        self.assertTrue(guard.check_file("n64_roms/a.txt", b"x"))
        self.assertTrue(guard.check_file("midas/readme.md", b"x"))
        self.assertTrue(guard.check_file("build/log.txt", b"x"))
        self.assertTrue(guard.check_file("game.z64", b"x"))
        self.assertTrue(guard.check_file("Game.V64", b"x"))
        self.assertTrue(guard.check_file("core/x.rbf", b"x"))
        self.assertEqual(guard.check_file("tool/ok.py", b"print(1)\n"), [])

    def test_binary_and_size(self):
        self.assertTrue(any("ELF" in w for w in guard.check_file("tool/x", b"\x7fELF\x01\x01")))
        self.assertTrue(any("NUL" in w for w in guard.check_file("tool/x.dat", b"ab\0cd")))
        self.assertTrue(any("bytes" in w for w in guard.check_file("tool/big.txt", b"a" * (guard.MAX_BYTES + 1))))

    def test_diff_hunks(self):
        diff = b"--- a/src/x.c\n+++ b/src/x.c\n@@ -10,7 +10,8 @@ void f(void)\n ctx\n-old\n+new\n"
        self.assertTrue(any("diff hunk" in w for w in guard.check_file("p.patch.txt", diff)))
        self.assertEqual(guard.check_file("doc.md", b"Use @@ markers in prose freely.\n"), [])


class MidasChecks(unittest.TestCase):
    LINES = [b"    made_up_function_number_%d(alpha, beta, gamma);" % i for i in range(10)]

    def setUp(self):
        self.files = {hashlib.sha256(b"\n".join(self.LINES)).hexdigest()}
        self.lines = {guard._key(guard._norm_line(l)) for l in self.LINES}

    def test_copy_is_refused(self):
        why = guard.check_file("x.c", b"\n".join(self.LINES), midas_files=self.files)
        self.assertTrue(any("copy of a Midas file" in w for w in why))

    def test_four_line_run_is_refused(self):
        data = b"// ours\n" + b"\n".join(self.LINES[2:6]) + b"\n// ours\n"
        why = guard.check_file("x.c", data, midas_lines=self.lines)
        self.assertTrue(any("lines 2-5" in w for w in why), why)

    def test_three_lines_or_reindented_spaced_pass_or_fail_as_expected(self):
        three = b"\n".join(self.LINES[:3])
        self.assertEqual(guard.check_file("x.c", three, midas_lines=self.lines), [])
        moved = b"\n".join(b"\t" + l.strip().replace(b" ", b"   ") for l in self.LINES[:4])
        self.assertTrue(guard.check_file("x.c", moved, midas_lines=self.lines))


class GameNames(unittest.TestCase):
    IDS = {"made_up_gameFunction", "g_MadeUpThing", "MADE_UP_ENUM_NAME"}
    FILES = {"madeupfile.c"}

    def check(self, data):
        return guard.check_file("x.c", data, game_names=guard.name_keys(self.IDS),
                                game_files=guard.name_keys(self.FILES))

    def test_names_and_files_are_refused(self):
        self.assertTrue(any("decompiled game" in w for w in self.check(b"x = g_MadeUpThing;\n")))
        self.assertTrue(any("decompiled game" in w for w in self.check(b"/* see madeupfile.c */\n")))
        self.assertEqual(self.check(b"int our_own_name = 1; /* madeupfile.cpp is ours */\n"), [])

    def test_shapes(self):
        words = {"player", "health"}
        self.assertTrue(guard._code_shaped("g_Thing", words))
        self.assertTrue(guard._code_shaped("camelCase", words))
        self.assertTrue(guard._code_shaped("zorbleflux", words))
        self.assertFalse(guard._code_shaped("player", words))
        self.assertFalse(guard._code_shaped("int", words))


class Recipes(unittest.TestCase):
    GOOD = {"file": "0" * 24, "at": {"line": "1" * 24, "len": 5, "sha": "2" * 24}, "new": ["ours ", [0, 5]],
            "note": "what it is for"}

    def test_shape(self):
        self.assertEqual(guard.check_recipes([self.GOOD]), [])
        quoted = dict(self.GOOD, old="void f(void)")
        unhashed = dict(self.GOOD, file="src/game/x.c")
        bad_piece = dict(self.GOOD, new=[{"x": 1}])
        no_note = dict(self.GOOD, note="")
        bad_op = dict(self.GOOD, op="rewrite")
        self.assertEqual(len(guard.check_recipes([quoted, unhashed, bad_piece, no_note, bad_op])), 5)

    def test_the_real_recipes_pass(self):
        from mpbuild import patches
        self.assertEqual(guard.check_recipes(patches.load()), [])


class PatchEngine(unittest.TestCase):
    def test_locate_render_apply(self):
        from mpbuild import patches
        text = "alpha\nint made_up(int a)\n{\n    return a;\n}\n"
        old = "int made_up(int a)\n"
        e = {"file": patches.h("x.c"), "at": {"line": patches.h("int made_up(int a)"), "len": len(old),
                                             "sha": patches.h(old)},
             "new": ["/* ours */\n", [0, len(old)]], "note": "t"}
        self.assertEqual(patches.locate(text, e["at"]), [6])
        out, n = patches.apply_one("/nonexistent", "x.c", text, e)
        self.assertEqual(out, "alpha\n/* ours */\nint made_up(int a)\n{\n    return a;\n}\n")
        self.assertEqual(patches.locate("nothing here", e["at"]), [])


if __name__ == "__main__":
    unittest.main()
