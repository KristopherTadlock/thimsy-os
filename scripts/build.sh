#!/usr/bin/env bash
# Builds out/RG_Cube_Thimsy_OS_v1.0.pac from the official release.
#
# Needs: curl, 7zz (or 7z), xz, zstd, unzip, e2fsck, resize2fs, dumpe2fs,
# setfattr, flock, cc, python3, and sudo for loop-mounting the system image.
# sudo asks for its password once, at the start; the build keeps it valid
# until it ends.
#
# Runs all of Android's tests first (tests/before_build.sh) and stops when one fails, or when what they need is
# not installed; not again where they passed on exactly these files. SKIP_TESTS=1 skips them.
#
# The RetroArch cores are the buildbot nightlies pinned in
# mods/retroarch-cores.lock (see scripts/refresh_cores.sh). REFRESH_CORES=1
# pins the current ones first; ALLOW_BUNDLED_CORES=1 lets a core that can't be
# downloaded as pinned keep the base image's copy.
#
# Set SYSTEM_IMG=/path/to/system.img to use a GammaOS Next 1.4.4 system image
# built from source instead of the release's 1.2 system (the RG Cube's vendor,
# kernel and bootloader stay). That builds ..._v1.0a.pac. A manifest.txt beside it
# (scripts/aosp/system.sh's) must give its sha256 and this checkout's Thimsy patch, and an image cut
# short is refused.
#
# Set ESDE_APK=/path/to/ES-DE.apk to make ES-DE the home app
# (mods/37-esde.sh, 1.2 base only); that also needs aapt.
#
# The vendor kernel's DisplayPort driver is patched (scripts/sprd_drm.py) in
# vendor_dlkm (scripts/patch_vendor_dlkm.py) and vendor_boot
# (scripts/patch_vendor_boot.py). That needs fsck.erofs, mkfs.erofs,
# unpack_bootimg, lz4 and avbtool on PATH, MKBOOTIMG naming mkbootimg (or
# mkbootimg.py) and AVB_KEY naming AOSP's testkey_rsa4096.pem.
# With SYSTEM_IMG (all_modes) the copy in vendor_dlkm is test 42's
# MOD-Y1-E (sprd_drm.py's defaults: 4K at 30 Hz and 4K at 60 Hz 4:2:0 when the
# monitor lists them, and fix E) with fix F, the unplug lock, and EDID1440,
# the monitor's own 2560x1440 timing, and fix G (build 53: an unplug while
# DisplayPort is off is reported, its audio refuses while unpowered): 3576c5d6
# (a26a8f82 before fix G; EDID_1440=0 gives build 43's timing, 2afb8274, or
# 47ad1bd2 before fix G, and DP_GONE = False and IRQ_LOCK = False in
# sprd_drm.py with it MOD-Y1-E, 6eefac58, again). Recovery's plain module is
# 2af6bc5d (ffa6102f before fix G). Recovery's
# copy (and vendor_dlkm's without SYSTEM_IMG) is the plain module, which never
# has the extra modes. Each result
# must be byte for byte the module sprd_drm.py pins (RELEASE_SHA256; with
# REFRESH_MODES=1, vendor_dlkm's is held to REFRESH_SHA256), or the build stops.
#
# REFRESH_MODES=1 (with SYSTEM_IMG only) puts the DisplayPort driver's test
# module in vendor_dlkm instead of the release's (3576c5d6): that one with CEA
# 1080p50 and 1080p100 (sprd_drm.py's REFRESH_SHA256, 67073ef7, 6e1f349f before fix G;
# refresh_matching_plan.md phase 2), not run on a Cube yet. That build is named
# ..._v1.0a_REFRESH.pac, with that version in Settings and REFRESH after the
# release in Nano's System Information ("Thimsy 1.0a
# test 43 REFRESH"), so it never replaces the release's. REFRESH_MODES=0 keeps
# the release's; unset, the default, follows sprd_drm.py's REFRESH, which is off.
#
# EDID_1440=0 (with SYSTEM_IMG) gives vendor_dlkm build 43's timing (2afb8274;
# 90b5f036 with REFRESH_MODES=1; 47ad1bd2 and f9a237f2 before fix G): the 2560x1440 mode at the mode table's own
# timing (59.93 Hz, 297 MHz). Unset, the default, follows sprd_drm.py's
# EDID1440 (on by default in build 44): a 2560x1440 at about 60 Hz the
# monitor's EDID lists, when the Cube can drive it, else the table's timing.
# It is the default, so its build keeps the release's name (no _EDID1440), and
# so does an EDID_1440=0 build. The log names the module the build must write
# (both switches decide it).
#
# DOCK_FIX=1, the default, patches the board overlay in dtbo (DTBO and DTBO_B)
# so a powered USB-C dock can charge the RG Cube and drive its HDMI and USB at
# the same time (scripts/patch_dtbo.py, usb_c_dock_plan.md), and adds the
# charge temperature steps (thermal2: at most 1.5 A from 45 C and 1.0 A from
# 49 C; stock from 52 C). The result must be byte for byte the image approved
# for the device (patch_dtbo.py's tested_sha256): TH2 (c87ece8c), which runs on
# the RG Cube in test 42. It is DK1 (1b727faa; picture, USB 3.0 and charging
# with a powered dock) with the thermal2 jeita tables. It also needs
# fdtoverlay on PATH (the merge check). DOCK_FIX=0 keeps the stock dtbo.
#
# PR_SWAP=1 (with SYSTEM_IMG and DOCK_FIX=1 only; 0, the default, leaves it
# out) adds use-pdhub-c2c on the PD controller to that dtbo (patch_dtbo.py
# --pr-swap, usb_c_dock_plan.md stage 1c). It turns on the vendor's power-role
# swap, so a dock that gets its charger while the Cube powers it can take the
# source role, and Nano asks a powered dock for it once (NanoTypec.cpp, prswap).
# It has never run on a Cube. The image must be byte for byte the one
# patch_dtbo.py pins (prswap_sha256, 5fd10900). That build is named
# ..._v1.0a_PRSWAP.pac, so it never replaces the release's, and Nano's Quick
# Menu shows PRSWAP after the release ("Thimsy 1.0a test 43 PRSWAP").
# Installing a build without it writes TH2 back to both dtbo slots, and Nano's
# part then stays off.
#
# CHARGE_FIX=1, the default with SYSTEM_IMG (0 without it: CM12 ran only with
# the 1.4.4 system), patches the charger manager in vendor_dlkm
# (scripts/sprd_cm.py's CM12, applied by scripts/patch_vendor_dlkm.py): an SDP
# behind a USB PD hub or AMA charges at 1.05 A instead of 0.5 A, and a 5 V 3 A
# USB PD charger at 2.0 A instead of 1.05 A. The stock module's sha256 is
# checked, and the result must be byte for byte the module tested on the RG
# Cube in test 42 (sprd_cm.py's TESTED_SHA256), with the vendor_dlkm's
# sprd_tcpm.ko the one it was written for. The owner shipped it with known
# limits (owner decisions D11 and D12 in sprd_cm.py). Recovery's copy, in
# vendor_boot, stays stock. CHARGE_FIX=0 keeps the stock module.
#
# COMPOSER_FIX=1, the default with SYSTEM_IMG (0 without it: the composer
# fixes ran only with the 1.4.4 system), patches the vendor composer in vendor_a
# (scripts/sprd_hwc.py's SLEEP and CT4K, applied by scripts/patch_vendor.py):
# a docked sleep turns the monitor off, and at a 3840-wide mode (4K60 4:2:0)
# the composer keeps SurfaceFlinger's client target instead of dropping it.
# COMPOSER_FIX=ct4k applies CT4K alone (test 42's T3 composer), and
# COMPOSER_FIX=0 keeps the stock composer. The stock composer's sha256 is
# checked, and the result must be byte for byte a composer tested on the RG
# Cube in test 42. vendor is ext4 and the library keeps its size, so it is
# rewritten in place: no other byte of vendor_a changes (scripts/ext4_image.py).
#
# 4K at 60 Hz as YCbCr 4:2:0 (mods/52-monitor-4k.sh, SYSTEM_IMG only) is turned
# on (THIMSY_MONITOR_4K=1) only when this build's DisplayPort driver offers it
# (scripts/sprd_drm.py's Y420 in the patch it applies) and its composer keeps a
# 3840-wide client target (CT4K: COMPOSER_FIX 1 or ct4k). Otherwise Output
# Resolution would list 4K modes that show nothing.
#
# odm gets a precompiled SELinux policy matching the system image
# (scripts/odm_sepolicy.py), so init does not compile one at every boot. That
# needs secilc (from the AOSP host build) and debugfs on PATH.
#
# With SYSTEM_IMG, the bootloader's boot picture (BootLogo, and the fastboot-mode
# copy Fastboot_Logo) becomes Nano's boot screen without its status line
# (scripts/bootlogo.py), so the screen from
# power-on carries straight into Nano's. That needs nano-bootlogo (from the AOSP
# host build) on PATH; BOOT_LOGO_SVG and BOOT_LOGO_FONT default to the logo and
# Roboto in the AOSP tree MKBOOTIMG is in (or AOSP=<tree>).
#
# DOCK_FIX, CHARGE_FIX or COMPOSER_FIX at another value than its default is added to the
# name ("_DOCK0", "_CHARGE0", "_COMPOSERCT4K", ...), of the .pac and in Settings, so such a
# build never replaces the release's .pac either.
#
# A SYSTEM_IMG whose init.rc starts the off-mode charger before the RG Cube's
# battery driver is up is refused (scripts/check_charger_rc.py), and so is one
# whose charger looks for the battery only once (scripts/check_charger_binary.py),
# or one without the button map's files (scripts/check_buttonmap_assets.py).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$ROOT/work"
OUT="$ROOT/out"
if [[ "${SKIP_TESTS:-}" != 1 ]]; then
  bash "$ROOT/tests/before_build.sh" android || { echo "Android's tests failed: no firmware is built (SKIP_TESTS=1 builds without them)" >&2; exit 1; }
