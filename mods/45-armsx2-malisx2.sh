#!/usr/bin/env bash
# Pre-installs the MaliSX2 driver in ARMSX2 and selects it with the Vulkan
# renderer, so it's active on first launch. Runs after 40-added-apps.sh.
#
# ARMSX2 2.9.2 takes the plain "customDriverId" and "renderer" preferences
# into its settings once, at its first start (ConfigStore.loadGlobal), and
# lists a driver from files/drivers/<id> with a meta.json. All its settings
# are in the same ARMSX2.xml, so setup writes it only when ARMSX2 has none:
# a re-run or an install updated from an earlier build keeps them.
#
# 45-dolphin-malisx2.sh does the same for Dolphin, and 47-hakux-folder.sh
# lists it in hakuX's GPU driver screen. Dolphin 2609-197 loads custom
# drivers when /dev/kgsl-3d0 (Adreno) or /dev/mali0 (Mali) exists (upstream
# a8fc326a6), 2609-382 on any GPU (847ac88a9f); the stable 2609a and 2609b
# releases need Adreno.
#
# Usage: 45-armsx2-malisx2.sh SYSTEM_DIR CACHE_DIR
set -euo pipefail

SYSTEM="$1"
ETC="$SYSTEM/etc"
SETUP="$SYSTEM/bin/setup.sh"
DRIVER_ZIP="malisx2-0.7.1.zip"
# The folder name ARMSX2 gives this release when it downloads it itself.
DRIVER_ID="armsx2libmali-v0.7.1-malisx2-0.7.1-11f03ca291"
PACK="armsx2-malisx2.tar.gz"
work="$(realpath -m "$2")/armsx2-malisx2"
source "$(dirname "$0")/../scripts/modlib.sh"

if is_nano_base "$SYSTEM"; then
  installed() { sudo grep -q '^[^#][^|]*|com\.armsx2|' "$ETC/gammaos/apps.list"; }
else
  installed() { sudo grep -q '^pm install /system/etc/ARMSX2-.*\.apk$' "$SETUP"; }
fi
if ! installed || [[ ! -f "$ETC/$DRIVER_ZIP" ]]; then
  echo "ARMSX2 or $DRIVER_ZIP isn't in added-apps.txt; skipping"
  exit 0
fi

app="data/data/com.armsx2"
rm -rf "$work"
mkdir -p "$work"
# The setup lines come first: when setup.sh already has them, this mod ran on
# the image before.
if is_nano_base "$SYSTEM"; then
  setup_lines="$work/hook.sh"
  cat >"$setup_lines" <<EOF
post_armsx2() {
    # Only when ARMSX2 has no settings yet: they are all in ARMSX2.xml, so a re-run keeps them.
    [ -e /$app/shared_prefs/ARMSX2.xml ] && return 0
    step "Setting up the MaliSX2 driver in ARMSX2."
    tar -xzf /system/etc/$PACK -C / && own_app_data com.armsx2 && \\
        restorecon -RD /$app/files /$app/shared_prefs
}
EOF
else
  setup_lines="$work/setup-steps.sh"
  cat >"$setup_lines" <<EOF
if [ ! -e /$app/shared_prefs/ARMSX2.xml ]; then
echo "Setting up the MaliSX2 driver in ARMSX2."
launcheruser=\$(stat -c "%U" /$app) && \\
launchergroup=\$(stat -c "%G" /$app) && \\
tar -xzf /system/etc/$PACK -C / && \\
chown -R \$launcheruser:\$launchergroup /$app/files /$app/shared_prefs && \\
restorecon -RD /$app/files /$app/shared_prefs
fi

EOF
fi
if setup_has "$SYSTEM" "$setup_lines"; then
  rm -rf "$work"
  echo "ARMSX2 already starts with MaliSX2; left as it is"
  exit 0
fi

mkdir -p "$work/tree/$app/files/drivers/$DRIVER_ID/cache" "$work/tree/$app/shared_prefs"
unzip -q "$ETC/$DRIVER_ZIP" meta.json libvulkan_malisx2.so -d "$work/tree/$app/files/drivers/$DRIVER_ID"
# ARMSX2 copies these plain preferences into its settings on first launch.
cat >"$work/tree/$app/shared_prefs/ARMSX2.xml" <<EOF
<?xml version='1.0' encoding='utf-8' standalone='yes' ?>
<map>
    <string name="customDriverId">$DRIVER_ID</string>
    <string name="renderer">vulkan</string>
</map>
EOF
find "$work/tree" -type d -exec chmod 771 {} +
find "$work/tree" -type f -exec chmod 660 {} +
# Only the app's own folders: entries for data/ or data/data/ would reset
# those directories' owner and mode when extracted.
(cd "$work/tree" && tar -czf "$work/$PACK" --owner=0 --group=0 "$app/files" "$app/shared_prefs")

install_system_file "$work/$PACK" "$ETC/$PACK"

if is_nano_base "$SYSTEM"; then
  add_setup_functions "$SYSTEM" "$setup_lines"
  apps_list "$SYSTEM" hook com.armsx2 post_armsx2
else
  sudo awk -v steps="$setup_lines" -v marker="$(setup_marker "$setup_lines")" '
    { print }
    /^pm install \/system\/etc\/ARMSX2-.*\.apk$/ { print ""; print marker; while ((getline line < steps) > 0) print line }
  ' "$SETUP" >"$work/setup.sh"
  write_through "$work/setup.sh" "$SETUP"
fi
rm -rf "$work"
echo "ARMSX2 will start with MaliSX2 ($DRIVER_ID) and the Vulkan renderer"
