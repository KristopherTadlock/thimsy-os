#!/usr/bin/env bash
# Updates the emulators GammaOS Next installs on first boot from /system/etc.
#
# Usage: 10-update-emulators.sh SYSTEM_DIR CACHE_DIR
#   SYSTEM_DIR  the mounted image's /system directory
#   CACHE_DIR   where downloads are kept between builds
set -euo pipefail

SYSTEM="$1"
CACHE="$(realpath -m "$2")/emulators"
ETC="$SYSTEM/etc"
MODS="$(cd "$(dirname "$0")" && pwd)"
source "$MODS/../scripts/modlib.sh"

# name|url|sha256|file name in /system/etc|file it replaces (a pattern)
# A sha256 of PENDING stops the build before any download (an APK not hashed yet).
# PPSSPP 2.0's APK comes from the project's own site: org.ppsspp.ppsspp, versionCode
# 200000000, versionName v2.0, 47073352 bytes, arm64-v8a included.
APKS=(
  "RetroArch 1.22.2|https://buildbot.libretro.com/stable/1.22.2/android/RetroArch_aarch64.apk|7bd5d208dfe93cc8e2ea6c04608948ce1a045980f160a58ca2d0993aa20ad213|RetroArch_aarch64.apk|RetroArch_aarch64.apk"
  "Flycast 2.7|https://github.com/flyinghead/flycast/releases/download/v2.7/flycast-2.7.apk|1ac54d77b8283f6d58d077396d0916ec12c15b7e4ada9d957836a64590756c00|flycast-release.apk|flycast-release.apk"
  "PPSSPP 2.0|https://www.ppsspp.org/files/2_0/ppsspp.apk|a7595823673b1808c497876a27f814ac9344f564f6bd33dfe9edc2280aa0dba8|ppsspp_2.0.apk|ppsspp_*.apk"
)

# RetroArch cores and their assets have no stable releases; this takes the
# buildbot's nightlies, the same files RetroArch's online updater uses, pinned
# in retroarch-cores.lock by scripts/refresh_cores.sh. REFRESH_CORES=1 runs it
# first, to take the current ones; ALLOW_BUNDLED_CORES=1 lets a core, or the
# cores' info files, that can't be downloaded as locked keep the base image's copy.
LOCK="$MODS/retroarch-cores.lock"
# The same nightlies as a Thimsy image shipped them, unpacked: file, the locked zip's sha256, and
# the unpacked file's own. The buildbot drops a nightly once it builds the next, so a machine
# without the zips takes these instead (scripts/shipped_cores.sh puts them in the cache). A line
# counts only while its zip is the lock's.
SHIPPED="$MODS/retroarch-cores-shipped.lock"
RA_DATA="data/data/com.retroarch.aarch64"
# C-BIOS (2-clause BSD), the free MSX BIOS: blueMSX runs MSX cartridge games
# with it when no MSX BIOS was installed. Disk games still need the real one.
CBIOS_URL="https://downloads.sourceforge.net/project/cbios/cbios/0.29/cbios-0.29a.zip"
CBIOS_SHA256="c585a2f4a10b397e460a95043d59ac79cf4442fbb45a6e14a1e27ef9febaed73"

mkdir -p "$CACHE"

