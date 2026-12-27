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

# joey64_write FILE: FILE made from stdin, whole or not at all, mode 0660. It is written under another name beside
# it, put on the storage, then renamed: a file cut short by a power cut would count as the user's own for good, and
# the file system writes a file's data later than its name. Never through a link: the other name is removed first
# and made new. fsync is toybox's and BusyBox's; only where there is none is everything synced instead, as sync
# does not say when a write failed: an fsync that fails (a failing card) means the file is not whole.
joey64_write() {
    local tmp="$1.thimsy-seed"
    rm -f "$tmp"
    if (set -C; cat >"$tmp") && chmod 0660 "$tmp" &&
        if command -v fsync >/dev/null 2>&1; then fsync "$tmp"; else sync; fi &&
        mv -f "$tmp" "$1"; then
        return 0
    fi
    rm -f "$tmp"
    return 1
}

# One N64 player on a device, by position (A on the bottom button, B on the left, Z on L2, the C buttons on the
# right stick): joey64_player DEVICE_JSON [,] (the comma of every player but the last, which may be left out under
# `set -u` too).
joey64_player() {
    cat <<PLAYER
  {
   "device": $1,
   "buttons": {
    "A": "k96", "B": "k99", "Z": "k104", "Start": "k108", "L": "k102", "R": "k103",
    "DUp": "k19", "DDown": "k20", "DLeft": "k21", "DRight": "k22",
    "CUp": "a14-", "CDown": "a14+", "CLeft": "a11-", "CRight": "a11+"
   },
   "stick": "LeftStick"
  }${2-}
PLAYER
}

# joey64_controls DIR PLAYERS. Each controls file is written only when it is missing (padmerge56 M6): a partial
# state (one file already there, from Nano or an interrupted run) must not leave the others missing for ever, and
# an existing file is never overwritten. toggleface.done goes only with an all.json this wrote: it suppresses
# Joey64's face-swap fix for the position-only set below, and must not suppress it for a set someone else wrote.
# It goes first, so a run cut short between the two never leaves the set without it. False when a file could not
# be written (a full disk).
# PLAYERS is what players the build has:
#   slots    players 1-4 on Thimsy Players 1-4 by descriptor (player_slots_plan.md section 15.7), and
#            connecting.json asking Never: Android, whose gammapad has those devices.
#   padd     the same on Linux, whose thimsy-padd has them as "Thimsy Gamepad" and "Thimsy Player 2" to 4. Joey64's
#            Linux descriptor is SDL's GUID (bus, vendor, product, version): one identity, 0006 5448:0001, with the
#            player's number as the version (docs/linux/DECISIONS.md OA-86, CU-PLAYERS57-2).
joey64_controls() {
    local dir=$1 players=$2
    if [ ! -e "$dir/all.json" ]; then
        if [ ! -e "$dir/toggleface.done" ]; then
            printf 1 | joey64_write "$dir/toggleface.done" || return 1
        fi
        {
            printf '{\n "version": 1,\n "players": [\n'
            case $players in
            slots)
                joey64_player '{"kind": "pad", "descriptor": "13295b2d080291d8e751f037f844c0226cd17f35", "name": "Thimsy Player 1"}' ,
                joey64_player '{"kind": "pad", "descriptor": "63a73400230e9f5a500c46059b938258c80a3140", "name": "Thimsy Player 2"}' ,
                joey64_player '{"kind": "pad", "descriptor": "ebaf89b91a42c95a85e2ae083dfe15080a16ed49", "name": "Thimsy Player 3"}' ,
                joey64_player '{"kind": "pad", "descriptor": "70f9eb3877ee4ad33378289473a93ebe27780933", "name": "Thimsy Player 4"}'
                ;;
            padd)
                joey64_player '{"kind": "pad", "descriptor": "sdl:06000000485400000100000001000000", "name": "Thimsy Gamepad"}' ,
                joey64_player '{"kind": "pad", "descriptor": "sdl:06000000485400000100000002000000", "name": "Thimsy Player 2"}' ,
                joey64_player '{"kind": "pad", "descriptor": "sdl:06000000485400000100000003000000", "name": "Thimsy Player 3"}' ,
                joey64_player '{"kind": "pad", "descriptor": "sdl:06000000485400000100000004000000", "name": "Thimsy Player 4"}'
                ;;
            esac
            printf ' ]\n}\n'
        } | joey64_write "$dir/all.json" || return 1
    fi
    if [ ! -e "$dir/hotkeys.json" ]; then
        joey64_write "$dir/hotkeys.json" <<'HOTKEYS' || return 1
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
    fi
    if [ ! -e "$dir/connecting.json" ]; then
        printf '{\n "ask": "Never"\n}\n' | joey64_write "$dir/connecting.json" || return 1
    fi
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
