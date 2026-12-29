"""The build tool's edits of Midas files (tool/mpbuild/patches.json) against the pinned Midas
sources: every edit must find its place exactly once, in order, the pass must be repeatable, our
own text in the edits must name nothing of the game, and (when the readable edit list is present in
local/) patches.json must be up to date with it. Needs your Midas zip: MPBUILD_MIDAS=path, or
midas/Project-Midas-v<version>.zip (the pinned release) in the repository folder (git-ignored). Skipped without it. Works in
a temporary folder; nothing is written into the repository."""
import json
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(REPO, "tool"))
from mpbuild import guard, inputs, patches  # noqa: E402

MIDAS = os.environ.get("MPBUILD_MIDAS") or os.path.join(REPO, "midas", "Project-Midas-v%s.zip" % inputs.MIDAS_VERSION)
SOURCE = os.path.join(REPO, "local", "patches_src.json")


@unittest.skipUnless(os.path.exists(MIDAS), "no Midas sources (set MPBUILD_MIDAS)")
class Recipes(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.tree = os.path.join(cls.tmp.name, "src")
        for rel, data in guard.midas_files(MIDAS):
            p = os.path.join(cls.tree, rel)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, "wb") as f:
                f.write(data)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def test_pinned(self):
        self.assertTrue(inputs.check_midas(MIDAS)["pinned"])

    def test_every_edit_applies_once_and_the_pass_repeats(self):
        edits = patches.load()
        patches.apply(self.tree, edits, log=lambda *_: None)
        snapshot = {}
        paths = patches.index_tree(self.tree)
        for e in edits:
            rel = paths[e["file"]]
            with open(os.path.join(self.tree, rel)) as f:
                snapshot[rel] = f.read()
        patches.apply(self.tree, edits, log=lambda *_: None)   # stamped: nothing applies twice
        for rel, text in snapshot.items():
            with open(os.path.join(self.tree, rel)) as f:
                self.assertEqual(f.read(), text, rel)

    def test_our_text_names_nothing_of_the_game(self):
        ids, names = guard.game_names(MIDAS)
        ik, nk = guard.name_keys(ids), guard.name_keys(names)
        for i, e in enumerate(patches.load()):
            ours = [s for s in e.get("new", []) if isinstance(s, str)] + [e["note"], e.get("lead", "")]
            self.assertEqual(guard.game_names_in("\n".join(ours).encode(), ik, nk), [], "edit %d" % i)
        self.assertEqual(guard.check_recipes(patches.load()), [])

    @unittest.skipUnless(os.path.exists(SOURCE), "no readable edit list in local/")
    def test_patches_json_is_up_to_date(self):
        from mpbuild import patchc
        if guard.load_name_indexes()[0] is None:
            self.skipTest("no game-name index (./mpbuild guard --midas ...)")
        out = os.path.join(self.tmp.name, "patches.json")
        patchc.compile_patches(SOURCE, MIDAS, out, log=lambda *_: None)
        with open(out) as f, open(patches.DATA) as g:
            self.assertEqual(json.load(f), json.load(g), "run ./mpbuild patches --midas ...")


if __name__ == "__main__":
    unittest.main()