for entry in "${APKS[@]}"; do
  IFS='|' read -r name url sha file old <<<"$entry"
  [[ "$sha" != PENDING ]] || { echo "$name has no sha256 yet: hash the APK from $url and put it in APKS" >&2; exit 1; }
  fetch_checked "$url" "$sha" "$CACHE/$file"
  matches=("$ETC"/$old)
  [[ ${#matches[@]} == 1 && -f "${matches[0]}" ]] || { echo "no single $old in $ETC" >&2; exit 1; }
  old="${matches[0]##*/}"
  if [[ "$file" != "$old" ]]; then
    sudo mv "$ETC/$old" "$ETC/$file"
    if is_nano_base "$SYSTEM"; then
      apps_list "$SYSTEM" source "/system/etc/$old" "/system/etc/$file"
    else
      sudo sed "s#/system/etc/$old#/system/etc/$file#g" "$SYSTEM/bin/setup.sh" >"$CACHE/setup.sh"
      write_through "$CACHE/setup.sh" "$SYSTEM/bin/setup.sh"
    fi
  fi
  write_through "$CACHE/$file" "$ETC/$file"
  echo "updated $name"
done

work="$CACHE/retroarch"
rm -rf "$work"
mkdir -p "$work/tree" "$work/cores"
pack="$(payload_path "$ETC" retroarch)"
payload_to_tar "$pack" "$work/in.tar"
# setup.sh chowns these files after extracting them, so ownership is not kept.
tar -xpf "$work/in.tar" --no-same-owner -C "$work/tree"

if [[ "${REFRESH_CORES:-}" == 1 ]]; then
  bash "$MODS/../scripts/refresh_cores.sh" "$2"
fi
[[ -f "$LOCK" ]] || {
  echo "no $LOCK: run scripts/refresh_cores.sh (or the build with REFRESH_CORES=1) to pin the buildbot's current cores" >&2
  exit 1
}
cores_dir="$work/tree/$RA_DATA/cores"
mapfile -t wanted < <(wanted_cores "$MODS/retroarch-cores.txt")
((${#wanted[@]})) || { echo "retroarch-cores.txt lists no cores" >&2; exit 1; }
if ! diff <(printf '%s.zip\n' "${wanted[@]}" | sort) \
    <(awk '!/^#/ && $1 ~ /_libretro_android\.so\.zip$/ { print $1 }' "$LOCK" | sort) >/dev/null; then
  echo "retroarch-cores.txt and $LOCK list different cores: run scripts/refresh_cores.sh" >&2
  exit 1
fi
for so in "$cores_dir"/*_libretro_android.so; do
  if ! printf '%s\n' "${wanted[@]}" | grep -qxF "$(basename "$so")"; then
    rm "$so"
  fi
done

# Copies the locked file NAME to OUT: from the cache, or downloaded and checked
# against the lock. Fails when it can't.
fetch_locked() {
  local name="$1" out="$2" sha url cached
  read -r sha url < <(awk -v f="$name" '$1 == f { print $2, $3 }' "$LOCK") || true
  [[ -n "$url" ]] || { echo "$name has no download in $LOCK" >&2; return 1; }
  cached="$CACHE/buildbot/$sha"
  if ! has_sha256 "$sha" "$cached"; then
    mkdir -p "$CACHE/buildbot"
    buildbot_get "$url" "$cached.download" || return 1
    if ! echo "$sha  $cached.download" | sha256sum -c --quiet; then
      rm -f "$cached.download"
      echo "$url is no longer the file in $LOCK: run scripts/refresh_cores.sh" >&2
      return 1
    fi
    mv "$cached.download" "$cached"
  fi
  cp "$cached" "$out"
}

# Copies what NAME unpacks to (a core's .so, info.zip's files as a tar) to OUT, from a Thimsy image's
# own copy in the cache, checked against $SHIPPED. Fails when the locked zip is cached whole (it is used
# then), when there is no copy, or when the copy isn't of the locked zip.
shipped_copy() {
  local name="$1" out="$2" zip sha
  zip="$(awk -v f="$name" '$1 == f { print $2 }' "$LOCK")"
  [[ -f "$SHIPPED" && -n "$zip" ]] || return 1
  # A damaged zip doesn't count: the buildbot may no longer have the nightly to replace it with.
  ! has_sha256 "$zip" "$CACHE/buildbot/$zip" || return 1
  sha="$(awk -v f="$name" -v z="$zip" '$1 == f && $2 == z { print $3 }' "$SHIPPED")"
  [[ -n "$sha" && -f "$CACHE/shipped/$sha" ]] || return 1
  echo "$sha  $CACHE/shipped/$sha" | sha256sum -c --quiet || return 1
  cp "$CACHE/shipped/$sha" "$out"
}

updated=0
kept_cores=()   # arcade or not: the cores kept from the base under ALLOW_BUNDLED_CORES (download failed)
for core in "${wanted[@]}"; do
  so="$cores_dir/$core"
  if [[ "$(awk -v f="$core.zip" '$1 == f { print $2 }' "$LOCK")" == bundled ]]; then
    [[ -f "$so" ]] || { echo "unknown core ${core%_libretro_android.so}" >&2; exit 1; }
    echo "kept ${core%_libretro_android.so} (not on buildbot)"
    continue
  fi
  if shipped_copy "$core.zip" "$work/cores/$core"; then
    install -m 600 "$work/cores/$core" "$so"
    updated=$((updated + 1))
    continue
  fi
  if ! fetch_locked "$core.zip" "$work/cores/$core.zip"; then
    if [[ "${ALLOW_BUNDLED_CORES:-}" != 1 || ! -f "$so" ]]; then
      echo "failed to get ${core%_libretro_android.so} (ALLOW_BUNDLED_CORES=1 keeps the base's copy)" >&2
      exit 1
    fi
    echo "WARNING: kept bundled ${core%_libretro_android.so} (download failed)" >&2
    kept_cores+=("${core%_libretro_android.so}")
    continue
  fi
  unzip -p "$work/cores/$core.zip" "$core" >"$work/cores/$core"
  install -m 600 "$work/cores/$core" "$so"
  updated=$((updated + 1))
done
echo "shipping ${#wanted[@]} RetroArch cores, $updated updated to the $(sed -n 's/^# nightlies of //p' "$LOCK") nightlies"

# The drift guard (arcade_controls_plan.md §9): the Button Map's arcade tables (mods/buttonmap-arcade)
# hold each shipped arcade core's button positions and names for the core zip they were made from.
# A table whose #lockSha256 is not the lock's (REFRESH_CORES=1 rewrites the lock: regenerate the tables),
# or whose #soSize (#soSha256) is not the shipped .so's, fails the build; ALLOW_STALE=1 ships it
# anyway, with a warning. A core kept from the base under ALLOW_BUNDLED_CORES (--kept) is the base's
# own build, not the lock's: its size only warns. Only the Nano base installs the tables (mod 51).
if is_nano_base "$SYSTEM"; then
  shipped_cores="$(printf '%s\n' "${wanted[@]}" | sed 's/_libretro_android\.so$//' | paste -sd, -)"
  kept_list="$(printf '%s\n' ${kept_cores[@]+"${kept_cores[@]}"} | paste -sd, -)"
  python3 -I "$MODS/../scripts/check_arcade_tables.py" "$LOCK" "$MODS/buttonmap-arcade" \
    --cores "$cores_dir" --shipped "$shipped_cores" --kept "$kept_list"
fi

# RetroArch's Quick Menu > Controls shows the running core's own button names (FinalBurn Neo's and
# MAME 2003-Plus's; libretro MAME sends "A", "B" ... for every game, arcade_controls_plan.md §15.3)
# only with input_descriptor_label_show on, its default. Thimsy's MAME names wrapper core
# (tools/arcade-core-wrap) is a documented option that the image does not ship (owner, 2026-12-02).
ra_cfg="$work/tree/sdcard/Android/data/com.retroarch.aarch64/files/retroarch.cfg"
if grep -qE '^input_descriptor_label_show *= *"?false' "$ra_cfg" 2>/dev/null; then
  echo "$ra_cfg turns input_descriptor_label_show off: RetroArch would show no core's button names" >&2
  exit 1
fi

# What GammaOS's own console left in the pack: its play times and empty histories, a runtime cache of
# another device, and an index of other core info than ours. RetroArch and Android make them again.
rm -rf "$work/tree/$RA_DATA"/{cache,info/core_info.cache} "$work/tree/sdcard/RetroArch/playlists"/{logs,builtin}

core_info="updated RetroArch core info"
if shipped_copy info.zip "$work/info.tar"; then
  mkdir -p "$work/tree/$RA_DATA/info"
  tar -xf "$work/info.tar" --no-same-owner -C "$work/tree/$RA_DATA/info"
elif fetch_locked info.zip "$work/info.zip"; then
  unzip -oq "$work/info.zip" -d "$work/tree/$RA_DATA/info"
elif [[ "${ALLOW_BUNDLED_CORES:-}" == 1 && -n "$(find "$work/tree/$RA_DATA/info" -name '*.info' -print -quit)" ]]; then
  echo "WARNING: kept the base's RetroArch core info (download failed)" >&2
  core_info="kept the base's RetroArch core info"
else
  echo "failed to get RetroArch's core info (ALLOW_BUNDLED_CORES=1 keeps the base's copy)" >&2
  exit 1
fi
# The PPSSPP core's assets are only kept, refreshed, when that core ships.
rm -rf "$work/tree/sdcard/RetroArch/system/PPSSPP"
if [[ -f "$cores_dir/ppsspp_libretro_android.so" ]]; then
  fetch_locked PPSSPP.zip "$work/ppsspp.zip"
  unzip -oq "$work/ppsspp.zip" -d "$work/tree/sdcard/RetroArch/system"
  echo "$core_info and updated the PPSSPP core's assets"
else
  echo "$core_info; removed the PPSSPP core's assets (core not shipped)"
fi

# RetroArch's ScummVM core isn't shipped. On the 1.4.4 base its settings list
# Beneath a Steel Sky from the ROM pack's folder, as the ScummVM app's do
# (46-scummvm-game.sh), so the game runs once RetroArch's online updater
# downloads the core (the game carries its own sky.cpt; the core's themes and
# other engines' data come from the updater's Core System Files Downloader).
sv_ini="$work/tree/sdcard/RetroArch/system/scummvm.ini"
if is_nano_base "$SYSTEM" && [[ ! -e "$sv_ini" ]]; then
  cat >"$sv_ini" <<'EOF'
[sky]
description=Beneath a Steel Sky (CD/DOS/English)
engineid=sky
gameid=sky
extra=CD
language=en
platform=pc
path=/storage/emulated/0/ROMs/scummvm/Beneath a Steel Sky
EOF
  echo "listed Beneath a Steel Sky in the ScummVM core's settings"
fi

# D1 (arcade_controls_plan.md §6.3): libretro MAME's per-game button profiles are on in a new
# image, so Street Fighter's punches sit on Y X L1 and Neo Geo games use the NEOGEO mini layout,
# as the Button Map overlay shows them. An install that already has a MAME.opt is changed once by
# Nano (NanoHotkeys provision). Only the 1.4.4 base has the overlay that explains it.
mame_opt="$work/tree/sdcard/RetroArch/config/MAME/MAME.opt"
if is_nano_base "$SYSTEM"; then
  python3 -I "$MODS/../scripts/mame_opt.py" "$mame_opt"
fi

# blueMSX's Auto machine falls back to these three when there is no "MSX2+"
# machine, for every game but a disk. Each folder gets its ROMs, laid out as the
# release's configs/blueMSX/README.txt says, and the license.
fetch_checked "$CBIOS_URL" "$CBIOS_SHA256" "$CACHE/cbios-0.29a.zip"
rm -rf "$work/cbios"
unzip -q "$CACHE/cbios-0.29a.zip" -d "$work/cbios"
cb="$work/cbios/cbios-0.29a"
machines="$work/tree/sdcard/RetroArch/system/Machines"
for m in "MSX:msx1" "MSX2:msx2" "MSX2+:msx2+"; do
  dir="$machines/${m%%:*} - C-BIOS" gen="${m#*:}"
  mkdir -p "$dir"
  install -m 644 "$cb/configs/blueMSX/${m%%:*} - C-BIOS/config.ini" "$cb/roms/cbios_main_$gen.rom" \
    "$cb/roms/cbios_logo_$gen.rom" "$dir/"
  [[ "$gen" == msx1 ]] || install -m 644 "$cb/roms/cbios_sub.rom" "$dir/"
  [[ "$gen" != msx2+ ]] || install -m 644 "$cb/roms/cbios_music.rom" "$dir/"
  install -m 644 "$cb/doc/cbios.txt" "$dir/C-BIOS license.txt"
done
rm -rf "$work/cbios"
echo "added C-BIOS 0.29a for blueMSX"

# The built-in controller reports its face buttons by position
# (27-controller-layout.sh), so its RetroArch profile and player 1 binds, set
# for the buttons' print, swap A/B and X/Y back to the RetroPad's positions.
python3 -I - "$work/tree/$RA_DATA/autoconfig/android/retrogame_joypad.cfg" \
  "$work/tree/sdcard/Android/data/com.retroarch.aarch64/files/retroarch.cfg" <<'PY'
import re, sys
# Android key codes: BUTTON_A 96, BUTTON_B 97, BUTTON_X 99, BUTTON_Y 100.
by_print = {"a": "96", "b": "97", "x": "99", "y": "100"}
by_position = {"a": "97", "b": "96", "x": "100", "y": "99"}
for path, prefix in zip(sys.argv[1:], ("input_", "input_player1_")):
    text = open(path).read()
    pattern = r'^(%s([abxy])_btn = ")(\d+)(")' % prefix
    binds = {m.group(2): m.group(3) for m in re.finditer(pattern, text, flags=re.M)}
    if len(re.findall(pattern, text, flags=re.M)) != 4 or len(binds) != 4:
        sys.exit("%s: %d face-button binds, expected 4" % (path, len(binds)))
    if binds == by_position:
        print("%s: face buttons already by position" % path)
        continue
    if binds != by_print:
        sys.exit("%s: unexpected face-button binds %s" % (path, binds))
    text = re.sub(pattern, lambda m: m.group(1) + by_position[m.group(2)] + m.group(4), text, flags=re.M)
    open(path, "w").write(text)
PY

# The built-in controller's triggers are axes only, as an Xbox controller's
# (xbox_triggers_plan.md): the trigger keys (L2 104, R2 105) never come. Player
# binds pinned to them go to "nul", so the pad's autoconfig decides (the stock
# "Xbox Wireless Controller 2020.cfg": L2 +6, R2 +7; the raw pad's
# retrogame_joypad.cfg keeps 104/105 for gammapad off), and any other bind on
# them with no axis bind (Select + L2 / R2, load and save state) moves to the
# axis, +6 or +7. Nano moves them once on an install that has them
# (NanoTriggerPins.cpp, the same rule).
python3 -I - "$work/tree/sdcard/Android/data/com.retroarch.aarch64/files/retroarch.cfg" <<'PY'
import os, re, sys
path = sys.argv[1]
with open(path, newline="") as f:
    lines = f.read().splitlines(keepends=True)
kv = re.compile(r'^\s*([^=#;\s][^=]*?)\s*=\s*"?(.*?)"?\s*$')
def parse(line):
    m = kv.match(line.rstrip("\r\n"))
    return (m.group(1), m.group(2)) if m else (None, None)
at = {}
for i, line in enumerate(lines):
    k = parse(line)[0]
    if k is not None and k not in at:
        at[k] = i
moved, inserts = 0, []
for i, line in enumerate(lines):
    k, v = parse(line)
    if k is None or v not in ("104", "105") or len(k) <= 10 or not (k.startswith("input_") and k.endswith("_btn")):
        continue
    base = k[:-4]
    ak = base + "_axis"
    if ak in at and parse(lines[at[ak]])[1] not in ("", "nul"):
        continue   # an axis bind of its own
    eol = line[len(line.rstrip("\r\n")):]
    lines[i] = f'{k} = "nul"' + (eol or "\n")
    moved += 1
    player = re.match(r"^input_player\d+_(.+)$", base)
    if player and (player.group(1), v) in (("l2", "104"), ("r2", "105")):
        continue
    axis = f'{ak} = "{"+6" if v == "104" else "+7"}"'
    if ak in at:
        j = at[ak]
        lines[j] = axis + lines[j][len(lines[j].rstrip("\r\n")):]
    else:
        inserts.append((i + 1, axis + eol))
for pos, line in reversed(inserts):
    lines.insert(pos, line)
name = os.path.basename(path)
if moved:
    with open(path, "w", newline="") as f:
        f.write("".join(lines))
    print("%s: %d trigger key binds moved to the trigger axes" % (name, moved))
else:
    print("%s: no trigger key binds" % name)
PY

# Player slots (player_slots_plan.md section 15.1.2): the shipped cfg
# reserves players 1-8 for Thimsy Players 1-8 by name (type 1, Preferred, so
# with Controller Enable off the built-in pad stays player 1), allows 8
# users, gives players 2-8 player 1's analog D-pad mode, and turns the
# disconnect workaround on so a re-created slot device is recovered by name
# onto its old port. Existing installs get the same keys once from Nano
# (mods/hotkeys/retroarch.json, onceIfDefault). No hotkey or menu key is
# touched here (the next step has them), all_users_control_menu stays as
# shipped (req 10), and input_playerN_joypad_index is left to RetroArch's
# exit save.
python3 -I - "$work/tree/sdcard/Android/data/com.retroarch.aarch64/files/retroarch.cfg" <<'PYEOF'
import re, sys
path = sys.argv[1]
with open(path, newline="") as f:
    lines = f.read().splitlines(keepends=True)
want = {}
for n in range(1, 9):
    want["input_player%d_reserved_device" % n] = "Thimsy Player %d" % n
    want["input_player%d_device_reservation_type" % n] = "1"
for n in range(2, 9):
    want["input_player%d_analog_dpad_mode" % n] = "1"
want["input_max_users"] = "8"
want["android_input_disconnect_workaround"] = "true"
# Tolerant line parsing (M7), as the trigger-pin block above: any spacing
# around '=', quoted or unquoted values and trailing space/comment all
# count as the key, so no duplicate is appended beside a stale spelling.
# The first occurrence is rewritten in place (its line ending kept), later
# duplicates of a wanted key are dropped, missing keys are appended.
kv = re.compile(r'^\s*([^=#;\s][^=]*?)\s*=\s*"?([^"\r\n]*?)"?\s*(?:#.*)?$')
seen = set()
out = []
for line in lines:
    m = kv.match(line.rstrip("\r\n"))
    key = m.group(1).strip() if m else None
    if key in want:
        if key in seen:
            continue
        seen.add(key)
        eol = line[len(line.rstrip("\r\n")):] or "\n"
        out.append('%s = "%s"%s' % (key, want[key], eol))
    else:
        out.append(line)
for key, value in want.items():
    if key not in seen:
        if out and not out[-1].endswith("\n"):
            out[-1] += "\n"
        out.append('%s = "%s"\n' % (key, value))
with open(path, "w", newline="") as f:
    f.write("".join(out))
print("retroarch.cfg: players 1-8 reserved for Thimsy Players 1-8")
PYEOF

# RetroArch's menu opens with L1 + R1 + Start + Select, as on Linux (the owner,
# 2026-12-27; docs/linux/DECISIONS.md CU-ARCD-RA-MENU-3). It cannot while
# Select is RetroArch's hotkey button, so that button and every pad hotkey it
# guards are taken out together: with the hotkey button gone each would fire on
# its own button in a game. Start + Select + R1, L1, R2 and L2 are Thimsy's own.
# After the trigger step above, which moves two of those hotkeys to the axes.
# Existing installs get the same once from Nano (NanoRaConfig.cpp
# raMenuComboOnce).
python3 -I "$MODS/../scripts/ra_menu_combo.py" \
  "$work/tree/sdcard/Android/data/com.retroarch.aarch64/files/retroarch.cfg"

# The slots' autoconfig profile (mods/retroarch/Thimsy Player.cfg): players
# 1-8 by name, each alt with the same VID/PID (1118/2835; the name
# differs) so it out-scores the stock Xbox
# profile, Select fixed to 109, and no menu or hotkey bind, as the stock
# profile has none. Existing installs get it once from Nano (onceFile).
mkdir -p "$work/tree/$RA_DATA/autoconfig/android"
install -m 600 "$MODS/retroarch/Thimsy Player.cfg" \
  "$work/tree/$RA_DATA/autoconfig/android/Thimsy Player.cfg"
echo "added the Thimsy Player autoconfig profile"

# The payload's app folder already holds what the APK bundles, and the core info
# files pinned above: marked as extracted for this APK, RetroArch's first start
# from its icon doesn't extract the APK's assets over them.
python3 -I "$MODS/../scripts/ra_bundle_version.py" "$CACHE/RetroArch_aarch64.apk" \
  "$work/tree/sdcard/Android/data/com.retroarch.aarch64/files/retroarch.cfg"

# RetroArch's copies of the 4:3 and 8:7 Cropped shaders.
install -m 600 -t "$work/tree/$RA_DATA/shaders/shaders_slang" "$MODS"/retroarch-shaders/rg_cube_{4_3,8_7}_cropped.slang{,p}
echo "added the rg_cube_4_3_cropped and rg_cube_8_7_cropped shaders"

# Repack the same top-level paths as the original, so no entries for data/ or
# sdcard/ themselves are added; root would apply their owner and mode on extract.
tar -tf "$work/in.tar" | python3 -I "$MODS/../scripts/tar_roots.py" >"$work/roots"
# C-BIOS is new to the payload: its folder is added if no path above takes it in.
c="sdcard/RetroArch/system/Machines"
while [[ "$c" == */* ]] && ! grep -qxF "$c" "$work/roots"; do c="${c%/*}"; done
grep -qxF "$c" "$work/roots" || grep -q '^sdcard/RetroArch/system/Machines/' "$work/roots" ||
  echo "sdcard/RetroArch/system/Machines" >>"$work/roots"
# So is the ScummVM core's settings file.
if [[ -e "$sv_ini" ]]; then
  c="sdcard/RetroArch/system/scummvm.ini"
  while [[ "$c" == */* ]] && ! grep -qxF "$c" "$work/roots"; do c="${c%/*}"; done
  grep -qxF "$c" "$work/roots" || echo "sdcard/RetroArch/system/scummvm.ini" >>"$work/roots"
fi
# So is MAME's core options file.
if [[ -e "$mame_opt" ]]; then
  c="sdcard/RetroArch/config/MAME/MAME.opt"
  while [[ "$c" == */* ]] && ! grep -qxF "$c" "$work/roots"; do c="${c%/*}"; done
  grep -qxF "$c" "$work/roots" || echo "sdcard/RetroArch/config/MAME/MAME.opt" >>"$work/roots"
fi
# So is the Thimsy Player autoconfig profile.
c="$RA_DATA/autoconfig/android/Thimsy Player.cfg"
while [[ "$c" == */* ]] && ! grep -qxF "$c" "$work/roots"; do c="${c%/*}"; done
grep -qxF "$c" "$work/roots" || grep -q "^$RA_DATA/autoconfig/android/Thimsy Player.cfg" "$work/roots" ||
  echo "$RA_DATA/autoconfig/android/Thimsy Player.cfg" >>"$work/roots"
(cd "$work/tree" && tar -cpf "$work/out.tar" --owner=u0_a188:10188 --group=u0_a188:10188 -T "$work/roots")
tar_to_payload "$work/out.tar" "$work/${pack##*/}"
echo "${pack##*/}: $(stat -c %s "$pack") -> $(stat -c %s "$work/${pack##*/}") bytes"
write_through "$work/${pack##*/}" "$pack"
rm -rf "$work"