fi
mkdir -p "$WORK"
# Two builds at once would share work/: its images, mount point and cache.
exec 9>"$WORK/.lock"
flock -n 9 || { echo "another build is using $WORK" >&2; exit 1; }
NAME="RG_Cube_GammaOS_Next_Full_v1.2"
# Published in the upstream release notes when the build went public.
PASSWORD="f297133b935e68072bd77309645cca86ab24bd26847e42c8080db143157a090a"
if [[ -n "${SYSTEM_IMG:-}" ]]; then
  [[ -f "$SYSTEM_IMG" ]] || { echo "SYSTEM_IMG: no file $SYSTEM_IMG" >&2; exit 1; }
  SYSTEM_IMG="$(realpath "$SYSTEM_IMG")"
  VERSION="1.0a"
else
  VERSION="1.0"
fi
# Firmware with the ES-DE app gets its own name, so it never replaces the
# regular build.
VARIANT=""
[[ -n "${ESDE_APK:-}" ]] && VARIANT="_ES-DE"
export THIMSY_BUILD_VERSION="Thimsy_OS_v$VERSION$VARIANT"
export THIMSY_VERSION="$VERSION"
# The commit the build is made from, for Nano's System Information (ro.thimsy.commit, 05-version.sh),
# with -dirty when tracked files differ from it, when what the build runs from (READS) has a file git
# doesn't know (every mods/*.sh runs), or when REFRESH_CORES=1 is about to rewrite the cores' lock.
# Set THIMSY_COMMIT to override it; a checkout without git leaves it out. safe.directory: in Docker
# the checkout isn't root's.
READS=(mods scripts ':!scripts/aosp' tools/crc16arc.c tools/android-games tools/dolphin-wii
  tools/nano-tree/patch_series.sh tools/panvk-driver)
