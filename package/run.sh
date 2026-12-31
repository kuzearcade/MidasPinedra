#!/bin/sh
# Started by launcher.sh when MiSTer loads the MidasPinedra core.
cd "$(dirname "$0")" || exit 1
export LD_LIBRARY_PATH="$PWD/lib"
# Settings the player can change live in run.ini (KEY=VALUE lines, shell syntax).
# set -a exports every setting, so the PND_ ones reach the game (the SDK's driver reads them).
if [ -f run.ini ]; then set -a; . ./run.ini; set +a; fi
# No PND_WAKE_KB: with it at 16 the SDK 0.5.83 driver thread deadlocked against merged draws
# (stage 41, frame ~500), and it saves under 1 us a draw.
# The game draws 640x480: the core shows it as 480p, or as 480i / 240p at 15 kHz.
export PND_MODE="${PND_MODE:-640x480}"

# CPU clock: PND_CPU_MHZ in run.ini (the settings menu sets it), 1000 when it is not set: what a
# steady 60 fps needs.
export PND_CPU_MHZ="${PND_CPU_MHZ:-1000}"

# The menu entry with the game's button names (an arcade-kind .mra the setup script writes) loads a
# copy of the core from "_Pinedra Ports/cores", where MiSTer looks for such an entry's core. Keep the
# copy the same as this port's core, so that an update reaches it (from the next start on; until then
# the new driver runs on the older core, which it supports).
C="/media/fat/_Pinedra Ports/cores/MidasPinedra.rbf"
if [ -f "$C" ] && ! cmp -s core/MidasPinedra.rbf "$C"; then
    cp core/MidasPinedra.rbf "$C.new" && mv -f "$C.new" "$C"
fi

# Preset controller maps for pads that have none yet (also done by the setup script); a player's
# own map stays. MiSTer reads them at the next start of the game.
if [ -d inputs ]; then
    mkdir -p /media/fat/config/inputs
    for m in inputs/*.map; do
        [ -f "$m" ] && [ ! -e "/media/fat/config/inputs/${m##*/}" ] && cp "$m" /media/fat/config/inputs/
    done
fi

# Controller profile (run.ini PAD_PROFILE): dualstick or n64 puts that layout on every pad as it
# connects (gamecontrollerdefault.txt: "MiSTer Dual Stick", "MiSTer N64"); unset keeps what the
# game's own Options menu chose. PAD_LOOK: direct turns the view straight from the right stick,
# natural through the game's own stick response, which eases in (the dualstick default is direct).
case "$PAD_PROFILE" in
    dualstick) export MP_PAD_LAYOUT="MiSTer Dual Stick"; PAD_LOOK=${PAD_LOOK:-direct} ;;
    n64) export MP_PAD_LAYOUT="MiSTer N64" ;;
    "") ;;
    *) echo "midaspinedra: PAD_PROFILE=$PAD_PROFILE is not dualstick or n64; using the game's own choice" >&2 ;;
esac
[ "$PAD_LOOK" = direct ] && export GE_PADLOOK=direct
exec ./ProjectMidas "$@" > /tmp/midaspinedra.log 2>&1
