"""Copies a packaged port to a MiSTer over ssh and checks it arrived intact.

Player files already on the card (midas.ini, saves, profiles, settings) are kept: the new port
is unpacked beside the old one, those files are moved across, then the folders are swapped. The
old folder stays as <dir>.prev until the next deploy.
"""
import hashlib
import os
import shlex
import stat
import subprocess
import tarfile
import tempfile

from .steps import PORT_DIR, PORT_NAME, SETTINGS_NAME, SETUP_NAME, core_copy

KEEP = ["midas.ini", "run.ini", "Data/Saves", "Data/Profiles", "Data/WeaponSets", "Data/MatchSettings",
        "Data/Devices", "gamecontrolleruser.txt"]


class Remote:
    def __init__(self, host, user="root", password=None):
        self.host, self.user = host, user
        self.password = password if password is not None else os.environ.get("MISTER_PASS", "1")
        self._tmp = tempfile.mkdtemp(prefix="mp-ssh-")
        self.askpass = os.path.join(self._tmp, "askpass.sh")
        with open(self.askpass, "w") as f:
            f.write("#!/bin/sh\nprintf '%%s\\n' %s\n" % shlex.quote(self.password))
        os.chmod(self.askpass, stat.S_IRWXU)
        self.ctl = os.path.join(self._tmp, "ctl")

    def _env(self):
        e = dict(os.environ)
        e.update(SSH_ASKPASS=self.askpass, SSH_ASKPASS_REQUIRE="force", DISPLAY=e.get("DISPLAY", ":0"))
        return e

    def _base(self):
        return ["ssh", "-o", "ConnectTimeout=15", "-o", "LogLevel=ERROR",
                "-o", "StrictHostKeyChecking=accept-new",
                "-o", "ControlMaster=auto", "-o", "ControlPath=" + self.ctl, "-o", "ControlPersist=120",
                "%s@%s" % (self.user, self.host)]

    def run(self, cmd, stdin=None, check=True, capture=True):
        r = subprocess.run(self._base() + [cmd], input=stdin, env=self._env(),
                           stdout=subprocess.PIPE if capture else None, stderr=subprocess.STDOUT)
        if check and r.returncode != 0:
            raise RuntimeError("remote command failed (%d): %s\n%s" % (
                r.returncode, cmd, (r.stdout or b"").decode(errors="replace")))
        return (r.stdout or b"").decode(errors="replace")


def _md5(path):
    h = hashlib.md5()
    with open(path, "rb") as f:
        for c in iter(lambda: f.read(1 << 20), b""):
            h.update(c)
    return h.hexdigest()


def deploy(out, host, log=print):
    port = os.path.join(out, PORT_DIR)
    if not os.path.isdir(port):
        raise RuntimeError("no packaged port in %s (run mpbuild build first)" % out)
    r = Remote(host)
    log("== deploying to %s" % host)
    r.run("uname -m && test -d /media/fat")
    tmp = tempfile.NamedTemporaryFile(suffix=".tar", delete=False)
    tmp.close()
    with tarfile.open(tmp.name, "w") as t:
        t.add(port, arcname=PORT_DIR + ".new")
        t.add(os.path.join(out, "Scripts", SETUP_NAME), arcname="Scripts/" + SETUP_NAME)
        t.add(os.path.join(out, "Scripts", SETTINGS_NAME), arcname="Scripts/" + SETTINGS_NAME)
    with open(tmp.name, "rb") as f:
        data = f.read()
    os.unlink(tmp.name)
    d = "/media/fat/" + PORT_DIR
    r.run("rm -rf %s.new && cd /media/fat && tar xof -" % d, stdin=data)
    keep = " ".join(shlex.quote(k) for k in KEEP)
    r.run("set -e; d=%s; for k in %s; do if [ -e \"$d/$k\" ]; then rm -rf \"$d.new/$k\"; "
          "mkdir -p \"$(dirname \"$d.new/$k\")\"; cp -a \"$d/$k\" \"$d.new/$k\"; fi; done; "
          "rm -rf $d.prev; if [ -d $d ]; then mv $d $d.prev; fi; mv $d.new $d; sync" % (d, keep))
    want = {}
    for root, _, files in os.walk(port):
        for f in files:
            p = os.path.join(root, f)
            want[os.path.relpath(p, port)] = _md5(p)
    got = {}
    for line in r.run("cd %s && find . -type f -exec md5sum {} +" % d).splitlines():
        parts = line.split(None, 1)
        if len(parts) == 2:
            got[parts[1].strip()[2:]] = parts[0]
    kept = lambda k: any(k == p or k.startswith(p + "/") for p in KEEP)
    bad = [k for k, v in want.items() if not kept(k) and got.get(k) != v]
    if bad:
        raise RuntimeError("files differ on the board after copying: %s" % ", ".join(sorted(bad)[:10]))
    log("  %d files verified (md5) in %s" % (len(want), d))
    # the copy of the core that the menu entry with the button names loads (steps.core_copy): the
    # same as the new core, if the setup script has made one
    copy = shlex.quote("/media/fat/" + core_copy())
    new = shlex.quote("%s/core/%s.rbf" % (d, PORT_NAME))
    if r.run("if [ -f %s ]; then cp %s %s.new && mv -f %s.new %s && sync && echo updated; fi" % (
            copy, new, copy, copy, copy)).strip() == "updated":
        log("  updated the menu entry's copy of the core: /media/fat/%s" % core_copy())
    return r