git_here() { git -c safe.directory="$ROOT" -C "$ROOT" "$@" 2>/dev/null; }
head="$(git_here rev-parse HEAD || true)"
commit_note=""
if [[ -z "${THIMSY_COMMIT+set}" ]]; then
  THIMSY_COMMIT="${head:0:7}"
  if [[ -n "$head" ]] && { [[ "${REFRESH_CORES:-}" == 1 ]] || ! git_here diff --quiet HEAD -- ||
      [[ -n "$(git_here ls-files -o --exclude-standard -- "${READS[@]}")" ]]; }; then
    THIMSY_COMMIT+="-dirty"
  fi
elif [[ -n "$head" && ( -z "$THIMSY_COMMIT" || "$head" != "${THIMSY_COMMIT%-dirty}"* ) ]]; then
  commit_note=" (THIMSY_COMMIT; the checkout is at ${head:0:7})"
fi
export THIMSY_COMMIT
# The contents of READS. The cores' locks are left out: REFRESH_CORES=1 writes one.
sources_sum() {
  (cd "$ROOT" && git_here ls-files -co --exclude-standard -z -- "${READS[@]}" ':!mods/retroarch-cores*.lock' |
    LC_ALL=C sort -zu | xargs -0 -r sha256sum 2>&1 | sha256sum) || true
}
# A branch switched or a file edited during the build would put two states of the checkout in one image.
same_sources() {
  [[ "$(sources_sum)" == "$sources" ]] || {
    echo "mods/, scripts/ or tools/ changed while the build ran, so the image is not one commit's: build again" >&2
    return 1; }
}
sources="$(sources_sum)"
# Every mode the DisplayPort driver accepts is offered (scripts/sprd_drm.py) only with the 1.4.4
# system, whose framework holds the mode Thimsy picks; the 1.2 framework would switch between them.
if [[ -n "${SYSTEM_IMG:-}" ]]; then
  export THIMSY_DP_ALL_MODES=1
else
  export THIMSY_DP_ALL_MODES=0
fi
# REFRESH_MODES=1 (SYSTEM_IMG only) writes the DisplayPort driver's test module with 1080p50 and
# 1080p100 (scripts/sprd_drm.py's REFRESH, refresh_matching_plan.md phase 2), not run on a Cube yet;
# 0 keeps the release's module. Unset, the default, leaves it to sprd_drm.py's REFRESH (off).
REFRESH_MODES="${REFRESH_MODES:-}"
case "$REFRESH_MODES" in
  "") unset THIMSY_DP_REFRESH ;;
  0) export THIMSY_DP_REFRESH=0 ;;
  1)
    [[ -n "${SYSTEM_IMG:-}" ]] || { echo "REFRESH_MODES=1 needs SYSTEM_IMG" >&2; exit 1; }
    export THIMSY_DP_REFRESH=1
    ;;
  *) echo "REFRESH_MODES must be 0 or 1" >&2; exit 1 ;;
