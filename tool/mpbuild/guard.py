"""The clean-room guard: what may be committed to this repository.

No game data, asset or disassembly from GE may ever enter the repository, and no
Project Midas file either (Midas ships the decompiled game and ROM-derived asset sources). The
guard checks every file git would commit (or, with --staged, every file staged for the commit
being made) and refuses:

  paths    the user's inputs and build output (n64_roms/, midas/, build/, work/, dist/), ROM
           images (.z64 .v64 .n64 .rom), binaries (.bin .o .a .so .elf .rbf .exe, ELF files,
           any file with NUL bytes) and any file over MAX_BYTES;
  diffs    unified diff hunks: their context lines would carry Midas source;
  ROM      any 32 bytes shared with the ROM, in .z64 or byte-swapped (.v64) order, as raw bytes
           or written as C number lists (0x12, 0x34, ...): a shared run of 47 bytes or more is
           always found (the index holds every 32-byte window at a 16-byte step);
  Midas    a file identical to any file of the Midas sources, and 4 or more consecutive lines
           (of 24 characters or more) from Midas's decompiled game, headers and asset sources
           (src/, include/, assets/, ld/);
  names    any identifier or file name of the decompiled game: names that occur in Midas's
           src/, include/, assets/ or ld/ and not in its renderer (port/fast3d), libultra's
           headers (include/PR), its tools or the toolchain's system headers. Midas's own port
           hooks (port*, GE_*, MP_*) are not game names. Plain lowercase words count only when
           a word list (/usr/share/dict/words) says they are not English;
  recipes  build-tool edits (mpbuild/patches.json) that carry anything but hashes, copy ranges
           and our own text (see patches.py), and any edit without a note.

The ROM and Midas checks need indexes built from your own copies; they live in the cache folder
(~/.cache/midas-pinedra/guard), never in the repository. Build them once:

    ./mpbuild guard --rom <your ROM> --midas <the Midas zip>

after which ./mpbuild guard (and the pre-commit hook, ./mpbuild guard --install-hook) use them.
"""
import array
import hashlib
import os
import re
import subprocess
import sys
import zipfile

from . import inputs, toolchain

MAX_BYTES = 512 * 1024
WINDOW = 32
STEP = 16
LINE_MIN = 24
LINE_RUN = 4
NAME_SHOW = 5
# generic words that the game's sources happen to use as well (not game names)
GENERIC = {"cmake", "combiners", "frustum", "handoff", "toplevel", "DISPLAY", "FOUND", "atan2f", "sqrtf",
           "ultra64.h",
           # SDL's event fields, and hardware and library names Midas 1.1.0 mentions in game files
           "data1", "data2", "raphnet", "gfx_sdl2"}

FORBIDDEN_DIRS = ("n64_roms/", "midas/", "build/", "work/", "dist/", "out/", "local/")
FORBIDDEN_EXT = (".z64", ".v64", ".n64", ".rom", ".bin", ".o", ".a", ".so", ".elf", ".rbf", ".exe",
                 ".dll", ".zip", ".7z", ".gz", ".xz", ".bz2", ".tar", ".bmp", ".png", ".jpg", ".wav")
DECOMP_PREFIXES = ("src/", "include/", "assets/", "ld/")
CLEAN_PREFIXES = ("port/fast3d/", "include/PR/", "tools/")
PORT_NAME = re.compile(r"^(?:[Pp]ort[A-Z_]|GE_|MP_)")
IDENT = re.compile(rb"(?<![A-Za-z0-9_])[A-Za-z_][A-Za-z0-9_]*")  # not the tail of a number (0x650)
FILE_NAME = re.compile(rb"[A-Za-z_][A-Za-z0-9_]*\.(?:c|h|s|inc)\b")
C_WORDS = {"auto", "break", "case", "char", "const", "continue", "default", "do", "double", "else", "enum",
           "extern", "float", "for", "goto", "if", "inline", "int", "long", "register", "return", "short",
           "signed", "sizeof", "static", "struct", "switch", "typedef", "union", "unsigned", "void",
           "volatile", "while", "define", "include", "ifdef", "ifndef", "endif", "undef", "pragma"}
HUNK = re.compile(rb"^@@ -\d+(,\d+)? \+\d+(,\d+)? @@", re.M)
NUMS = re.compile(rb"(?:(?:0[xX][0-9a-fA-F]{1,8}|\d{1,3})\s*,\s*){15,}(?:0[xX][0-9a-fA-F]{1,8}|\d{1,3})")
TOKEN = re.compile(rb"0[xX][0-9a-fA-F]{1,8}|\d{1,3}")


class GuardError(Exception):
    pass


def index_dir():
    return os.path.join(toolchain.cache_dir(), "guard")


def _key(b):
    return int.from_bytes(hashlib.blake2b(b, digest_size=8).digest(), "little")


