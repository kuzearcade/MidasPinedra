"""The package's setup script and the pinned SDK (no ROM or Midas needed)."""
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "tool"))
from mpbuild import steps, toolchain  # noqa: E402

REPO = steps.REPO

# the lines of the SDK's standalone/setup.sh that the packager sets (0.5.85 and later)
SDK_SETUP = "\n".join([
    "#!/bin/bash",
    "PORT_DIR=/media/fat/myport              # your port's folder",
    "CORE=myport/core/MyPort                 # your copy of the SDK's core",
    'MENU_DIR="/media/fat/_Other"            # a folder of MiSTer\'s menu',
    'SHORTCUTS=("My Port|My Port")           # file name|setname[|button names]',
    'mkdir -p "$MENU_DIR"',
])


def test_setup_gets_port_and_button_names():
    s = steps.setup_script(SDK_SETUP).split("\n")
    assert "PORT_DIR=/media/fat/midaspinedra" in s
    assert 'CORE="midaspinedra/core/MidasPinedra"' in s
    assert 'MENU_DIR="/media/fat/_Pinedra Ports"' in s
    line = next(l for l in s if l.startswith("SHORTCUTS="))
    m = re.fullmatch(r'SHORTCUTS=\("([^|]+)\|([^|]+)\|([^"]+)"\)', line)
    assert m and m.group(2) == steps.PORT_NAME
    names = m.group(3).split(",")
    # MiSTer's order A, B, X, Y, L, R, Select, Start, L2, R2, L3, R3 (our SDK request's order)
    assert names == ["A", "B", "C-Left", "C-Up", "L", "R", "-", "Start", "Z", "Z", "C-Down", "C-Right"]
    # the preset maps come before the menu entries
    assert s.index('mkdir -p "$MENU_DIR"') > next(i for i, l in enumerate(s) if "preset controller maps" in l)


def test_button_names_match_the_n64_layout():
    # the names say what the "MiSTer N64" layout does with each MiSTer button
    layout = open(os.path.join(REPO, "tool", "mpbuild", "mister_layouts.txt")).read()
    n64 = next(l for l in layout.split("\n") if l.startswith("MiSTer N64"))
    sdl = {"A": "a", "B": "b", "X": "x", "Y": "y", "L": "leftshoulder", "R": "rightshoulder",
           "Start": "start", "L2": "lefttrigger", "R2": "righttrigger", "L3": "leftstick", "R3": "rightstick"}
    game = {"A": "a", "B": "b", "C-Left": "c_left", "C-Up": "c_up", "L": "l", "R": "r", "Start": "start",
            "Z": "z", "C-Down": "c_down", "C-Right": "c_right"}
    for button, name in zip(steps.MISTER_BUTTONS, steps.BUTTON_NAMES):
        if name == "-":
            continue
        assert re.search(r"\b%s=[^;]*\b%s\b" % (game[name], sdl[button]), n64), (button, name)


def test_setup_refuses_a_template_without_its_lines():
    try:
        steps.setup_script("#!/bin/bash\nmkdir -p \"$MENU_DIR\"\n")
    except RuntimeError as e:
        assert "SHORTCUTS=" in str(e)
    else:
        raise AssertionError("no error")


def test_run_sh_keeps_the_core_copy_current():
    run = open(os.path.join(REPO, "package", "run.sh")).read()
    assert '"/media/fat/%s"' % steps.core_copy() in run
    assert "core/%s.rbf" % steps.PORT_NAME in run


def test_sdk_pin():
    sdk = toolchain.TOOLS["sdk"]
    v = re.search(r"driver-v(\d+\.\d+\.\d+)/pinedra-sdk-(\d+\.\d+\.\d+)\.tar\.gz$", sdk["url"])
    assert v and v.group(1) == v.group(2)
    assert sdk["dir"] == "pinedra-sdk-" + v.group(1)
    assert re.fullmatch(r"[0-9a-f]{64}", sdk["sha256"])
    # the refresh calls (pnd_gl_wait_before_refresh and friends) came with 0.5.89
    assert tuple(map(int, v.group(1).split("."))) >= (0, 5, 89)