esac
# EDID_1440=0 gives the DisplayPort driver's 2560x1440 the mode table's own timing again (59.93 Hz,
# 297 MHz: build 43's module, sprd_drm.py's TABLE1440_SHA256). 1 keeps a 2560x1440 at about 60 Hz
# that the monitor's EDID lists instead, when the Cube can drive it (sprd_drm.py's EDID1440,
# display_modes_plan.md section 10). That timing was not stable on the owner's Cube with the KTC
# H27S17 (2026-12-16; TODO.md, "1440p timing"). Unset, the default, follows EDID1440,
# which is on by default in build 44. Without SYSTEM_IMG (no mode table) it changes nothing.
EDID_1440="${EDID_1440:-}"
case "$EDID_1440" in
  "") unset THIMSY_DP_EDID1440 ;;
  0) export THIMSY_DP_EDID1440=0 ;;
  1)
    [[ -n "${SYSTEM_IMG:-}" ]] || { echo "EDID_1440=1 needs SYSTEM_IMG" >&2; exit 1; }
    export THIMSY_DP_EDID1440=1
    ;;
  *) echo "EDID_1440 must be 0 or 1" >&2; exit 1 ;;
esac
# Firmware with the test module gets its own name and version, so it never replaces the release's
# .pac in out/: "_REFRESH" after the version in the .pac's name, the PAC's product version and
# Settings (THIMSY_BUILD_VERSION, ro.lineage.version), and "REFRESH" after the release name Nano's
# System Information shows (THIMSY_RELEASE, ro.thimsy.release: "Thimsy 1.0a
# test 43 REFRESH"). Unset REFRESH_MODES follows sprd_drm.py's REFRESH.
if [[ -n "${SYSTEM_IMG:-}" ]] && python3 -I -c 'import sys; sys.path.insert(0, sys.argv[1]); import sprd_drm
r = sys.argv[2]; sys.exit(0 if r == "1" or (r == "" and sprd_drm.REFRESH) else 1)' "$ROOT/scripts" "$REFRESH_MODES"; then
  VARIANT+="_REFRESH"
  export THIMSY_BUILD_VERSION="Thimsy_OS_v$VERSION$VARIANT"
  export THIMSY_RELEASE="${THIMSY_RELEASE:+$THIMSY_RELEASE }REFRESH"
fi
# EDID1440 is build 44's default, so EDID_1440 never changes the firmware's name: no "_EDID1440" and
# no "EDID1440" after the release name (OWNER_DECISIONS_44.md edid1440-3). The log line below names
# the module either way.
# The vendor_dlkm module the build must write, from both switches (sprd_drm.release_choice).
if [[ -n "${SYSTEM_IMG:-}" ]]; then
  dp_sha="$(python3 -I -c 'import sys; sys.path.insert(0, sys.argv[1]); import sprd_drm
print(sprd_drm.release_choice(True)[3][:8])' "$ROOT/scripts")"
  echo "DisplayPort driver in vendor_dlkm: $dp_sha (REFRESH_MODES=${REFRESH_MODES:-default}, EDID_1440=${EDID_1440:-default}): $THIMSY_BUILD_VERSION" >&2
fi
DOCK_FIX="${DOCK_FIX:-1}"
case "$DOCK_FIX" in
  0) ;;
  # Before the long steps: refused unless a patched dtbo has been approved for the device.
  1) python3 -I "$ROOT/scripts/patch_dtbo.py" tested ;;
  *) echo "DOCK_FIX must be 0 or 1" >&2; exit 1 ;;
esac
# PR_SWAP=1: the power-role swap dtbo (patch_dtbo.py --pr-swap), never run on a Cube. Its own name,
# as REFRESH_MODES=1's, so it never replaces the release's .pac, and "PRSWAP" after the release
# name in Nano's System Information (OWNER_DECISIONS_43.md merge43-1).
PR_SWAP="${PR_SWAP:-0}"
case "$PR_SWAP" in
  0) ;;
  1)
    [[ -n "${SYSTEM_IMG:-}" ]] || { echo "PR_SWAP=1 needs SYSTEM_IMG (Nano asks for the swap)" >&2; exit 1; }
    [[ "$DOCK_FIX" == 1 ]] || { echo "PR_SWAP=1 needs DOCK_FIX=1" >&2; exit 1; }
    python3 -I "$ROOT/scripts/patch_dtbo.py" tested --pr-swap
    VARIANT+="_PRSWAP"
    export THIMSY_BUILD_VERSION="Thimsy_OS_v$VERSION$VARIANT"
    export THIMSY_RELEASE="${THIMSY_RELEASE:+$THIMSY_RELEASE }PRSWAP"
    echo "PR_SWAP=1: the power-role swap dtbo, not the release's: $THIMSY_BUILD_VERSION" >&2
    ;;
  *) echo "PR_SWAP must be 0 or 1" >&2; exit 1 ;;
esac
# The charger and composer fixes ran on the RG Cube only with the 1.4.4 system, so they are
# the default only with SYSTEM_IMG; a 1.2-base build gets them only when asked for (=1).
FIX_DEFAULT=0
[[ -z "${SYSTEM_IMG:-}" ]] || FIX_DEFAULT=1
CHARGE_FIX="${CHARGE_FIX:-$FIX_DEFAULT}"
case "$CHARGE_FIX" in
  0|1) ;;
  *) echo "CHARGE_FIX must be 0 or 1" >&2; exit 1 ;;