def _informative(w):
    return len(set(w)) >= 8   # runs of one byte, padding and tiny tables are everywhere


# ---- indexes (built from the user's own copies, stored outside the repository) ----

def build_rom_index(z64):
    v64 = bytearray(z64)
    v64[0::2], v64[1::2] = z64[1::2], z64[0::2]
    keys = set()
    for data in (z64, bytes(v64)):
        for off in range(0, len(data) - WINDOW + 1, STEP):
            w = data[off:off + WINDOW]
            if _informative(w):
                keys.add(_key(w))
    a = array.array("Q", sorted(keys))
    os.makedirs(index_dir(), exist_ok=True)
    with open(os.path.join(index_dir(), "rom.idx"), "wb") as f:
        a.tofile(f)
    return len(a)


def _norm_line(line):
    s = b" ".join(line.split())
    return s if len(s) >= LINE_MIN else None


def midas_files(path):
    """(path in the tree, bytes) of every file of the Midas sources (zip or folder)."""
    if os.path.isfile(path) and zipfile.is_zipfile(path):
        with zipfile.ZipFile(path) as z:
            names = [i for i in z.infolist() if not i.is_dir()]
            tops = {i.filename.split("/", 1)[0] for i in names}
            strip = len(tops) == 1 and all("/" in i.filename for i in names)
            for i in names:
                yield (i.filename.split("/", 1)[1] if strip else i.filename), z.read(i)
    elif os.path.isdir(path):
        for root, dirs, fs in os.walk(path):
            dirs[:] = [d for d in dirs if d != ".git"]
            for f in fs:
                full = os.path.join(root, f)
                if os.path.isfile(full) and not os.path.islink(full):
                    with open(full, "rb") as fh:
                        yield os.path.relpath(full, path).replace(os.sep, "/"), fh.read()
    else:
        raise GuardError("Midas sources not found: %s" % path)


def _english():
    for p in ("/usr/share/dict/words", "/usr/share/dict/american-english", "/usr/share/dict/british-english"):
        if os.path.exists(p):
            with open(p, errors="replace") as f:
                return {w.strip().lower() for w in f if w.strip()}
    return None


def _system_names():
    """identifiers of the cross toolchains' system headers (libc, libm, ...), when installed"""
    names = set()
    base = os.path.join(toolchain.cache_dir(), "tc")
    if not os.path.isdir(base):
        return names
    for tc in sorted(os.listdir(base)):
        for root, _, fs in os.walk(os.path.join(base, tc)):
            if os.sep + "usr" + os.sep + "include" not in root + os.sep:
                continue
            for f in fs:
                if f.endswith(".h"):
                    try:
                        with open(os.path.join(root, f), "rb") as fh:
                            names.update(m.decode() for m in IDENT.findall(fh.read()))
                    except OSError:
                        pass
        break  # one toolchain's headers are enough
    return names


def _code_shaped(s, english):
    if len(s) < 4 or s in C_WORDS:
        return False
    if "_" in s.strip("_") or re.search(r"[a-z][A-Z]", s) or re.search(r"[A-Za-z][0-9]", s):
        return True
    if s.isupper():
        return len(s) > 4
    return english is not None and s.islower() and len(s) >= 5 and s not in english


def game_names(path):
    """The identifiers and file names of the decompiled game (see the module doc), as two sets."""
    game, clean, gfiles, cfiles = set(), set(), set(), set()
    for rel, data in midas_files(path):
        base = rel.rsplit("/", 1)[-1]
        if rel.startswith(DECOMP_PREFIXES) and not rel.startswith("include/PR/"):
            game.update(m.decode() for m in IDENT.findall(data))
            if base.endswith((".c", ".h", ".s", ".inc")):
                gfiles.add(base)
        elif rel.startswith(CLEAN_PREFIXES) or rel.startswith("port/"):
            if rel.startswith(CLEAN_PREFIXES):
                clean.update(m.decode() for m in IDENT.findall(data))
            cfiles.add(base)
    system = _system_names()
    clean |= system
    english = _english()
    ids = {s for s in game - clean - GENERIC if not PORT_NAME.match(s) and _code_shaped(s, english)}
    names = {f for f in gfiles - cfiles - GENERIC if f.rsplit(".", 1)[0] not in system}
    return ids, names


def name_keys(strings):
    return {_key(s.encode()) for s in strings}


def build_name_index(path):
    """Writes the hashed game-name indexes (kept in the cache, never in the repository)."""
    ids, names = game_names(path)
    os.makedirs(index_dir(), exist_ok=True)
    for fname, keys in (("game_names.idx", name_keys(ids)), ("game_files.idx", name_keys(names))):
        a = array.array("Q", sorted(keys))
        with open(os.path.join(index_dir(), fname), "wb") as f:
            a.tofile(f)
    return len(ids), len(names)


