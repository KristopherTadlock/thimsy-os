#!/usr/bin/env bash
# Replaces a Dolphin signed with another key (upstream's, which Thimsy shipped up to 2609-197) with
# the image's Dolphin, built from source by tools/dolphin and signed with Thimsy's key, keeping all
# of Dolphin's data: Android does not update an app from an APK signed with another key. The setup
# code is mods/dolphin-replace.hook, which says what it does and why it is safe to cut off.
# Runs after 40-added-apps.sh (Dolphin's APK) and 45-dolphin-malisx2.sh: on the 1.4.4 base it
# becomes Dolphin's post-install hook, running first and then the hook that was there
# (post_dolphin, MaliSX2); on 1.2 its lines go right after Dolphin's install line, before the
# MaliSX2 lines.
#
# Setup runs on a fresh install and again at a switch between Nano and Android mode; an Update
# install does not run it (TODO.md, "Dolphin from source": the boot-time run is for the AOSP
# side).
#
# Usage: 45-replace-dolphin.sh SYSTEM_DIR CACHE_DIR
set -euo pipefail

SYSTEM="$1"
ETC="$SYSTEM/etc"
SETUP="$SYSTEM/bin/setup.sh"
MODS="$(cd "$(dirname "$0")" && pwd)"
PKG="org.dolphinemu.dolphinemu"
work="$(realpath -m "$2")/dolphin-replace"
source "$MODS/../scripts/modlib.sh"

nano=0
is_nano_base "$SYSTEM" && nano=1
if ((nano)); then
  entry="$(sudo grep "^[^#][^|]*|${PKG//./\\.}|" "$ETC/gammaos/apps.list" || true)"
  apk="$(cut -d'|' -f3 <<<"$entry")"
  previous="$(cut -d'|' -f5 <<<"$entry" | tr -d '\r')"
else
  apk="$(sudo sed -n 's#^pm install \(/system/etc/dolphin-.*\.apk\)$#\1#p' "$SETUP" | head -n 1)"
fi
if [[ ! "$apk" =~ ^/system/etc/dolphin-[A-Za-z0-9._-]+\.apk$ ]]; then
  echo "Dolphin isn't installed by setup (added-apps.txt); skipping"
  exit 0
fi
if [[ ! -f "$SYSTEM${apk#/system}" ]]; then
  echo "$apk is not in the image; run 40-added-apps.sh first" >&2
  exit 1
fi

rm -rf "$work"
mkdir -p "$work"
steps="$work/dolphin-replace.sh"
sed "s#^DOLPHIN_REPLACE_APK=@APK@\$#DOLPHIN_REPLACE_APK=$apk#" "$MODS/dolphin-replace.hook" >"$steps"
grep -qx "DOLPHIN_REPLACE_APK=$apk" "$steps" || { echo "dolphin-replace.hook has no DOLPHIN_REPLACE_APK=@APK@ line" >&2; exit 1; }
if ((nano)); then
  if [[ "$previous" == post_dolphin_replace ]]; then
    echo "Dolphin's hook is already post_dolphin_replace; left as it is"
    rm -rf "$work"
    exit 0
  fi
  [[ -z "$previous" || "$previous" =~ ^[a-z_][a-z0-9_]*$ ]] || { echo "Dolphin's hook in apps.list is not a function name: $previous" >&2; exit 1; }
  # Dolphin's new user id is the owner the next hook gives its files (own_app_data).
  cat >>"$steps" <<EOF

post_dolphin_replace() {
    dolphin_replace
    APP_U=\$(stat -c %U /data/data/$PKG 2>/dev/null)
    APP_G=\$(stat -c %G /data/data/$PKG 2>/dev/null)
${previous:+    $previous
}}
EOF
else
  printf '\ndolphin_replace\n' >>"$steps"
fi
if setup_has "$SYSTEM" "$steps"; then
  rm -rf "$work"
  echo "Dolphin is already replaced by setup when its key differs; left as it is"
  exit 0
fi
if ((nano)); then
  add_setup_functions "$SYSTEM" "$steps"
  apps_list "$SYSTEM" hook "$PKG" post_dolphin_replace
else
  sudo awk -v steps="$steps" -v marker="$(setup_marker "$steps")" -v line="pm install $apk" '
    { print }
    $0 == line && !done { print ""; print marker; while ((getline l < steps) > 0) print l; done = 1 }
  ' "$SETUP" >"$work/setup.sh"
  write_through "$work/setup.sh" "$SETUP"
fi
rm -rf "$work"
echo "Setup replaces a Dolphin signed with another key by $apk, keeping its data"
