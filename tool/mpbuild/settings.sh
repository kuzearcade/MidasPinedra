#!/bin/bash
# MidasPinedra settings: a menu for midaspinedra/run.ini, for MiSTer's Scripts menu. Works with a
# keyboard, or a pad through MiSTer's pad-as-keys in scripts: up and down choose, Enter (A) picks,
# Esc (B) goes back. It changes only the lines of the settings it shows and keeps everything else
# in run.ini as it was. Changes apply the next time the game starts.
PORT_DIR=/media/fat/midaspinedra
INI=${MP_RUNINI:-$PORT_DIR/run.ini}
TITLE="MidasPinedra settings"
# Esc (a pad's B) answers at once: ncurses otherwise waits a second for an escape sequence.
export ESCDELAY=25

command -v dialog > /dev/null || { echo "This script needs dialog, which MiSTer's Linux has."; exit 1; }
[ -f "$INI" ] || { echo "No $INI: install MidasPinedra first."; exit 1; }

WORK=$(mktemp /tmp/mp_settings.XXXXXX) || exit 1
trap 'rm -f "$WORK"' EXIT
tr -d '\r' < "$INI" > "$WORK"
CHANGED=0

# The value in force: the last active KEY=VALUE line, as the shell that reads run.ini sees it
# (PND_CPU_MHZ unset is 1000, as run.sh takes it).
get() {
    local v
    v=$(awk -v k="$1" 'index($0, k "=") == 1 { v = substr($0, length(k) + 2) } END { print v }' "$WORK" |
        sed -e 's/^"\(.*\)"$/\1/' -e "s/^'\(.*\)'$/\1/")
    [ -z "$v" ] && [ "$1" = PND_CPU_MHZ ] && v=1000
    printf '%s\n' "$v"
}

# Sets KEY ($1) to VALUE ($2), or with VALUE empty comments it out (its default). The first active
# line takes the value and other active ones go; with none, the first "#KEY=" example line becomes
# it, or a new line goes at the end.
set_key() {
    local tmp
    tmp=$(mktemp /tmp/mp_settings.XXXXXX) || return
    awk -v k="$1" -v v="$2" '
        { lines[++n] = $0 }
        index($0, k "=") == 1 { has = 1 }
        index($0, "#" k "=") == 1 && !ex { ex = n }
        END {
            for (i = 1; i <= n; i++) {
                l = lines[i]
                if (index(l, k "=") == 1) {
                    if (v == "") print "#" l
                    else if (!done) { print k "=" v; done = 1 }
                    continue
                }
                if (!has && v != "" && i == ex) { print k "=" v; done = 1; continue }
                print l
            }
            if (v != "" && !done) print k "=" v
        }' "$WORK" > "$tmp" && cat "$tmp" > "$WORK"
    rm -f "$tmp"
    CHANGED=1
}

# The settings: KEY, the menu's name for it, then "value|label" pairs. An empty value means the
# line is commented out, the setting's own default.
MP_ITEMS=(
    "PAD_PROFILE|Controller|n64|N64 controller layout and styles|dualstick|Dual stick (PlayStation / Xbox pads)||The game's own Controls menu"
    "PAD_LOOK|Dual-stick look||Direct: turns at once|natural|Natural: the game's response, eases in"
    "PND_240P|15 kHz picture||480i interlaced|1|240p progressive (half the lines)"
    "PND_CPU_MHZ|CPU clock|1000|1000 MHz: steady 60 fps (default)|800|800 MHz: safe, heavy scenes below 60 fps|1200|1200 MHz: stronger overclock, fewer boards"
    "PND_HUD|Overlay||Off|1|Frame rate and frame times"
)

label_of() {   # setting $1: its name and the label of the value in force
    local IFS='|' f i val
    read -ra f <<< "$1"
    val=$(get "${f[0]}")
    for ((i = 2; i < ${#f[@]}; i += 2)); do
        if [ "${f[i]}" = "$val" ]; then printf '%-16s %s' "${f[1]}" "${f[i + 1]}"; return; fi
    done
    printf '%-16s %s' "${f[1]}" "$val (set by hand)"
}

choose() {     # the value menu for setting $1
    local IFS='|' f i t val pick def=1 tags=()
    read -ra f <<< "$1"
    val=$(get "${f[0]}")
    for ((i = 2; i < ${#f[@]}; i += 2)); do
        t=$(( i / 2 ))
        tags+=("$t" "${f[i + 1]}")
        [ "${f[i]}" = "$val" ] && def=$t
    done
    pick=$(dialog --backtitle "$TITLE" --title "${f[1]}" --default-item "$def" \
        --menu "Up/down to choose, Enter (A) to pick, Esc (B) to go back." 0 0 0 "${tags[@]}" \
        3>&1 1>&2 2>&3) || return
    set_key "${f[0]}" "${f[pick * 2]}"
}

save() {
    cp "$INI" "$INI.bak" && cat "$WORK" > "$INI" && sync
    clear
    echo "Saved $INI (the one before is run.ini.bak). It applies the next time the game starts."
}

last=1
while true; do
    items=()
    n=0
    for s in "${MP_ITEMS[@]}"; do
        n=$((n + 1))
        items+=("$n" "$(label_of "$s")")
    done
    items+=("s" "Save and exit" "q" "Exit without saving")
    pick=$(dialog --backtitle "$TITLE" --title "$TITLE" --default-item "$last" --cancel-label "Exit" \
        --menu "Settings in run.ini. They apply the next time the game starts." 0 0 0 "${items[@]}" \
        3>&1 1>&2 2>&3) || pick=q
    last=$pick
    case "$pick" in
        s)
            if [ "$CHANGED" = 1 ]; then save; else clear; echo "Nothing changed."; fi
            exit 0 ;;
        q)
            if [ "$CHANGED" = 1 ] && dialog --backtitle "$TITLE" --yesno "Save your changes?" 0 0; then
                save
            else
                clear; echo "Nothing saved."
            fi
            exit 0 ;;
        *)
            choose "${MP_ITEMS[pick - 1]}" ;;
    esac
done
