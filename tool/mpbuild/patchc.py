"""Compiles patches.json from a readable source kept outside the repository (see patches.py).

The source is a JSON list of {"rel", "old", "new", "note"} (plus "op"/"lead" for generated edits),
applied in order to a fresh copy of the Midas tree. For each edit the compiler records the hashes
that find it, turns the replacement into copy ranges of the replaced text plus our own text,
applies the result to a second copy and checks that both copies end up byte-identical (edits with
an op are compared after both are generated). Our own text and notes are then checked against the
game-name index (guard.py), so no game identifier or file name reaches the repository.
"""
import difflib
import json
import os
import re
import shutil
import tempfile

from . import guard, patches

MIN_COPY = 8
IDENT = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")


def segments(old, new):
    """new as [text | [a, b]] pieces, copying from old wherever it can."""
    sm = difflib.SequenceMatcher(None, old, new, autojunk=False)
    raw = []
    for tag, i1, i2, j1, j2 in sm.get_opcodes():
        if tag == "equal" and i2 - i1 >= MIN_COPY:
            raw.append([i1, i2])
        elif j2 > j1:
            raw.append(new[j1:j2])
    # identifiers in our text that also occur in old are copied too (a function's own name and
    # parameters in a wrapper, say), so the text holds none of Midas's names
    out = []
    for seg in raw:
        if not isinstance(seg, str):
            out.append(seg)
            continue
        pos = 0
        for m in IDENT.finditer(seg):
            w = m.group(0)
            if len(w) < 3:
                continue
            k = re.search(r"(?<![A-Za-z0-9_])" + re.escape(w) + r"(?![A-Za-z0-9_])", old)
            if k is None:
                continue
            if m.start() > pos:
                out.append(seg[pos:m.start()])
            out.append([k.start(), k.end()])
            pos = m.end()
        if pos < len(seg):
            out.append(seg[pos:])
    merged = []
    for seg in out:
        if merged and isinstance(seg, str) and isinstance(merged[-1], str):
            merged[-1] += seg
        elif merged and not isinstance(seg, str) and not isinstance(merged[-1], str) and merged[-1][1] == seg[0]:
            merged[-1] = [merged[-1][0], seg[1]]
        else:
            merged.append(seg)
    if patches.render(merged, old) != new:
        raise patches.PatchError("internal: segments do not rebuild the replacement")
    return merged


def _at(text, old):
    p = text.index(old)
    ls = text.rfind("\n", 0, p) + 1
    le = text.find("\n", p)
    if le < 0:
        le = len(text)
    return {"line": patches.h(text[ls:le]), "len": len(old), "sha": patches.h(old)}


def _unpack(midas, dst):
    for rel, data in guard.midas_files(midas):
        p = os.path.join(dst, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(data)


def compile_patches(src_json, midas, out_json, log=print):
    with open(src_json) as f:
        source = json.load(f)
    names, files = guard.load_name_indexes()
    if names is None:
        raise patches.PatchError("no game-name index: run ./mpbuild guard --midas <the Midas zip> first")
    tmp = tempfile.mkdtemp(prefix="mpbuild-patchc-")
    try:
        a, b = os.path.join(tmp, "a"), os.path.join(tmp, "b")
        _unpack(midas, a)
        shutil.copytree(a, b)
        compiled, problems, touched = [], [], set()
        for i, s in enumerate(source):
            rel, old = s["rel"], s["old"]
            path = os.path.join(a, rel)
            with open(path) as f:
                text = f.read()
            if text.count(old) != 1:
                raise patches.PatchError("source edit %d (%s): its text occurs %d times in %s"
                                         % (i, s.get("note", ""), text.count(old), rel))
            e = {"file": patches.h(rel), "at": _at(text, old)}
            if s.get("op"):
                e["op"] = s["op"]
                if s.get("lead"):
                    e["lead"] = s["lead"]
                out, _ = patches.apply_one(a, rel, text, e)
            else:
                e["new"] = segments(old, s["new"])
                out = text.replace(old, s["new"])
            e["note"] = s["note"]
            with open(path, "w") as f:
                f.write(out)
            touched.add(rel)
            ours = [x for x in e.get("new", []) if isinstance(x, str)] + [e["note"], e.get("lead", "")]
            hits = guard.game_names_in("\n".join(ours).encode(), names, files)
            if hits:
                problems.append("edit %d (%s) carries game names: %s" % (i, rel, ", ".join(hits)))
            compiled.append(e)
        patches.apply(b, compiled, log=lambda m: None)
        diff = []
        for rel in sorted(touched):
            with open(os.path.join(a, rel)) as fa, open(os.path.join(b, rel)) as fb:
                if fa.read() != fb.read():
                    diff.append(rel)
        if diff:
            problems.append("hashed edits do not reproduce the text edits in: " + ", ".join(diff))
        if problems:
            for p in problems:
                log("patchc: " + p)
            raise patches.PatchError("%d problem(s); patches.json not written" % len(problems))
        with open(out_json, "w") as f:
            json.dump({"format": 1, "patches": compiled}, f, indent=1)
            f.write("\n")
        log("patchc: %d edits of %d files written to %s" % (len(compiled), len(touched), out_json))
        return a
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
