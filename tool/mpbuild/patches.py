"""Edits of the Midas tree that carry no Midas text.

The build changes a few Midas files. The repository may not quote them, so an edit (patches.json)
finds its place by hashes alone and builds its replacement from our own text plus ranges copied
out of the text it replaces:

  file   SHA-256 of the file's path in the tree (first HEX characters)
  at     line: hash of the whole line the replaced text starts on; len: its length in characters;
         sha: hash of the replaced text itself
  new    a list: strings are inserted as they are, [a, b] pairs copy characters a..b of the
         replaced text
  op     (optional) "f32protos": keep the replaced text and put before it a prototype for every
         float-returning function the file calls with none in scope, taken from the function's
         definition elsewhere in the tree (C would otherwise assume an int return, which breaks
         on the ARM's hard-float calling convention)
  note   what the edit is for, in our own words

patchc.py compiles patches.json from a readable source kept outside the repository and checks
the result against the plain-text edits. Optional local extras (local/extras/) may add plain-text
edits and sources for test harnesses; the build works without them.
"""
import hashlib
import json
import os
import re

HEX = 24
DATA = os.path.join(os.path.dirname(os.path.abspath(__file__)), "patches.json")


class PatchError(RuntimeError):
    pass


def h(s):
    return hashlib.sha256(s.encode("utf-8")).hexdigest()[:HEX]


def load(path=DATA):
    with open(path) as f:
        return json.load(f)["patches"]


def entry_key(e):
    return h(json.dumps(e, sort_keys=True))


def index_tree(src):
    """path hash -> path, for every file in the tree"""
    m = {}
    for root, dirs, files in os.walk(src):
        dirs[:] = [d for d in dirs if d != ".git" and not d.startswith("build")]
        for f in files:
            rel = os.path.relpath(os.path.join(root, f), src).replace(os.sep, "/")
            m[h(rel)] = rel
    return m


def locate(text, at):
    """Offsets where the hashed text starts (each line with the right hash, each column)."""
    n, found, start = at["len"], [], 0
    while start <= len(text):
        end = text.find("\n", start)
        if end < 0:
            end = len(text)
        if h(text[start:end]) == at["line"]:
            for c in range(start, end + 1):
                if h(text[c:c + n]) == at["sha"]:
                    found.append(c)
        start = end + 1
    return found


def render(new, old):
    out = []
    for seg in new:
        if isinstance(seg, str):
            out.append(seg)
        else:
            a, b = seg
            if not (0 <= a <= b <= len(old)):
                raise PatchError("copy range %d..%d outside the replaced text (%d)" % (a, b, len(old)))
            out.append(old[a:b])
    return "".join(out)


_DEF = re.compile(r"^(f32|float)\s+\**([A-Za-z_]\w*)\s*\(([^;{}()]*)\)\s*(\{|$)", re.M)


def float_definitions(src, skip_rel):
    """name -> 'type name(params)' for float-returning function definitions in the C files under src/"""
    defs = {}
    base = os.path.join(src, "src")
    for root, _, files in os.walk(base):
        for f in sorted(files):
            if not f.endswith(".c"):
                continue
            p = os.path.join(root, f)
            if os.path.relpath(p, src).replace(os.sep, "/") == skip_rel:
                continue
            with open(p, errors="replace") as fh:
                t = fh.read()
            for m in _DEF.finditer(t):
                line_start = t.rfind("\n", 0, m.start()) + 1
                if t[line_start:m.start()].strip():
                    continue
                defs.setdefault(m.group(2), "%s %s(%s)" % (m.group(1), m.group(2), " ".join(m.group(3).split())))
    return defs


def float_prototypes(src, rel, text):
    """Prototype lines for the float functions text calls without a declaration of its own."""
    defs = float_definitions(src, rel)
    out, seen = [], set()
    for m in re.finditer(r"\b([A-Za-z_]\w*)\s*\(", text):
        name = m.group(1)
        if name in seen or name not in defs:
            continue
        seen.add(name)
        if re.search(r"(^|[;{}\s])(extern\s+)?(f32|float)\s+\**" + re.escape(name) + r"\s*\(", text):
            continue  # declared or defined here already
        out.append(defs[name] + ";\n")
    return out


def apply_one(src, rel, text, e):
    at = e["at"]
    hits = locate(text, at)
    if len(hits) != 1:
        return None, len(hits)
    p = hits[0]
    old = text[p:p + at["len"]]
    if e.get("op") == "f32protos":
        rep = "".join([e.get("lead", "")] + float_prototypes(src, rel, text)) + old
    else:
        rep = render(e["new"], old)
    return text[:p] + rep + text[p + at["len"]:], 1


def apply(src, patches, stamp_name=".mpbuild-patches", log=print):
    """Applies the edits in order, once each (the applied ones are listed in src/<stamp_name>)."""
    stamp = os.path.join(src, stamp_name)
    done = set()
    if os.path.exists(stamp):
        with open(stamp) as f:
            done = {l.strip() for l in f if l.strip()}
    paths = None
    try:
        for i, e in enumerate(patches):
            key = entry_key(e)
            if key in done:
                continue
            if paths is None:
                paths = index_tree(src)
            rel = paths.get(e["file"])
            if rel is None:
                raise PatchError("edit %d (%s): its file is not in the tree (Midas changed?)" % (i, e.get("note", "")))
            path = os.path.join(src, rel)
            with open(path, ) as f:
                text = f.read()
            out, n = apply_one(src, rel, text, e)
            if out is None:
                raise PatchError("edit %d (%s): its place was found %d times, not once (Midas changed?)"
                                 % (i, e.get("note", ""), n))
            with open(path, "w", ) as f:
                f.write(out)
            done.add(key)
        log("== %d Midas edits in place" % len(patches))
    finally:
        with open(stamp, "w") as f:
            f.write("\n".join(sorted(done)) + "\n")


def apply_text(src, entries, stamp_name=".mpbuild-extras", log=print):
    """Plain-text edits [path, old, new] (local extras only: they quote Midas text)."""
    stamp = os.path.join(src, stamp_name)
    done = set()
    if os.path.exists(stamp):
        with open(stamp) as f:
            done = {l.strip() for l in f if l.strip()}
    try:
        for rel, old, new in entries:
            key = h("\0".join((rel, old, new)))
            if key in done:
                continue
            path = os.path.join(src, rel)
            with open(path, ) as f:
                text = f.read()
            if text.count(old) != 1:
                raise PatchError("local extra edit of %s no longer applies" % rel)
            with open(path, "w", ) as f:
                f.write(text.replace(old, new))
            done.add(key)
            log("== local extra edit applied: " + rel)
    finally:
        with open(stamp, "w") as f:
            f.write("\n".join(sorted(done)) + "\n")
