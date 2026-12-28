#!/usr/bin/env bash
# Pre-installs the MaliSX2 driver in Dolphin and selects it with the Vulkan
# video backend, so a new Dolphin starts on them. Runs after 40-added-apps.sh.
#
# Dolphin (2609-197, 2609-382) keeps one custom driver, unzipped in its files/GPUDrivers/
# Extracted (GpuDriverHelper.installDriver), and loads the library GFX.ini's
# [Settings] DriverLibName names (the driver's meta.json libraryName) when
# /dev/mali0 exists. Its video backend is Dolphin.ini's [Core] GFXBackend,
# OpenGL by default on Android. Both files are in its user folder,
# Android/data/org.dolphinemu.dolphinemu/files/Config.
#
# Only Dolphin's untouched defaults change, so a setup re-run or an install
# updated from an earlier build keeps the user's choices: a driver the user
# installed or picked stays (picking the system driver writes an empty
# DriverLibName), as does a video backend the user picked. A Config folder
# moved to a microSD card is left alone, and so is Dolphin on a device without
# a Mali GPU (no /dev/mali0).
#
# Usage: 45-dolphin-malisx2.sh SYSTEM_DIR CACHE_DIR
set -euo pipefail

SYSTEM="$1"
ETC="$SYSTEM/etc"
SETUP="$SYSTEM/bin/setup.sh"
PKG="org.dolphinemu.dolphinemu"
DRIVER_ZIP="malisx2-0.7.1.zip"
PACK="dolphin-malisx2.tar.gz"
work="$(realpath -m "$2")/dolphin-malisx2"
source "$(dirname "$0")/../scripts/modlib.sh"

if is_nano_base "$SYSTEM"; then
  installed() { sudo grep -q "^[^#][^|]*|${PKG//./\\.}|" "$ETC/gammaos/apps.list"; }
else
  installed() { sudo grep -q '^pm install /system/etc/dolphin-.*\.apk$' "$SETUP"; }
fi
if ! installed || [[ ! -f "$ETC/$DRIVER_ZIP" ]]; then
  echo "Dolphin or $DRIVER_ZIP isn't in added-apps.txt; skipping"
  exit 0
fi

# Dolphin takes a driver only with a meta.json it can read (schema 1, these
# fields and no others, an Android version it runs on) and selects the library
# that names.
lib="$(unzip -p "$ETC/$DRIVER_ZIP" meta.json | python3 -I -c '
import json, re, sys
m = json.load(sys.stdin)
keys = {"schemaVersion", "name", "author", "packageVersion", "vendor", "driverVersion", "minApi", "description",
        "libraryName"}
if m.get("schemaVersion") != 1 or set(m) != keys or not isinstance(m["minApi"], int) or m["minApi"] > 34:
    sys.exit("meta.json is not a driver Dolphin installs on Android 14: %s" % sorted(m))
if not re.fullmatch(r"[A-Za-z0-9._-]+\.so", m["libraryName"]):
    sys.exit("meta.json names no library: %r" % m["libraryName"])
print(m["libraryName"])
')"