def game_names_in(data, names, gfiles):
    """The game identifiers and file names found in data (empty: none)."""
    hits = []
    if names is not None:
        for m in sorted(set(IDENT.findall(data))):
            if _key(m) in names:
                hits.append(m.decode())
    if gfiles is not None:
        for m in sorted(set(FILE_NAME.findall(data))):
            if _key(m) in gfiles:
                hits.append(m.decode())
    return hits


def build_midas_index(path):
    files, lines = set(), set()
    for rel, data in midas_files(path):
        files.add(hashlib.sha256(data).hexdigest())
        if rel.startswith(DECOMP_PREFIXES):
            for line in data.splitlines():
                n = _norm_line(line)
                if n is not None:
                    lines.add(_key(n))
    os.makedirs(index_dir(), exist_ok=True)
    with open(os.path.join(index_dir(), "midas_files.txt"), "w") as f:
        f.write("\n".join(sorted(files)) + "\n")
    a = array.array("Q", sorted(lines))
    with open(os.path.join(index_dir(), "midas_lines.idx"), "wb") as f:
        a.tofile(f)
    return len(files), len(a)


def _load_keys(name):
    p = os.path.join(index_dir(), name)
    if not os.path.exists(p):
        return None
    a = array.array("Q")
    with open(p, "rb") as f:
        a.frombytes(f.read())
    return set(a)


def load_indexes():
    rom = _load_keys("rom.idx")
    lines = _load_keys("midas_lines.idx")
    files = None
    p = os.path.join(index_dir(), "midas_files.txt")
    if os.path.exists(p):
        with open(p) as f:
            files = {l.strip() for l in f if l.strip()}
    return rom, files, lines


def load_name_indexes():
    return _load_keys("game_names.idx"), _load_keys("game_files.idx")


# ---- the files to check ----

