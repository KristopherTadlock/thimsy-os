#!/usr/bin/env bash
# Adds PanVK (open Mesa Vulkan for Mali, on the vendor's mali_kbase) as an
# alternate Vulkan driver: Android's updatable graphics driver
# (ro.gfx.driver.0). Apps keep the Mali driver unless they are switched to
# PanVK under Developer options > Graphics Driver Preferences ("Game Driver");
# Android never gives it to the apps built into the system image. Emulators
# that load a driver package themselves get PanVK's in /sdcard/GPU Drivers
# (added-apps.txt).
#
# The package is signed with work/cache/panvk/panvk-driver.keystore, like the
# Android Games helper; scripts/build_panvk_driver.sh lists the tools it needs.
#
# Usage: 48-panvk.sh SYSTEM_DIR CACHE_DIR
set -euo pipefail

SYSTEM="$1"
cache="$(realpath -m "$2")/panvk"
PROP="$SYSTEM/build.prop"
PACKAGE=org.thimsy.panvk
# PanVK from Mesa 26.3.0-devel (git 795ca7ff3e), packaged by
# panvk-kbase-android 26.3.1 with Thimsy's fixes for the RG Cube (test build
# 8, PANVK.md): one library for Bifrost and Valhall Mali GPUs. The stock 26.3.1
# library fails the Cube's swapchains. It is the library in added-apps.txt's
# Mesa-PanVK-26.3.1-thimsy8.zip, the release's only download. MIT (Mesa); its
# kbase UAPI headers are GPL-2.0 WITH Linux-syscall-note. The license texts
# (tools/panvk-driver/licenses) go to /system/etc/Mesa-PanVK-licenses.
ZIP_URL=https://github.com/KristopherTadlock/panvk-kbase-android/releases/download/panvk-kbase-v26.3.1-thimsy8/Mesa-PanVK-26.3.1-thimsy8.zip
ZIP_SHA256=f1a80789b87baf9a5d7cab81eaba5361321d45cc04b0274f25cd6e00e6704aec
SHA256=2139e04f1a0a05403de2aa8b8d98571b1ed9a31f0fff1ba42b8931a91589690f
DRIVER="$cache/libvulkan_panfrost-26.3.1-thimsy8.so"
source "$(dirname "$0")/../scripts/modlib.sh"

# The license texts on both bases: 40-added-apps.sh puts the driver package in
# /system/etc and /sdcard/GPU Drivers on the 1.2 base too.
lic_dir="$SYSTEM/etc/Mesa-PanVK-licenses"
sudo install -d -m 755 -o root -g root "$lic_dir"
sudo setfattr -n security.selinux -v u:object_r:system_file:s0 "$lic_dir"
for f in "$(dirname "$0")"/../tools/panvk-driver/licenses/*; do
  install_system_file "$f" "$lic_dir/$(basename "$f")"
done
if ! is_nano_base "$SYSTEM"; then
  echo "PanVK is the system's alternate driver only on the 1.4.4 base; skipping that"
  exit 0
fi
mkdir -p "$cache"
if [[ ! -f "$DRIVER" ]]; then
  zip="$cache/Mesa-PanVK-26.3.1-thimsy8.zip"
  [[ -f "$zip" ]] || { curl -fsSL --retry 3 -o "$zip.partial" "$ZIP_URL" && mv "$zip.partial" "$zip"; } ||
    { echo "download failed: $ZIP_URL" >&2; exit 1; }
  echo "$ZIP_SHA256  $zip" | sha256sum -c --quiet ||
    { rm -f "$zip"; echo "checksum mismatch: $zip (deleted from the cache)" >&2; exit 1; }
  unzip -p "$zip" libvulkan_panfrost.so >"$DRIVER.partial" && mv "$DRIVER.partial" "$DRIVER"
  rm -f "$zip"
fi
echo "$SHA256  $DRIVER" | sha256sum -c --quiet ||
  { rm -f "$DRIVER"; echo "checksum mismatch: $DRIVER (deleted from the cache)" >&2; exit 1; }

bash "$(dirname "$0")/../scripts/build_panvk_driver.sh" "$cache/PanVKDriver.apk" "$cache/panvk-driver.keystore" "$DRIVER"
app_dir="$SYSTEM/app/PanVKDriver"
sudo install -d -m 755 -o root -g root "$app_dir"
sudo setfattr -n security.selinux -v u:object_r:system_file:s0 "$app_dir"
install_system_file "$cache/PanVKDriver.apk" "$app_dir/PanVKDriver.apk"

sudo cat "$PROP" >"$cache/build.prop"
sed -i -e '/^ro\.gfx\.driver\.0=/d' "$cache/build.prop"
echo "ro.gfx.driver.0=$PACKAGE" >>"$cache/build.prop"
write_through "$cache/build.prop" "$PROP"
rm -f "$cache/build.prop"
echo "PanVK (panvk-kbase-android 26.3.1-thimsy8) is the updatable Vulkan driver ($PACKAGE)"