app="data/data/$PKG"
cfg="/sdcard/Android/data/$PKG/files/Config"
drv="/$app/files/GPUDrivers/Extracted"
rm -rf "$work"
mkdir -p "$work"
# The setup lines come first: when setup.sh already has them, this mod ran on
# the image before. On 1.4.4 they are the post-install hook; 1.2 runs them
# after Dolphin's install. Usage: setup_lines FUNCTION LOG OWN, where LOG and
# OWN are the base's way to write to the setup log and to give Dolphin its files.
setup_lines() {
  cat <<EOF
# Whether Dolphin's INI file FILE sets KEY, in any section.
dolphin_ini_has() {
    grep -qi "^[[:space:]]*\$2[[:space:]]*=" "\$1" 2>/dev/null
}

# Adds KEY = VALUE to [SECTION] of Dolphin's INI file FILE, making the file if need be. A write that
# fails (storage full) leaves FILE as it was.
dolphin_ini_add() {
    local file=\$1 section=\$2 line added=0
    mkdir -p "\${file%/*}" || return 1
    {
        if [ -f "\$file" ]; then
            while IFS= read -r line || [ -n "\$line" ]; do
                printf '%s\n' "\$line" || return 1
                if [ \$added = 0 ] && [ "\$line" = "[\$section]" ]; then
                    printf '%s = %s\n' "\$3" "\$4" || return 1
                    added=1
                fi
            done <"\$file"
        fi
        [ \$added = 1 ] || printf '[%s]\n%s = %s\n' "\$section" "\$3" "\$4"
    } >"\$file.thimsy" && mv "\$file.thimsy" "\$file"
}

$1() {
    local u g undo
    # MaliSX2 drives Mali GPUs only: Dolphin keeps its own defaults on others.
    [ -e /dev/mali0 ] || return 0
    # Folders moved to a microSD card: the user's own setup.
    [ -L $cfg ] && return 0
    u=\$(stat -c %U /$app) && g=\$(stat -c %G /$app) || return 1
    # Only on the system driver Dolphin starts with: none picked, and no driver installed but
    # setup's own MaliSX2, left unpicked by a run that failed or was cut off.
    if ! dolphin_ini_has $cfg/GFX.ini DriverLibName && { [ ! -e $drv/meta.json ] || \\
            grep -q "\"libraryName\"[[:space:]]*:[[:space:]]*\"$lib\"" $drv/meta.json; }; then
        $2 "Setting up the MaliSX2 driver in Dolphin."
        # What the pack adds, removed if a step fails: the next setup run then tries again, and
        # Dolphin does not list a driver GFX.ini does not pick.
        undo="$drv/*"
        [ -d $drv ] || undo=$drv
        [ -d ${drv%/*} ] || undo=${drv%/*}
        [ -d /$app/files ] || undo=/$app/files
        if ! { tar -xzf /system/etc/$PACK -C / && $3 && restorecon -RD /$app/files && \\
                dolphin_ini_add $cfg/GFX.ini Settings DriverLibName $lib; }; then
            rm -rf \$undo
            $2 "warning: MaliSX2 was not set up in Dolphin; the next setup run tries again."
        fi
    fi
    dolphin_ini_has $cfg/Dolphin.ini GFXBackend || dolphin_ini_add $cfg/Dolphin.ini Core GFXBackend Vulkan
    # Owned as GammaOS's setup owns RetroArch's Android/data folder, with the mode vold gives an
    # app's own folders there, as Nano's BIOS installer does: setup's umask is 077.
    chown "\$u:ext_data_rw" ${cfg%/*/*} ${cfg%/*} $cfg $cfg/Dolphin.ini $cfg/GFX.ini 2>/dev/null
    chmod 2770 ${cfg%/*/*} ${cfg%/*} $cfg 2>/dev/null
    chmod 660 $cfg/Dolphin.ini $cfg/GFX.ini 2>/dev/null
    return 0
}
EOF
}
if is_nano_base "$SYSTEM"; then
  setup_lines="$work/hook.sh"
  setup_lines post_dolphin step "own_app_data $PKG" >"$setup_lines"
else
  setup_lines="$work/setup-steps.sh"
  { setup_lines dolphin_malisx2 echo "chown -R \$u:\$g /$app/files"; printf 'dolphin_malisx2\n\n'; } >"$setup_lines"
fi
if setup_has "$SYSTEM" "$setup_lines"; then
  rm -rf "$work"
  echo "Dolphin already starts with MaliSX2; left as it is"
  exit 0
fi

mkdir -p "$work/tree$drv"
unzip -q "$ETC/$DRIVER_ZIP" meta.json "$lib" -d "$work/tree$drv"
find "$work/tree" -type d -exec chmod 771 {} +
find "$work/tree" -type f -exec chmod 660 {} +
# Only the app's own folders: entries for data/ or data/data/ would reset
# those directories' owner and mode when extracted.
(cd "$work/tree" && tar -czf "$work/$PACK" --owner=0 --group=0 "$app/files")

install_system_file "$work/$PACK" "$ETC/$PACK"

if is_nano_base "$SYSTEM"; then
  add_setup_functions "$SYSTEM" "$setup_lines"
  apps_list "$SYSTEM" hook "$PKG" post_dolphin
else
  sudo awk -v steps="$setup_lines" -v marker="$(setup_marker "$setup_lines")" '
    { print }
    /^pm install \/system\/etc\/dolphin-.*\.apk$/ { print ""; print marker; while ((getline line < steps) > 0) print line }
  ' "$SETUP" >"$work/setup.sh"
  write_through "$work/setup.sh" "$SETUP"
fi
rm -rf "$work"
echo "Dolphin will start with MaliSX2 ($lib) and the Vulkan video backend"
