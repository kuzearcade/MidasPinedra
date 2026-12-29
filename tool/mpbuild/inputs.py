"""Checks of the two user-supplied inputs: the GE (USA) ROM and the Project Midas sources.

Neither input is ever copied into the repository. The ROM is normalised to big-endian (.z64)
order in the work folder; the Midas sources are checked against the one revision this port is
made for, by a hash over their file list, so no Midas file needs to be stored here.
"""
import hashlib
import io
import os
import zipfile

# GE (USA), big-endian (.z64) order.
ROM_SHA1_US = "abe01e4aeb033b6c0836819f549c791b26cfde83"
ROM_SIZE = 12 * 1024 * 1024

# Project Midas 1.1.0: tag v1.1.0, commit 9930e8cc922476274940f2c0f8b5c22e29961cbc (2026-12-24).
MIDAS_VERSION = "1.1.0"
MIDAS_COMMIT = "9930e8cc922476274940f2c0f8b5c22e29961cbc"
# sha256 over "<sha256 of file>  <path>\n" lines, sorted by path, paths relative to the tree's
# top folder, regular files only (see tree_hash_*).
MIDAS_TREE_SHA256 = "bc36c01a0dd76c9d0571869f9af9697d461602fca10915e83c1f5ac3afcc1224"


class InputError(Exception):
    pass


def _rom_order(head):
    if head == b"\x80\x37\x12\x40":
        return "z64"
    if head == b"\x37\x80\x40\x12":
        return "v64"
    if head == b"\x40\x12\x37\x80":
        return "n64"
    return None


def normalise_rom(data):
    """Returns the ROM in .z64 (big-endian) byte order, whatever order it came in."""
    order = _rom_order(data[:4])
    if order is None:
        raise InputError("this file is not an N64 ROM (unknown header bytes %s)" % data[:4].hex())
    if order == "z64":
        return data, order
    b = bytearray(data)
    if order == "v64":
        b[0::2], b[1::2] = data[1::2], data[0::2]
    else:  # n64: 32-bit little-endian words
        b[0::4], b[1::4], b[2::4], b[3::4] = data[3::4], data[2::4], data[1::4], data[0::4]
    return bytes(b), order


def check_rom(path):
    """Reads and normalises the user's ROM, returns (z64_bytes, original_order). Raises InputError."""
    if not os.path.isfile(path):
        raise InputError("ROM not found: %s" % path)
    with open(path, "rb") as f:
        data = f.read()
    if len(data) != ROM_SIZE:
        raise InputError("ROM has %d bytes, GE (USA) has %d" % (len(data), ROM_SIZE))
    z64, order = normalise_rom(data)
    sha1 = hashlib.sha1(z64).hexdigest()
    if sha1 != ROM_SHA1_US:
        raise InputError(
            "ROM is not GE (USA): SHA1 %s, expected %s (in .z64 order). "
            "Only the US cartridge is supported." % (sha1, ROM_SHA1_US))
    return z64, order


def _lines_hash(entries):
    h = hashlib.sha256()
    for path, digest in sorted(entries):
        h.update(("%s  %s\n" % (digest, path)).encode("utf-8"))
    return h.hexdigest()


def tree_hash_zip(path):
    entries = []
    with zipfile.ZipFile(path) as z:
        names = [i for i in z.infolist() if not i.is_dir()]
        tops = {i.filename.split("/", 1)[0] for i in names}
        strip = len(tops) == 1 and all("/" in i.filename for i in names)
        for i in names:
            if (i.external_attr >> 16) & 0o170000 == 0o120000:
                continue  # symlink
            rel = i.filename.split("/", 1)[1] if strip else i.filename
            entries.append((rel, hashlib.sha256(z.read(i)).hexdigest()))
    return _lines_hash(entries)


def tree_hash_dir(path):
    entries = []
    for root, dirs, files in os.walk(path):
        dirs[:] = [d for d in dirs if d != ".git"]
        for f in files:
            full = os.path.join(root, f)
            if os.path.islink(full) or not os.path.isfile(full):
                continue
            rel = os.path.relpath(full, path).replace(os.sep, "/")
            with open(full, "rb") as fh:
                entries.append((rel, hashlib.sha256(fh.read()).hexdigest()))
    return _lines_hash(entries)


def zip_comment_commit(path):
    with zipfile.ZipFile(path) as z:
        c = z.comment.decode("ascii", "replace").strip()
    return c if len(c) == 40 else None


def check_midas(path, allow_other=False):
    """Checks the user's Midas sources (a GitHub zip or a clean checkout). Returns a description."""
    if os.path.isfile(path) and zipfile.is_zipfile(path):
        th = tree_hash_zip(path)
        kind = "zip"
        commit = zip_comment_commit(path)
    elif os.path.isdir(path):
        th = tree_hash_dir(path)
        kind = "dir"
        commit = None
        head = os.path.join(path, ".git", "HEAD")
        if os.path.exists(head):
            commit = "(git checkout)"
    else:
        raise InputError("Midas sources not found (give the GitHub zip or a checkout): %s" % path)
    if th != MIDAS_TREE_SHA256 and not allow_other:
        raise InputError(
            "these Midas sources are not the revision this port is made for.\n"
            "  expected: Project Midas commit %s (tree %s)\n"
            "  got:      %s (tree %s)\n"
            "Download that commit's zip from the Project Midas repository, or pass "
            "--allow-other-midas to try anyway (unsupported)." % (
                MIDAS_COMMIT, MIDAS_TREE_SHA256[:16], commit or "unknown", th[:16]))
    return {"kind": kind, "tree": th, "commit": commit, "pinned": th == MIDAS_TREE_SHA256}
