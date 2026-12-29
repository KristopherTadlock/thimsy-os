#!/usr/bin/env bash
# Puts our own first settings of Flycast and PPSSPP in the image, in place of
# GammaOS's archives (mods/emulator-settings/README.md says what they hold).
# GammaOS's ran the Dreamcast's processor at half speed, gave every PPSSPP
# the same network address, and carried its maker's caches and play history.
#
# The archives keep their names, and setup.sh's hooks unpack them as before.
# Setup runs again after a switch between Nano and Android mode, and those hooks
# then wrote over the user's settings and sent Flycast back from the card:
# ours unpack only for an app that has no settings yet. Nano corrects Flycast's
# clock once on an older install (mods/hotkeys/flycast.json).
#
# Usage: 26-emulator-settings.sh SYSTEM_DIR CACHE_DIR
set -euo pipefail

SYSTEM="$1"
MODS="$(cd "$(dirname "$0")" && pwd)"
source "$MODS/../scripts/modlib.sh"

if ! is_nano_base "$SYSTEM"; then
  echo "only on the 1.4.4 base; skipping"
  exit 0
fi

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
flycast="$(payload_path "$SYSTEM/etc" flycast)"
ppsspp="$(payload_path "$SYSTEM/etc" ppsspp)"

cat >"$work/hooks.sh" <<'EOF'
settings_flycast() {
    [ -e /data/data/com.flycast.emulator/shared_prefs/com.flycast.emulator_preferences.xml ] && return 0
    post_flycast
}

settings_ppsspp() {
    if [ -e /sdcard/PSP/SYSTEM/ppsspp.ini ] || [ -e /data/data/org.ppsspp.ppsspp/files/memstick_dir.txt ]; then
        # Setup may have been cut off between the settings and this.
        run appops set --uid org.ppsspp.ppsspp MANAGE_EXTERNAL_STORAGE allow
        return 0
    fi
    post_ppsspp
}
EOF
add_setup_functions "$SYSTEM" "$work/hooks.sh"
apps_list "$SYSTEM" hook com.flycast.emulator settings_flycast
apps_list "$SYSTEM" hook org.ppsspp.ppsspp settings_ppsspp

for app in flycast ppsspp; do
  pack="${!app}"
  python3 -I "$MODS/../scripts/emulator_settings.py" "$MODS/emulator-settings/$app" "$app" "$work/$app.tar"
  if payload_to_tar "$pack" "$work/old.tar" && cmp -s "$work/$app.tar" "$work/old.tar"; then
    echo "$app already has our settings"
    continue
  fi
  tar_to_payload "$work/$app.tar" "$work/${pack##*/}"
  write_through "$work/${pack##*/}" "$pack"
  echo "$app starts with our own settings"
done