esac
COMPOSER_FIX="${COMPOSER_FIX:-$FIX_DEFAULT}"
case "$COMPOSER_FIX" in
  0|1|ct4k) ;;
  *) echo "COMPOSER_FIX must be 0, 1 or ct4k" >&2; exit 1 ;;
esac
# Another set of fixes than the default gets its own name, as the test switches above do.
fixes=""
[[ "$DOCK_FIX" == 1 ]] || fixes+="_DOCK0"
[[ "$CHARGE_FIX" == "$FIX_DEFAULT" ]] || fixes+="_CHARGE$CHARGE_FIX"
[[ "$COMPOSER_FIX" == "$FIX_DEFAULT" ]] || fixes+="_COMPOSER${COMPOSER_FIX^^}"
if [[ -n "$fixes" ]]; then
  VARIANT+="$fixes"
  export THIMSY_BUILD_VERSION="Thimsy_OS_v$VERSION$VARIANT"
  echo "not the release's set of fixes: $THIMSY_BUILD_VERSION" >&2
fi
THIMSY_MONITOR_4K=0
if [[ -n "${SYSTEM_IMG:-}" && "$COMPOSER_FIX" != 0 ]]; then
  # The driver patch_vendor_dlkm.py builds (all_modes, sprd_drm.py's defaults) has Y420's mode.
  THIMSY_MONITOR_4K="$(python3 -I -c 'import sys; sys.path.insert(0, sys.argv[1]); import sprd_drm
print(int(any(a == sprd_drm.Y420_PATCH[0] for a, _, _ in sprd_drm.patches(True))))' "$ROOT/scripts")"
fi
export THIMSY_MONITOR_4K
SEVENZIP="$(command -v 7zz || command -v 7z || true)"
[[ -n "$SEVENZIP" ]] || { echo "7-Zip (7zz or 7z) is required" >&2; exit 1; }
if [[ -n "${ESDE_APK:-}" ]]; then
  [[ -f "$ESDE_APK" ]] || { echo "ESDE_APK: no file $ESDE_APK" >&2; exit 1; }
  command -v aapt >/dev/null || { echo "aapt is required with ESDE_APK" >&2; exit 1; }
  ESDE_APK="$(realpath "$ESDE_APK")"
  export ESDE_APK
fi

for tool in fsck.erofs mkfs.erofs unpack_bootimg lz4 avbtool; do
  command -v "$tool" >/dev/null || { echo "$tool is required (DisplayPort driver patch)" >&2; exit 1; }
done
# Without it patch_dtbo.py check would skip the merge check instead of failing.
if [[ "$DOCK_FIX" == 1 ]] && ! command -v fdtoverlay >/dev/null; then
  echo "fdtoverlay is required with DOCK_FIX=1 (dtbo merge check)" >&2; exit 1
fi
for tool in secilc debugfs; do
  command -v "$tool" >/dev/null || { echo "$tool is required (precompiled SELinux policy)" >&2; exit 1; }
done
mkbootimg="${MKBOOTIMG:-}"; mkbootimg="${mkbootimg%% *}"
[[ -n "$mkbootimg" && ( -f "$mkbootimg" || -n "$(command -v "$mkbootimg")" ) && -f "${AVB_KEY:-}" ]] || {
  echo "MKBOOTIMG and AVB_KEY are required (DisplayPort driver patch)" >&2; exit 1; }

if [[ -n "${SYSTEM_IMG:-}" ]]; then
  AOSP="${AOSP:-${mkbootimg%/system/tools/mkbootimg/mkbootimg.py}}"
  BOOT_LOGO_SVG="${BOOT_LOGO_SVG:-$AOSP/frameworks/base/cmds/gammaos-nano/bootscreen/thimsy.svg}"
  BOOT_LOGO_FONT="${BOOT_LOGO_FONT:-$AOSP/external/roboto-fonts/Roboto-Regular.ttf}"
  command -v nano-bootlogo >/dev/null || { echo "nano-bootlogo is required (boot picture)" >&2; exit 1; }
  [[ -f "$BOOT_LOGO_SVG" && -f "$BOOT_LOGO_FONT" ]] || {
    echo "BOOT_LOGO_SVG and BOOT_LOGO_FONT are required (boot picture)" >&2; exit 1; }
  # An image compiled before the patch last changed would go out under this commit with the old Nano.
  manifest="$(dirname "$SYSTEM_IMG")/manifest.txt"
  if [[ -f "$manifest" ]] && grep -q '^patch ' "$manifest"; then
    . "$ROOT/tools/nano-tree/patch_series.sh"
    want="$(thimsy_patch_sha "$ROOT")"
    grep -qx "patch $want" "$manifest" || {
      echo "$SYSTEM_IMG was built from another version of the Thimsy patch than this checkout's; compile it again" >&2
      exit 1; }
  fi
  python3 -I "$ROOT/scripts/check_charger_rc.py" "$SYSTEM_IMG"
  python3 -I "$ROOT/scripts/check_charger_binary.py" "$SYSTEM_IMG"
  python3 -I "$ROOT/scripts/check_buttonmap_assets.py" "$SYSTEM_IMG"
