#!/usr/bin/env bash
# Makes MaliSX2 (added-apps.txt) Azahar's Vulkan driver on a Mali GPU, so Azahar
# starts on it (owner 2026-12-18: "azahar should default to the malisx2
# driver"). Runs after 40-added-apps.sh.
#
# Azahar 2127.1.1 has no driver setting: it loads the driver its GPU driver
# screen unpacked into files/gpu_driver (every entry of the zip; meta.json's
# libraryName is the library), and the system driver when that folder is
# empty (GpuDriverHelper.kt: initializeDriverParameters, installCustomDriver*,
# installDefaultDriver). Its default renderer on Android is Vulkan, which is
# what the driver is for (Nano's DS sharp-bilinear option switches it to
# OpenGL, which uses the system's GL driver). So setup unpacks MaliSX2's zip
# there as that screen does. The screen's list is the zips in Azahar's user
# folder's gpu_drivers, a folder Azahar's own setup picks, and Azahar's screen
# closes Azahar when the driver in use is not listed (DriverViewModel): the zip
# goes into the usual user folder (/sdcard/azahar/gpu_drivers), Nano lists it
# in another one before each Azahar launch, and it is in /sdcard/GPU Drivers/.
#
# Only while Azahar has no driver of its own and setup never did it before
# (files/.thimsy_gpu_driver, written last): a driver the user picked, or the
# system driver picked after, stays. Clearing Azahar's data clears the mark,
# so the next setup run sets MaliSX2 again. 1.4.4 (Nano) base only: it is
# Azahar's post-install hook in apps.list.
#
# Usage: 45-azahar-malisx2.sh SYSTEM_DIR CACHE_DIR
set -euo pipefail

SYSTEM="$1"
ETC="$SYSTEM/etc"
MODS="$(cd "$(dirname "$0")" && pwd)"
PKG="org.azahar_emu.azahar"
DRIVER_ZIP="malisx2-0.7.1.zip"
PACK="azahar-malisx2.tar.gz"
work="$(realpath -m "$2")/azahar-malisx2"
source "$MODS/../scripts/modlib.sh"

if ! is_nano_base "$SYSTEM"; then
  echo "Azahar gets MaliSX2 only on the 1.4.4 base; skipping"
  exit 0
fi
if ! sudo grep -q "^[^#][^|]*|${PKG//./\\.}|" "$ETC/gammaos/apps.list" || [[ ! -f "$ETC/$DRIVER_ZIP" ]]; then
  echo "Azahar or $DRIVER_ZIP isn't in added-apps.txt; skipping"
  exit 0
fi

# Azahar reads meta.json's name (a driver without one is refused) and loads the
# library libraryName names, from the folder the zip was unpacked into.
unzip -p "$ETC/$DRIVER_ZIP" meta.json | python3 -I -c '
import json, re, sys
m = json.load(sys.stdin)
if not isinstance(m.get("name"), str) or not m["name"]:
    sys.exit("meta.json has no name: Azahar would refuse the driver")
if not isinstance(m.get("minApi"), int) or m["minApi"] > 34:
    sys.exit("meta.json is not for Android 14: %r" % m.get("minApi"))
if not re.fullmatch(r"[A-Za-z0-9._-]+\.so", m.get("libraryName", "")):
    sys.exit("meta.json names no library: %r" % m.get("libraryName"))
' || exit 1
lib="$(unzip -p "$ETC/$DRIVER_ZIP" meta.json | python3 -I -c 'import json, sys; print(json.load(sys.stdin)["libraryName"])')"
unzip -l "$ETC/$DRIVER_ZIP" | awk '{ print $4 }' | grep -qx "$lib" || { echo "$DRIVER_ZIP lacks $lib" >&2; exit 1; }

app="data/data/$PKG"
rm -rf "$work"
mkdir -p "$work"
setup_lines="$work/hook.sh"
cat >"$setup_lines" <<EOF
# MaliSX2 as Azahar's Vulkan driver on a Mali GPU: unpacked where Azahar's GPU driver screen puts the
# driver in use. Not when Azahar has a driver other than setup's own unfinished MaliSX2, or setup did
# this before (.thimsy_gpu_driver, written last): the user's choice stays.
post_azahar() {
    local drv=/$app/files/gpu_driver mark=/$app/files/.thimsy_gpu_driver user=/sdcard/azahar a
    [ -e /dev/mali0 ] || return 0
    [ -e \$mark ] && return 0
    if [ -n "\$(ls -A \$drv 2>/dev/null)" ] && [ "\$(cat \$drv/.thimsy_package 2>/dev/null)" != $DRIVER_ZIP ]; then
        return 0
    fi
    step "Setting up the MaliSX2 driver in Azahar."
    # What this step makes, removed if a step fails: the next setup run then tries again, and
    # Azahar is not left with root's folders it cannot write.
    a=\$drv
    [ -d /$app/files ] || a=/$app/files
    if tar -xzf /system/etc/$PACK -C / && own_app_data $PKG && restorecon -RD /$app/files && \\
        echo $DRIVER_ZIP >\$mark && own_app_data $PKG && restorecon \$mark; then
        # In its driver screen's list too (shared storage, written through /sdcard, which gives it
        # storage's own owner and label): Azahar's screen closes Azahar when the driver in use is not in
        # its list (2127.1.1 DriverViewModel). /sdcard/azahar is the usual user folder; for another one
        # Nano lists it before each Azahar launch (NanoDsLayoutApply azaharDriverListed).
        if [ ! -e \$user/gpu_drivers/$DRIVER_ZIP ]; then
            mkdir -p \$user/gpu_drivers && cp /system/etc/$DRIVER_ZIP \$user/gpu_drivers/ || true
        fi
        return 0
    fi
    rm -rf \$a \$mark
    step "warning: MaliSX2 was not set up in Azahar; the next setup run tries again."
    return 1
}
EOF
if setup_has "$SYSTEM" "$setup_lines"; then
  rm -rf "$work"
  echo "Azahar already gets MaliSX2; left as it is"
  exit 0
fi

# As GpuDriverHelper.installCustomDriverPartial leaves it: every entry of the
# zip, plus .thimsy_package naming the zip (setup's own, so a cut-off run is
# finished and a driver the user picked is not touched; Azahar deletes the
# whole folder when another driver is picked). Setup's mark is not in it:
# setup writes that once every other step is done.
drv="$work/driver/$app/files/gpu_driver"
mkdir -p "$drv"
unzip -q "$ETC/$DRIVER_ZIP" -d "$drv"
printf '%s' "$DRIVER_ZIP" >"$drv/.thimsy_package"
find "$work/driver/$app/files" -type d -exec chmod 771 {} +
find "$work/driver/$app/files" -type f -exec chmod 660 {} +
(cd "$work/driver" && tar -czf "$work/$PACK" --owner=0 --group=0 "$app/files")
install_system_file "$work/$PACK" "$ETC/$PACK"
apps_list "$SYSTEM" hook "$PKG" post_azahar
add_setup_functions "$SYSTEM" "$setup_lines"
rm -rf "$work"
echo "Azahar will start with MaliSX2 ($DRIVER_ZIP) on a Mali GPU"
