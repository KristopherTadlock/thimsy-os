#!/usr/bin/env bash
# Adds the apps in added-apps.txt to /system/etc and to first-boot setup.
#
# Usage: 40-added-apps.sh SYSTEM_DIR CACHE_DIR
set -euo pipefail

SYSTEM="$1"
ETC="$SYSTEM/etc"
MODS="$(cd "$(dirname "$0")" && pwd)"
source "$MODS/../scripts/modlib.sh"
CACHE="$2/apps"
mkdir -p "$CACHE"

# Setup lines for the new apps: on 1.2 all of them, on 1.4.4 (which installs
# apps from apps.list) the copied files.
steps="$CACHE/setup-steps.sh"
: >"$steps"

while IFS= read -r line; do
  [[ -z "${line// }" || "$line" == \#* ]] && continue
  IFS=$'\t' read -r kind file rest <<<"$(sed -E 's/ {2,}/\t/g' <<<"$line")"
  declare -A f=()
  while IFS= read -r pair; do
    f["${pair%%=*}"]="${pair#*=}"
  done < <(tr '\t' '\n' <<<"$rest")

  # A line prepared before its build (mods/added-apps.txt): its values are filled once the
  # file is built and mirrored.
  if [[ "$line" == *TO-FILL-AFTER-BUILD* ]]; then
    echo "added-apps.txt: $file still has values TO FILL AFTER BUILD (url, sha256, source)" >&2
    exit 1
  fi
  cached="$CACHE/${f[sha256]}"
  if [[ ! -f "$cached" ]]; then
    curl -fsSL --retry 3 -o "$cached.partial" "${f[url]}"
    mv "$cached.partial" "$cached"
  fi
  echo "${f[sha256]}  $cached" | sha256sum -c --quiet || { rm -f "$cached"; echo "checksum mismatch: $cached (deleted from the cache)" >&2; exit 1; }

  install_system_file "$cached" "$ETC/$file"

  case "$kind" in
    apk)
      if is_nano_base "$SYSTEM"; then
        apps_list "$SYSTEM" add "${f[name]}" "${f[package]}" "/system/etc/$file"
      else
        printf 'echo "Installing %s."\npm install /system/etc/%s\n\n' "${f[name]}" "$file" >>"$steps"
      fi
      ;;
    file)
      # Owned like the folders Android creates there, so the user can manage it.
      # Only a fresh setup copies it, so a copy the user deleted or changed
      # stays that way when setup runs again on a Nano/Android switch.
      printf 'if [ "${FRESH_SETUP:-1}" = 1 ]; then\n    mkdir -p "/sdcard/%s"\n    cp /system/etc/%s "/sdcard/%s/"\n    chown -R "$(stat -c %%u:%%g /sdcard/Download)" "/sdcard/%s"\nfi\n\n' \
        "${f[dest]}" "$file" "${f[dest]}" "${f[dest]}" >>"$steps"
      ;;
    *)
      echo "unknown kind $kind in added-apps.txt" >&2
      exit 1
      ;;
  esac
  echo "added $file"
  unset f
done <"$MODS/added-apps.txt"

[[ -s "$steps" ]] && add_setup_steps "$SYSTEM" "$steps"
rm "$steps"