fi

mkdir -p "$WORK/bin" "$WORK/images" "$WORK/mnt" "$OUT"
super="$WORK/images/super_full.img"
system="$WORK/images/system_a.img"
mnt="$WORK/mnt/system"

# A long step (7-Zip, xz) can outlast sudo's timestamp, leaving a later sudo
# waiting for a password nobody types; this keeps it valid until the build ends.
sudo -v
(exec 9>&-; while sleep 60 && kill -0 $$ 2>/dev/null; do sudo -n -v 2>/dev/null || exit; done) &
keepalive=$!
mounted=""
partial=""

# umount returns once this mount is gone, but a copy of it in another mount
# namespace keeps the filesystem alive, and the image file can then be packed
# (or the next build started) before its last writes reach it.
wait_for_loop() {
  for _ in $(seq 120); do
    [[ -z "$(sudo losetup -j "$system")" ]] && return 0
    sleep 1
  done
  echo "the system image is still in use after unmounting" >&2
  return 1
}
cleanup() {
  if [[ -n "$mounted" ]]; then
    # What a stopped mod was running can hold a file there for a moment longer.
    for _ in $(seq 30); do
      mountpoint -q "$mnt" || break
      sudo umount "$mnt" 2>/dev/null || sleep 1
    done
    if mountpoint -q "$mnt"; then
      echo "$mnt could not be unmounted; before the next build: sudo umount $mnt" >&2
    else
      wait_for_loop || true
    fi
  fi
  # A failed build's unfinished package: gigabytes in out/.
  [[ -z "$partial" ]] || rm -f "$partial"
  kill "$keepalive" 2>/dev/null || true
}
trap cleanup EXIT

# A loop device left on an image by an earlier build would keep writing to it.
if mountpoint -q "$mnt"; then
  echo "$mnt is still mounted from an earlier build; unmount it first" >&2
  exit 1
fi
for img in "$system" "$super"; do
  if [[ -e "$img" && -n "$(sudo losetup -j "$img")" ]]; then
    echo "$img is still attached to a loop device (sudo losetup -j $img); detach it first" >&2
    exit 1
  fi
done
export CRC16ARC="$WORK/bin/crc16arc"
cc -O2 -o "$CRC16ARC" "$ROOT/tools/crc16arc.c"

"$ROOT/scripts/fetch.sh" "$WORK/download"
base_pac="$WORK/pac/$NAME.pac"
if [[ ! -f "$base_pac" ]]; then
  # Extract next to the final name, so an interrupted extraction is redone.
  rm -rf "$WORK/pac.partial"
  "$SEVENZIP" x -y -o"$WORK/pac.partial" -p"$PASSWORD" "$WORK/download/$NAME.7z.001" >/dev/null
  mkdir -p "$WORK/pac"
  rm -f "$base_pac.sha256"
  mv "$WORK/pac.partial/$NAME.pac" "$base_pac"
  rm -rf "$WORK/pac.partial"
fi
# The PAC's own CRCs are checked on its first use and its sha256 recorded;
# later builds check that, so a PAC changed on disk is never built from.
if [[ -f "$base_pac.sha256" ]]; then
  (cd "$(dirname "$base_pac")" && sha256sum -c --quiet "$NAME.pac.sha256") ||
    { echo "$base_pac changed since its first use; delete it to extract it again" >&2; exit 1; }
else
  python3 -I "$ROOT/scripts/pactool.py" verify "$base_pac"
  (cd "$(dirname "$base_pac")" && sha256sum "$NAME.pac") >"$base_pac.sha256.partial"
  mv "$base_pac.sha256.partial" "$base_pac.sha256"
fi

echo "extracting system image"
# New files, not the old ones overwritten: a stale loop device keeps the old inode.
rm -f "$super" "$system"
python3 -I "$ROOT/scripts/pactool.py" extract "$base_pac" super_full.img "$super"
# Give the system partition the unallocated space at the end of super.
python3 -I "$ROOT/scripts/lptool.py" grow "$super" system_a max
python3 -I "$ROOT/scripts/lptool.py" extract "$super" system_a "$system"
if [[ -n "${SYSTEM_IMG:-}" ]]; then
  size="$(stat -c %s "$system")"
  (($(stat -c %s "$SYSTEM_IMG") <= size)) || { echo "$SYSTEM_IMG is larger than system_a ($size bytes)" >&2; exit 1; }
  rm -f "$system"
  cp "$SYSTEM_IMG" "$system"
  # An image that lost its end or was damaged on its way here: the padding below would hide the one, and
  # e2fsck would repair both by dropping the files it can't read.
  want=""
  [[ ! -f "$manifest" ]] || want="$(awk -v f="$(basename "$SYSTEM_IMG")" '$1 == f { print $2 }' "$manifest")"
  if [[ -n "$want" && "$(sha256sum <"$system" | cut -d' ' -f1)" != "$want" ]]; then
    echo "$SYSTEM_IMG is not the image $manifest names: damaged, or from another compile; export or copy it again" >&2
    exit 1
  fi
  fs_size="$(LC_ALL=C dumpe2fs -h "$system" | awk '/^Block count:/ { n = $3 } /^Block size:/ { b = $3 } END { printf "%.0f", n * b }')"
  (($(stat -c %s "$system") >= fs_size && fs_size > 0)) || {
    echo "$SYSTEM_IMG is cut short: its filesystem has $fs_size bytes; copy it again" >&2; exit 1; }
  truncate -s "$size" "$system"
