#!/usr/bin/env bash
# Answers Brave's first-run questions before its first launch, so it opens straight
# to a usable browser: no welcome or analytics pages, no notification dialog, no
# Rewards or rating promos, and sites cannot ask for location, camera, microphone
# or notifications (the user can still allow a site later in Brave's settings).
# The setup code is mods/brave-first-run.hook, which says what it sets and why.
# It runs only for a Brave with no settings or Local State yet, so a used profile
# is never touched. Runs after 15-update-apps.sh, which puts Brave in the lists.
#
# On the 1.4.4 base it is Brave's post-install hook (post_brave); on 1.2 the same
# functions run right after Brave's pm install line. Not on Fulguris (no such
# prompts to answer), and nothing for Linux: Brave is Android only.
#
# Usage: 16-brave-first-run.sh SYSTEM_DIR CACHE_DIR
set -euo pipefail

SYSTEM="$1"
ETC="$SYSTEM/etc"
SETUP="$SYSTEM/bin/setup.sh"
MODS="$(cd "$(dirname "$0")" && pwd)"
work="$(realpath -m "$2")/brave-first-run"
source "$MODS/../scripts/modlib.sh"

nano=0
is_nano_base "$SYSTEM" && nano=1
if ((nano)); then
  sudo grep -q '^[^#][^|]*|com\.brave\.browser|' "$ETC/gammaos/apps.list" || { echo "Brave isn't in apps.list; run 15-update-apps.sh first" >&2; exit 1; }
else
  sudo grep -q '^pm install /system/etc/Brave_.*\.apk$' "$SETUP" || { echo "setup.sh has no Brave install line; run 15-update-apps.sh first" >&2; exit 1; }
fi

rm -rf "$work"
mkdir -p "$work"
steps="$work/brave-first-run.sh"
cp "$MODS/brave-first-run.hook" "$steps"
if ((!nano)); then
  # No hook list on 1.2: the call goes after Brave's install line.
  printf '\nbrave_first_run\n' >>"$steps"
fi
if setup_has "$SYSTEM" "$steps"; then
  rm -rf "$work"
  echo "Brave already gets its first-run answers; left as it is"
  exit 0
fi
if ((nano)); then
  apps_list "$SYSTEM" hook com.brave.browser post_brave
  add_setup_functions "$SYSTEM" "$steps"
else
  sudo awk -v steps="$steps" -v marker="$(setup_marker "$steps")" '
    { print }
    /^pm install \/system\/etc\/Brave_.*\.apk$/ { print ""; print marker; while ((getline line < steps) > 0) print line }
  ' "$SETUP" >"$work/setup.sh"
  write_through "$work/setup.sh" "$SETUP"
fi
rm -rf "$work"
echo "Brave will start without its first-run prompts"
