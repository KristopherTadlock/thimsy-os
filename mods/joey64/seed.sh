# Joey64's first-run seed, shared by Android and Linux (CU-JOEY64-LINUX-4): the writers of the files Joey64's
# shared core reads on both builds, and the guard that keeps them off a used profile.
# SPDX-License-Identifier: Apache-2.0
#
# Sourced, never run: Android's mods/49-joey64-first-run.sh puts this file before mods/joey64-first-run.hook in
# setup.sh (the hook keeps Android's folder grants, content:// URIs, data_folder.xml, owners and labels); Linux's
# /usr/share/thimsy/joey64/joey64-run (linux/package/joey64) sources it as the game's user before Joey64's first
# start and adds the games drive's plain paths. POSIX sh with `local`, which Android's setup shell and the
# image's BusyBox ash both run. What the files hold and why: mods/joey64-first-run.hook's header.

# One byte, written as it is: the number is decimal.
joey64_byte() {
    printf "\\$(printf '%03o' "$1")"
}

# How many bytes the length of a thing N bytes long takes (a protobuf varint below 16384).
joey64_vlen() {
    if [ "$1" -lt 128 ]; then echo 1; else echo 2; fi
}

joey64_varint() {
    if [ "$1" -lt 128 ]; then
        joey64_byte "$1"
    else
        joey64_byte $(($1 % 128 + 128))
        joey64_byte $(($1 / 128))
    fi
}

# One DataStore preference: joey64_pb_put KEY bool|str|set VALUE (the value of a bool is ignored: true; it may
# be left out, also under the `set -u` Linux's joey64-run runs with).
# A map entry is field 1 of the file: its key (field 1) and its Value (field 2).
joey64_pb_put() {
    local key=$1 kind=$2 s=${3-} n vs inner=0 body
    n=${#s}
    case $kind in
        bool) vs=2 ;;
        str) vs=$((1 + $(joey64_vlen $n) + n)) ;;
        set) inner=$((1 + $(joey64_vlen $n) + n)); vs=$((1 + $(joey64_vlen $inner) + inner)) ;;
        *) return 1 ;;
    esac
    body=$((2 + ${#key} + 1 + $(joey64_vlen $vs) + vs))
    joey64_byte 10; joey64_varint $body
    joey64_byte 10; joey64_byte ${#key}; printf '%s' "$key"
    joey64_byte 18; joey64_varint $vs
    case $kind in
        bool) joey64_byte 8; joey64_byte 1 ;;
        str) joey64_byte 42; joey64_varint $n; printf '%s' "$s" ;;   # field 5, string
        set) joey64_byte 50; joey64_varint $inner; joey64_byte 10; joey64_varint $n; printf '%s' "$s" ;;   # field 6, a StringSet
    esac
}

joey64_controls() {
    local dir=$1
    cat >"$dir/all.json" <<'CONTROLS'
{
 "version": 1,
 "players": [
  {
   "device": {"kind": "builtin"},
   "buttons": {
    "A": "k96", "B": "k99", "Z": "k104", "Start": "k108", "L": "k102", "R": "k103",
    "DUp": "k19", "DDown": "k20", "DLeft": "k21", "DRight": "k22",
    "CUp": "a14-", "CDown": "a14+", "CLeft": "a11-", "CRight": "a11+"
   },
   "stick": "LeftStick"
  }
 ]
}
CONTROLS
    cat >"$dir/hotkeys.json" <<'HOTKEYS'
{
 "version": 5,
 "button": 109,
 "ffMode": "Toggle",
 "ffSpeed": 400,
 "quitTo": "Exit",
 "slowMode": "Toggle",
 "slowSpeed": 50,
 "rewindOn": false,
 "rewindSeconds": 60,
 "rewindEvery": 2,
 "keys": {
  "Save": 132, "Load": 134, "NextSlot": 22, "PrevSlot": 21, "VolumeUp": 19, "VolumeDown": 20,
  "Mute": -1, "UpscaleUp": -1, "UpscaleDown": -1, "NextShader": -1, "ShaderToggle": -1,
  "PauseMenu": 4, "Pause": -1, "FrameAdvance": -1, "FastForward": 136, "SlowMotion": -1,
  "Rewind": 104, "Screenshot": -1, "Stats": 99, "Achievements": -1, "UndoLoad": -1, "UndoSave": -1,
  "Turbo": -1, "DPadSwap": -1, "GameShark": -1, "Reset": -1, "Quit": 138
 },
 "alone": ["Save", "Load", "PauseMenu", "FastForward", "Quit"]
}
HOTKEYS
    printf 1 >"$dir/toggleface.done"
}

# joey64_seed_guard DATASTORE WARN PATH...: true when a first-run seed may write. False, with nothing said, for a
# used profile (Joey64 has written its launcher DataStore; a used profile is never touched); false, with WARN
# called with the reason, when any PATH is a link or is there and is neither a file nor a folder (a FIFO, a
# device): the seed never writes through one, and the first run is left to Joey64 (review51). WARN is the
# caller's reporter: Android's setup passes step, Linux's joey64-run its logger.
joey64_seed_guard() {
    local ds=$1 warn=$2 p
    shift 2
    [ -e "$ds" ] && return 1
    for p in "$@"; do
        if [ -L "$p" ]; then
            "$warn" "warning: $p is a link; Joey64's first run is left to it."
            return 1
        fi
        if [ -e "$p" ] && [ ! -f "$p" ] && [ ! -d "$p" ]; then
            "$warn" "warning: $p is not a file or a folder; Joey64's first run is left to it."
            return 1
        fi
    done
    return 0
}