fi

# The image is built with deduplicated (shared) blocks, which the kernel only
# mounts read-only. Grow the filesystem to fill its partition, then unshare.
# e2fsck exits 1 when it changed the filesystem, which is expected here.
e2fsck -fy "$system" >/dev/null || (($? == 1))
resize2fs "$system" "$(($(stat -c %s "$system") / 4096))"
e2fsck -fy -E unshare_blocks "$system" >/dev/null || (($? == 1))

mkdir -p "$mnt"
# In a container /dev is a copy made when it started, so a loop device the
# kernel adds later (all the others taken, by snaps for example) has no node
# there; make it.
loopdev="$(sudo losetup -f)"
# Its numbers come from sysfs: with the loop driver's max_part set, the minor
# isn't the device's number.
if [[ ! -e "$loopdev" ]]; then
  IFS=: read -r major minor < "/sys/block/${loopdev#/dev/}/dev"
  sudo mknod "$loopdev" b "$major" "$minor"
fi
# Before the mount: a build stopped during it unmounts it too.
mounted=1
sudo mount -o loop="$loopdev" "$system" "$mnt"
stamp="$WORK/mnt/mods.stamp"
touch "$stamp"
before="$WORK/mnt/files-before.list"
(cd "$mnt" && sudo find . -xdev -type f -print0) >"$before"
# mods/*.sh tell the bases apart by this list (modlib.sh, is_nano_base): without it, those for Nano
# would skip and the others take the 1.2 release's files, and the build would end well.
[[ -z "${SYSTEM_IMG:-}" || -f "$mnt/system/etc/gammaos/apps.list" ]] ||
  { echo "$SYSTEM_IMG has no /system/etc/gammaos/apps.list: it is no system the mods know" >&2; exit 1; }
