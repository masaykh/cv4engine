#!/bin/bash
# play.sh - starts cv4engine on Linux (EXPERIMENTAL) with the game that is installed here.
#   ./play.sh                               Ashes of Erebus if installed, else Beyond the Sword
#   ./play.sh bts                           Beyond the Sword without a mod
#   ./play.sh "Rhye's and Fall of Civilization"     a folder of Beyond the Sword/Mods
#   ./play.sh /path/to/a/mod/folder         a mod that lies somewhere else
# More words after that go to the program (see PLAY.md).
#
# Two programs work together: cv4_engine, a Linux program (window, drawing, sound), and
# cv4_modhost.exe, a Windows program that runs under Wine because it loads the game's and
# the mod's own Windows files. Nothing of the game is in this package: its folder is
# looked for in CIV4_DIR, then in the Steam libraries.
set -u
here=$(dirname "$(readlink -f "$0")")
name="Sid Meier's Civilization IV Beyond the Sword"
has() { [ -f "$1/Beyond the Sword/msvcr71.dll" ] && [ -d "$1/Beyond the Sword/Assets" ]; }

if [ -z "${CIV4_DIR:-}" ] && [ -f "$here/game_folder.txt" ]; then CIV4_DIR=$(head -n 1 "$here/game_folder.txt"); fi
if [ -z "${CIV4_DIR:-}" ] || ! has "$CIV4_DIR"; then
    CIV4_DIR=
    for steam in "$HOME/.steam/steam" "$HOME/.local/share/Steam" "$HOME/.steam/root" \
                 "$HOME/.var/app/com.valvesoftware.Steam/.local/share/Steam" "$HOME/snap/steam/common/.local/share/Steam"; do
        [ -d "$steam/steamapps" ] || continue
        libs=("$steam")
        if [ -f "$steam/steamapps/libraryfolders.vdf" ]; then
            while IFS= read -r l; do libs+=("$l"); done < <(sed -n 's/^[[:space:]]*"path"[[:space:]]*"\(.*\)"[[:space:]]*$/\1/p' "$steam/steamapps/libraryfolders.vdf")
        fi
        for l in "${libs[@]}"; do
            if has "$l/steamapps/common/$name"; then CIV4_DIR="$l/steamapps/common/$name"; break 2; fi
        done
    done
fi
if [ -z "$CIV4_DIR" ]; then
    echo "Civilization IV: Beyond the Sword was not found."
    echo "Name its folder, the one that contains \"Beyond the Sword\", once:"
    echo "    echo \"/path/to/$name\" > \"$here/game_folder.txt\""
    echo "or for one start:  CIV4_DIR=\"/path/to/$name\" $0"
    echo "(Steam installs the Windows game on Linux when Proton is switched on for it.)"
    exit 1
fi
if ! command -v wine > /dev/null; then
    echo "Wine was not found. It is needed for the game's own Windows files (the rules of the game and of mods)."
    echo "Install it with your system's packages, with its 32-bit part: on Ubuntu"
    echo "    sudo dpkg --add-architecture i386 && sudo apt update && sudo apt install wine wine32:i386"
    exit 1
fi

export WINEPREFIX=${WINEPREFIX:-$HOME/.local/share/cv4engine/wine}
export WINEDEBUG=${WINEDEBUG:--all}
if [ ! -d "$WINEPREFIX" ]; then
    echo "First start: making Wine's folder in $WINEPREFIX (a minute)..."
    mkdir -p "$(dirname "$WINEPREFIX")"
    wineboot -i > /dev/null 2>&1
fi
bts=$(winepath -w "$CIV4_DIR/Beyond the Sword")
# The rules, Python 2.4 and the C runtime are the game's own files.
export WINEPATH="$bts${WINEPATH:+;$WINEPATH}"
export CIV4_DIR=$(winepath -w "$CIV4_DIR")

args=()
if [ $# -gt 0 ] && [ "${1#-}" = "$1" ]; then
    if [ "$1" = bts ] || [ "$1" = BTS ]; then args=(--root "$bts")
    elif [ -d "$1" ]; then args=(--root "$(winepath -w "$(readlink -f "$1")")")
    elif [ -d "$(winepath -u "$bts")/Mods/$1" ]; then args=(--root "$bts\\Mods\\$1")
    else echo "There is no mod folder \"$1\" in Beyond the Sword/Mods."; exit 1
    fi
    shift
fi
cd "$here"
echo "Starting. The first start of a large mod takes a minute or more; messages are in cv4_modhost.log and cv4_engine.log here."
exec wine "$(winepath -w "$here/cv4_modhost.exe")" "${args[@]}" "$@"