def _git(root, *args):
    r = subprocess.run(["git", "-C", root] + list(args), stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if r.returncode != 0:
        raise GuardError("git %s: %s" % (" ".join(args), r.stderr.decode(errors="replace").strip()))
    return r.stdout


def candidate_files(root, staged):
    """(path, bytes) of every file the commit would hold (staged) or git would add (all)."""
    out = []
    if staged:
        names = _git(root, "diff", "--cached", "--name-only", "--diff-filter=ACMR", "-z").split(b"\0")
        for n in filter(None, names):
            p = n.decode()
            out.append((p, _git(root, "show", ":" + p)))
    else:
        names = _git(root, "ls-files", "-co", "--exclude-standard", "-z").split(b"\0")
        for n in filter(None, names):
            p = n.decode()
            full = os.path.join(root, p)
            if os.path.isfile(full):
                with open(full, "rb") as f:
                    out.append((p, f.read()))
    return out


# ---- checks ----

def _numbers_as_bytes(data):
    """C number lists written in a text file, as the bytes they spell (big-endian, the token's width)."""
    for m in NUMS.finditer(data):
        b = bytearray()
        for t in TOKEN.findall(m.group(0)):
            if t[:2] in (b"0x", b"0X"):
                digits = t[2:]
                width = 1 if len(digits) <= 2 else 2 if len(digits) <= 4 else 4
                b += int(digits, 16).to_bytes(width, "big")
            else:
                v = int(t)
                if v > 255:
                    break
                b.append(v)
        if len(b) >= WINDOW:
            yield bytes(b)


def _rom_hit(data, rom):
    for off in range(0, len(data) - WINDOW + 1):
        w = data[off:off + WINDOW]
        if _key(w) in rom and _informative(w):
            return off
    return -1


def _midas_line_run(data, lines):
    run, first = 0, 0
    for no, line in enumerate(data.splitlines(), 1):
        n = _norm_line(line)
        if n is not None and _key(n) in lines:
            if run == 0:
                first = no
            run += 1
            if run >= LINE_RUN:
                return first
        elif n is not None:
            run = 0
    return 0


def check_file(path, data, rom=None, midas_files=None, midas_lines=None, game_names=None, game_files=None):
    """A list of the reasons this file may not be committed (empty: it may)."""
    why = []
    low = path.lower()
    if low.startswith(FORBIDDEN_DIRS):
        why.append("it is in a folder for your inputs or build output")
    if low.endswith(FORBIDDEN_EXT):
        why.append("its type (%s) is a ROM, binary, archive or media file" % os.path.splitext(path)[1])
    if len(data) > MAX_BYTES:
        why.append("it has %d bytes (the limit is %d)" % (len(data), MAX_BYTES))
    if data[:4] == b"\x7fELF":
        why.append("it is an ELF binary")
    elif b"\0" in data:
        why.append("it holds NUL bytes (binary data)")
    if HUNK.search(data):
        why.append("it holds a unified diff hunk (its context lines would carry Midas source)")
    if rom is not None:
        off = _rom_hit(data, rom)
        if off >= 0:
            why.append("bytes at offset %d match the ROM" % off)
        else:
            for spelled in _numbers_as_bytes(data):
                if _rom_hit(spelled, rom) >= 0:
                    why.append("a list of numbers in it spells bytes of the ROM")
                    break
    if midas_files is not None and hashlib.sha256(data).hexdigest() in midas_files:
        why.append("it is a copy of a Midas file")
    if midas_lines is not None:
        first = _midas_line_run(data, midas_lines)
        if first:
            why.append("lines %d-%d match Midas's decompiled game or asset sources" % (first, first + LINE_RUN - 1))
    hits = game_names_in(data, game_names, game_files)
    if hits:
        why.append("it names %d identifier(s) or file(s) of the decompiled game: %s%s" % (
            len(hits), ", ".join(hits[:NAME_SHOW]), " ..." if len(hits) > NAME_SHOW else ""))
    return why


def check_recipes(patches):
    """Problems with the build tool's edits of Midas files (patches.json, see patches.py): each must
    carry only hashes, copy ranges, our own text and a note."""
    problems = []
    for i, e in enumerate(patches):
        keys = set(e)
        allowed = {"file", "at", "new", "note", "op", "lead"}
        if keys - allowed:
            problems.append("edit %d has fields %s" % (i, ", ".join(sorted(keys - allowed))))
        if not e.get("note"):
            problems.append("edit %d has no note" % i)
        at = e.get("at") or {}
        if not (isinstance(e.get("file"), str) and re.fullmatch(r"[0-9a-f]{24}", e.get("file", ""))
                and set(at) == {"line", "len", "sha"}
                and all(re.fullmatch(r"[0-9a-f]{24}", str(at.get(k, ""))) for k in ("line", "sha"))
                and isinstance(at.get("len"), int)):
            problems.append("edit %d does not locate its place by hashes alone" % i)
        if e.get("op") not in (None, "f32protos"):
            problems.append("edit %d has an unknown op %r" % (i, e.get("op")))
        if e.get("op") is None:
            for seg in e.get("new", []):
                if not (isinstance(seg, str) or (isinstance(seg, list) and len(seg) == 2
                                                 and all(isinstance(x, int) for x in seg))):
                    problems.append("edit %d has a replacement piece that is neither text nor a copy range" % i)
                    break
    return problems


def run(root, staged=False, rom_path=None, midas_path=None, verbose=True):
    """Checks the repository; returns the number of refused files and recipe problems."""
    if rom_path:
        z64, _ = inputs.check_rom(rom_path)
        n = build_rom_index(z64)
        print("guard: ROM index built (%d windows) in %s" % (n, index_dir()))
    if midas_path:
        nf, nl = build_midas_index(midas_path)
        ni, nn = build_name_index(midas_path)
        print("guard: Midas indexes built (%d files, %d source lines, %d game names, %d game file names) in %s"
              % (nf, nl, ni, nn, index_dir()))
    rom, mfiles, mlines = load_indexes()
    gnames, gfiles = load_name_indexes()
    skipped = [n for n, v in (("ROM", rom), ("Midas files", mfiles), ("Midas lines", mlines),
                              ("game names", gnames)) if v is None]
    files = candidate_files(root, staged)
    bad = 0
    for path, data in files:
        why = check_file(path, data, rom, mfiles, mlines, gnames, gfiles)
        if why:
            bad += 1
            print("guard: REFUSED %s: %s" % (path, "; ".join(why)))
    from . import patches
    problems = check_recipes(patches.load())
    for p in problems:
        print("guard: REFUSED recipe: %s" % p)
    if verbose:
        print("guard: %d file(s) checked, %d refused, %d recipe problem(s)%s" % (
            len(files), bad, len(problems),
            "" if not skipped else "; NOT checked against: %s (build the indexes: ./mpbuild guard --rom ROM --midas ZIP)" % ", ".join(skipped)))
    return bad + len(problems)


HOOK = """#!/bin/sh
# MidasPinedra clean-room guard (./mpbuild guard --install-hook): refuses a commit that would add
# ROM data, Midas sources or build output.
exec "$(git rev-parse --show-toplevel)/mpbuild" guard --staged
"""


def install_hook(root):
    hooks = os.path.join(root, ".git", "hooks")
    if not os.path.isdir(hooks):
        raise GuardError("no .git/hooks in %s" % root)
    p = os.path.join(hooks, "pre-commit")
    if os.path.exists(p):
        with open(p) as f:
            if "clean-room guard" not in f.read():
                raise GuardError("%s exists and is not ours; add '%s/mpbuild guard --staged' to it yourself" % (p, root))
    with open(p, "w") as f:
        f.write(HOOK)
    os.chmod(p, 0o755)
    return p