for mod in "$ROOT"/mods/*.sh; do
  echo "== $(basename "$mod")"
  bash "$mod" "$mnt/system" "$WORK/cache"
done
same_sources
# The steps from here on run only scripts/, so another file's change no longer matters.
READS=(scripts ':!scripts/aosp')
sources="$(sources_sum)"
df -h "$mnt" | tail -1
written="$WORK/mnt/written.sha256"
(cd "$mnt" && sudo find . -xdev -type f -cnewer "$stamp" -print0 | sudo xargs -0 -r sha256sum) >"$written"
deleted="$WORK/mnt/deleted.list"
LC_ALL=C comm -z -23 <(LC_ALL=C sort -z "$before") <(cd "$mnt" && sudo find . -xdev -type f -print0 | LC_ALL=C sort -z) >"$deleted"
sudo sync -f "$mnt"
sudo umount "$mnt"
mounted=""
wait_for_loop
e2fsck -fn "$system"
# Deleted and replaced files leave their old contents in the free blocks, which
# the PAC carries and 7-Zip compresses (about 500 MB of the download).
python3 -I "$ROOT/scripts/zero_free_blocks.py" "$system"
e2fsck -fn "$system"
python3 -I "$ROOT/scripts/check_image_files.py" "$system" "$written" "$deleted"
# The mods' own button map files: the arcade tables (51-buttonmap-arcade.sh, Nano's base only).
[[ -z "${SYSTEM_IMG:-}" ]] || python3 -I "$ROOT/scripts/check_buttonmap_assets.py" --arcade "$system"

pac="$OUT/RG_Cube_Thimsy_OS_v$VERSION$VARIANT.pac"
echo "writing $pac"
python3 -I "$ROOT/scripts/lptool.py" replace "$super" system_a "$system"
dlkm="$WORK/images/vendor_dlkm_a.img"
python3 -I "$ROOT/scripts/lptool.py" extract "$super" vendor_dlkm_a "$dlkm"
# Only the Nano patch's init.rc loads the LED driver beside the module list.
leds=()
[[ -n "${SYSTEM_IMG:-}" ]] || leds=(--load-leds)
charger=()
[[ "$CHARGE_FIX" == 1 ]] || charger=(--stock-charger)
python3 -I "$ROOT/scripts/patch_vendor_dlkm.py" "${leds[@]}" "${charger[@]}" "$dlkm" "$dlkm.patched"
python3 -I "$ROOT/scripts/lptool.py" replace "$super" vendor_dlkm_a "$dlkm.patched"
rm -f "$dlkm" "$dlkm.patched"
odm="$WORK/images/odm_a.img"
vendor="$WORK/images/vendor_a.img"
python3 -I "$ROOT/scripts/lptool.py" extract "$super" odm_a "$odm"
python3 -I "$ROOT/scripts/lptool.py" extract "$super" vendor_a "$vendor"
if [[ "$COMPOSER_FIX" != 0 ]]; then
  composer=()
  [[ "$COMPOSER_FIX" == 1 ]] || composer=(--ct4k-only)
  python3 -I "$ROOT/scripts/patch_vendor.py" "${composer[@]}" "$vendor" "$vendor.patched"
  python3 -I "$ROOT/scripts/lptool.py" replace "$super" vendor_a "$vendor.patched"
  mv "$vendor.patched" "$vendor"
fi
python3 -I "$ROOT/scripts/odm_sepolicy.py" "$odm" "$system" "$vendor" "$odm.patched"
python3 -I "$ROOT/scripts/lptool.py" replace "$super" odm_a "$odm.patched"
rm -f "$odm" "$odm.patched" "$vendor"
partial="$pac.partial"
cp "$base_pac" "$pac.partial"
python3 -I "$ROOT/scripts/pactool.py" replace "$pac.partial" super_full.img "$super"
vendor_boot="$WORK/images/vendor_boot.img"
python3 -I "$ROOT/scripts/pactool.py" extract "$base_pac" VENDORBOOT "$vendor_boot"
python3 -I "$ROOT/scripts/patch_vendor_boot.py" "$vendor_boot" "$vendor_boot.patched"
for slot in VENDORBOOT VENDORBOOT_B; do
  python3 -I "$ROOT/scripts/pactool.py" replace "$pac.partial" "$slot" "$vendor_boot.patched"
done
rm -f "$vendor_boot"
if [[ "$DOCK_FIX" == 1 ]]; then
  # --tested: the approved image, TH2 (the dock fix and the thermal2 charge temperature steps);
  # with PR_SWAP=1 the pinned image with the power-role swap on (--pr-swap).
  # Both slots get the same image; it stays the partition's size (8 MiB), as replace requires.
  # The check also merges it into the base DT of the vendor_boot this build ships (fdtoverlay).
  dtbo="$WORK/images/dtbo.img"
  dtbo_opts=(--tested)
  [[ "$PR_SWAP" == 1 ]] && dtbo_opts+=(--pr-swap)
  python3 -I "$ROOT/scripts/pactool.py" extract "$base_pac" DTBO "$dtbo"
  python3 -I "$ROOT/scripts/patch_dtbo.py" patch "${dtbo_opts[@]}" "$dtbo" "$dtbo.patched"
  python3 -I "$ROOT/scripts/patch_dtbo.py" check "$dtbo.patched" "$vendor_boot.patched"
  for slot in DTBO DTBO_B; do
    python3 -I "$ROOT/scripts/pactool.py" replace "$pac.partial" "$slot" "$dtbo.patched"
    # The image just checked is what the package holds: a wrong one here can keep a device from starting.
    python3 -I "$ROOT/scripts/pactool.py" extract "$pac.partial" "$slot" "$dtbo.slot"
    cmp "$dtbo.slot" "$dtbo.patched"
  done
  rm -f "$dtbo" "$dtbo.patched" "$dtbo.slot"
fi
rm -f "$vendor_boot.patched"
if [[ -n "${SYSTEM_IMG:-}" ]]; then
  logo="$WORK/images/logo.img"
  python3 -I "$ROOT/scripts/pactool.py" extract "$base_pac" logo.img "$logo"
  nano-bootlogo "$BOOT_LOGO_SVG" "$BOOT_LOGO_FONT" 720 720 "$logo.rgba"
  python3 -I "$ROOT/scripts/bootlogo.py" "$logo" "$logo.rgba" "$logo.new"
  python3 -I "$ROOT/scripts/pactool.py" replace "$pac.partial" logo.img "$logo.new"
  # Fastboot mode shows its own copy of the stock pictures (Anbernic's logo); give it the same.
  python3 -I "$ROOT/scripts/pactool.py" replace "$pac.partial" fbootlogo.img "$logo.new"
  rm -f "$logo" "$logo.rgba" "$logo.new"
fi
python3 -I "$ROOT/scripts/pactool.py" fixcrc "$pac.partial"
python3 -I "$ROOT/scripts/pactool.py" setinfo "$pac.partial" "Thimsy_OS_v$VERSION$VARIANT" RG_Cube_Thimsy_OS
same_sources
# The package is finished: if it can't take its name now, it stays where it is.
partial=""
unnamed() {
  echo "the package is finished, but $1. It is $pac.partial: rename it to $(basename "$pac")" >&2
  exit 1
}
# On disk before it takes the name: after a crash of the PC a .pac there would hold zeros. Opened for
# writing, which sync(1) doesn't do: Windows, where out/ can be, flushes no file that is only read.
python3 -I -c 'import os, sys; f = open(sys.argv[1], "r+b"); os.fsync(f.fileno())' "$pac.partial" ||
  unnamed "the disk did not confirm it (is it full or failing?)"
mv "$pac.partial" "$pac" || unnamed "$pac can't be replaced (does a program have it open?)"
rm -f "$super" "$system"
echo "built $pac: $THIMSY_BUILD_VERSION, release ${THIMSY_RELEASE:-(none)}, commit ${THIMSY_COMMIT:-(none)}$commit_note"
