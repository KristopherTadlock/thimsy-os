#!/bin/sh
# Builds one Thimsy Base target with Buildroot in Docker (IMPLEMENTATION.md E.8;
# FlipBase's build.sh is the pattern).
#
# Usage: linux/build.sh [options] TARGET [make target ...]
#        linux/build.sh [options] card [--dev] DEVICE [DEVICE ...]
#   TARGET     a target of configs/targets.json (python3 tools/defconfig.py --list):
#              a CPU tier's userland with its GPU packs, or a family's hardware pack
#   card       re-runs the post-image step of an already built hardware pack
#              (Buildroot's target-post-image) with THIMSY_DEVICES=DEVICE..., so
#              only those devices' cards are put together again; the devices are
#              board/<family>/devices/<id>.json of one family, and the hardware
#              target is the one whose BR2_ROOTFS_POST_SCRIPT_ARGS has
#              --family=<family>; --dev takes the family's *_dev target, whose
#              cards carry the development tier (CU-FIRST-BOOT-15), and without
#              it that target is passed over. No --publish, --clean or make targets.
#   --publish  a public build: only a target marked "publish": true (a release),
#              from a clean tree at a tagged commit; adds legal-info and a git
#              archive of the whole repository (decisions D16, I37, I41).
#              Implies --clean (and empties images/<target>/). A hardware
#              pack also needs its tier's images/thimsy-build.stamp to say
#              the tier was built with --publish at this commit
#   (a finished build of "all" writes output-<target>/images/thimsy-build.stamp:
#   sha, version, target, publish, dirty; any other run removes it, as the tree
#   no longer matches the images. A hardware pack warns when its tier's differs
#   and is refused when there is none; card also needs the hardware pack's own,
#   at this commit)
#   --fetch    a first download, no build (BUILD-4): make source, and the extract
#              step of each package with a licence file whose hash waits, in its
#              own output tree output-<target>-fetch, with
#              BR2_DOWNLOAD_FORCE_CHECK_HASHES off in that tree's defconfig only
#              and the downloads whose hashes wait (tools/pin_hashes.py
#              --placeholders) in BR_NO_CHECK_HASH_FOR (external.mk); then
#              tools/pin_hashes.py --check fills the placeholders from dl/ and that
#              tree and stops on a hash that does not match. Writes no stamp and
#              no images; real builds keep every check (G2d-7). No --publish,
#              card or make targets
#   --dry-run  print the steps in order and run none of them
#   --clean    start from an empty output tree
#   --force=I-checked-no-android-build-runs
#              passed to tools/build_guard.sh: skips its memory and load checks only
#   -h, --help
#
# Order: the target's own checks (it exists, its defconfig is current, the
# files it names exist, --publish only for a publish target); then
# tools/build_guard.sh, which refuses while the Android build may be running
# and holds /mnt/wsl/thimsy-build.lock for the rest of the run; then every test
# of the image (tests/before_build.sh, not again where they passed on exactly
# these files), and a failure stops the build before it makes or empties
# anything (--fetch, and make targets that make no image, run none;
# THIMSY_TEST_IMAGE=both runs Android's too, for scripts/build_both.sh); then git archive
# tarballs of libthimsy/ and nano/ at HEAD and the exported Nano assets (with
# the Colorful theme prepared as Android prepares it, OA-1), with hash files,
# into the download directory (E.1: the recipes build from them, so legal-info
# saves them and nothing untracked reaches an image); then Buildroot
# in a debian:trixie-slim container, as an amd64 cross build.
# Make targets default to "all sdk" for a tier (the hardware packs build with
# its SDK) and "all" for a hardware pack; so do words that only set variables
# (BR2_JLEVEL=4).
#
# A second run without --clean continues in the same output tree. Buildroot
# itself never builds a package again because its patches, recipe or our files
# in it changed, so tools/tree_changes.py names those, and they and what depends
# on them are cleaned first; a changed option is only named in a warning, in every
# run until --clean. A tree with no record of what it was built from is refused.
#
# THIMSY_WORK (default <repo>/work/linux): dl/ (downloads; dl/thimsy-src/ the
#   tarballs, dl/colorful-theme/ the theme's), images/<target>/ and build logs.
# THIMSY_BUILD_DIR (default <work>/build): Buildroot, the output trees, ccache
#   and the unpacked SDK. ext4 only: never under /mnt/<drive> (plan section 10).
# THIMSY_PYTHON (default python3) runs tools/defconfig.py.
# THIMSY_RELEASE (for example "test 48") names the build within its version, as
#   Android's scripts/build.sh does: ro.thimsy.release, which Nano's System
#   Information shows after the version ("Thimsy 0.1.0 test 48"). Up to 40
#   letters, digits, dots, hyphens and underscores in words split by single
#   spaces; empty leaves it out.
# THIMSY_OS_VERSION overrides ro.thimsy.version (default: the newest Linux
#   release tag, v and a digit, git describe reaches, without its v; with no
#   such tag, 0.0.0-dev; 20-build-props.sh). A --publish build takes HEAD's
#   own tag, which must be v and a digit, and refuses an override that differs.
# Both a dry run and a build say what System Information will show (the
#   "version" step: "Thimsy 0.1.0 test 48" and "Commit 4bf96ed").
# THIMSY_PANEL_CONSOLE=1, for a *_hw_dev target only: a test card whose panel
#   shows the kernel's text (board/rk3566/post-image.d/25-boot-img.sh), to see
#   why a card stops before init. Without it the panel stays black then and the
#   card keeps no log: that text is on the serial port only.
# THIMSY_SS_CREDS names the ScreenScraper developer credentials file (default
#   <repo>/keys/screenscraper_dev.local.txt, gitignored; an ext4 clone has no
#   keys/, so name the Windows checkout's file): when it exists, Nano gets the
#   obfuscated credentials (OA-59, tools/ss_creds.py); without it, none.
# The container exports THIMSY_BUILD_TARGET=<target>, THIMSY_GIT_SHA,
# THIMSY_VERSION (the tag with --publish, else git describe), THIMSY_COMMIT
# (Android's form: 7 hex digits, "-dirty" with uncommitted changes to tracked
# files), THIMSY_RELEASE, THIMSY_OS_VERSION and, for card, THIMSY_DEVICES to the
# post-build and post-image scripts.
# Buildroot gets the build-time defconfig, tools/defconfig.py --build TARGET
# (the committed configs/<target>_defconfig plus configs/fragments/features/
# and each board/<family>/linux.d expanded; CU-REG-BUILD), written to
# THIMSY_BUILD_DIR/thimsy-defconfig-<target>.
#
# make defconfig's warnings are shown, and tools/defconfig.py --verify-config
# stops the build when the .config lacks a value the build-time defconfig sets
# (a symbol Buildroot does not have, or one whose dependencies are not met;
# BUILD-7); a real build also stops unless BR2_DOWNLOAD_FORCE_CHECK_HASHES=y.
#
# Exit status: 0 built (or dry run), 1 the build failed, 2 usage or an unknown
# target, 3 refused by the guard, 4 refused by the target's checks.
set -eu

HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/.." && pwd)"
# Buildroot: FlipBase's pin (plan 3.1), so its tree merges without a version move.
BR_VERSION="2026.08.2"
BR_SHA256="bc9497c8e3a734c277e541e2f7fcf9a6275dc92f75bd2f753b05981c54be8705"
DOCKER_IMAGE="debian:trixie-slim"
# The container's name: build_guard.sh refuses while one named thimsy-*build* runs,
# so a container that outlives this script still keeps other builds away.
CONTAINER="thimsy-linux-build"
PLATFORM="linux/amd64"
PY="${THIMSY_PYTHON:-python3}"
WORK="${THIMSY_WORK:-$REPO/work/linux}"
BUILD_DIR="${THIMSY_BUILD_DIR:-$WORK/build}"
SDK_NAME="aarch64-buildroot-linux-gnu_sdk-buildroot"
# The obfuscated ScreenScraper header (OA-59), under THIMSY_BUILD_DIR (/build in
# the container); SS_CREDS_H is its container path when there is one.
SS_DIR="thimsy-secrets"
SS_HEADER="NanoScraperDevCreds.gen.h"
SS_CREDS_H=""
# What the archives below take from HEAD, not from the files.
FROM_HEAD="libthimsy nano mods scripts tools/yabasanshiro2"
TEST_IMAGE="${THIMSY_TEST_IMAGE:-linux}"

say() { printf 'build.sh: %s\n' "$*" >&2; }
die() { code="$1"; shift; say "$*"; exit "$code"; }

case "$TEST_IMAGE" in linux | both) ;; *) die 2 "THIMSY_TEST_IMAGE=$TEST_IMAGE: linux or both" ;; esac

publish=0 dry=0 clean=0 force="" guarded=0 fetch=0
while [ $# -gt 0 ]; do
  case "$1" in
    --publish) publish=1 ;;
    --dry-run) dry=1 ;;
    --fetch) fetch=1 ;;
    --clean) clean=1 ;;
    --force=*) force="$1" ;;
    --guarded) guarded=1 ;;  # internal: re-run by build_guard.sh, holding the lock
    -h | --help) sed -n '2,/^# target, 3 refused/p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    --) shift; break ;;
    -*) die 2 "unknown option $1 (see --help)" ;;
    *) break ;;
  esac
  shift
done
[ $# -ge 1 ] || die 2 "no target given (see --help; tools/defconfig.py --list)"
TARGET="$1"
shift
MAKE_TARGETS="$*"
DEVICES=""
if [ "$fetch" = 1 ]; then
  [ "$TARGET" != card ] || die 2 "--fetch: card re-runs a built pack's post-image and downloads nothing"
  [ "$publish" = 0 ] || die 2 "--fetch downloads only; a public build is a real build (--publish)"
  [ -z "$MAKE_TARGETS" ] || die 2 "--fetch takes no make targets (it runs make source and the extract steps)"
fi
if [ "$TARGET" = card ]; then
  # card DEVICE...: the family from the device JSONs, the hardware target from
  # the defconfig whose post-script arguments name that family.
  dev=0
  if [ "${1:-}" = --dev ]; then dev=1; shift; fi
  [ $# -ge 1 ] || die 2 "card: no device given (board/<family>/devices/<id>.json)"
  [ "$publish" = 0 ] || die 2 "card: --publish builds whole targets, not single cards"
  [ "$clean" = 0 ] || die 2 "card: --clean would remove the hardware pack card needs"
  family=""
  for d in "$@"; do
    case "$d" in
      "" | -* | *[!a-z0-9-]*) die 2 "card: bad device id '$d' (lower case letters, digits and -)" ;;
    esac
    found=""
    for f in "$HERE"/board/*/devices/"$d".json; do
      if [ -f "$f" ]; then found="$f"; fi
    done
    [ -n "$found" ] || die 2 "card: no board/*/devices/$d.json"
    fam="$(basename "$(dirname "$(dirname "$found")")")"
    [ -z "$family" ] || [ "$fam" = "$family" ] ||
      die 2 "card: $d is a $fam device, not $family: one family per run"
    family="$fam"
    case " $DEVICES " in *" $d "*) ;; *) DEVICES="${DEVICES:+$DEVICES }$d" ;; esac
  done
  hw=""
  for c in "$HERE"/configs/*_defconfig; do
    if grep -q "^BR2_ROOTFS_POST_SCRIPT_ARGS=\".*--family=$family[\" ]" "$c"; then
      t="$(basename "$c" _defconfig)"
      case "$dev:$t" in 0:*_dev) continue ;; 1:*_dev) ;; 1:*) continue ;; esac
      hw="${hw:+$hw }$t"
    fi
  done
  case "$hw" in
    "") [ "$dev" = 0 ] || die 2 "card: --dev: no *_dev hardware target builds family $family"
      die 2 "card: no hardware target builds family $family (configs/*_defconfig)" ;;
    *" "*) die 2 "card: several hardware targets build family $family: $hw" ;;
  esac
  TARGET="$hw"
  MAKE_TARGETS="target-post-image"
fi

# step NAME TEXT: one line of the plan. A dry run prints it; a real run logs it.
step() {
  if [ "$dry" = 1 ]; then printf '%s: %s\n' "$1" "$2"; else say "$1: $2"; fi
}
# version_step: what System Information will show (NanoSysInfo.h's rule:
# "Thimsy " + ro.thimsy.version, then ro.thimsy.release; "Commit " +
# ro.thimsy.commit), from the values the container gets (W40-D15g).
version_step() {
  if [ -n "$OS_VERSION" ]; then
    vshow="$OS_VERSION"
    vnote="ro.thimsy.version=$OS_VERSION"
  else
    vshow="0.0.0-dev"
    vnote="no v tag; 20-build-props.sh makes ro.thimsy.version from \"$VERSION\", 0.0.0-dev unless it starts with a digit"
  fi
  step version "System Information shows \"Thimsy $vshow${RELEASE:+ $RELEASE}\"${COMMIT:+ and \"Commit $COMMIT\"} ($vnote${RELEASE:+, ro.thimsy.release=$RELEASE}${COMMIT:+, ro.thimsy.commit=$COMMIT})"
}
# check TEXT: a refusal that a dry run reports and continues past.
check() {
  if [ "$dry" = 1 ]; then printf 'check: would refuse: %s\n' "$1"; else die 4 "refused: $1"; fi
}

# -- The target's own checks: read-only and quick, before the guard. ---------
info="$("$PY" "$HERE/tools/defconfig.py" --info "$TARGET")" ||
  die 2 "unknown target $TARGET; known: $("$PY" "$HERE/tools/defconfig.py" --list | tr '\n' ' ')"
field() { printf '%s\n' "$info" | sed -n "s/^$1=//p"; }
KIND="$(field kind)"
SDK_FROM="$(field sdk_from)"
if [ "$publish" = 1 ] && [ "$(field publish)" != true ]; then
  die 4 "refused: --publish: $TARGET is not marked \"publish\": true in configs/targets.json; publishable: $("$PY" "$HERE/tools/defconfig.py" --list --publish | tr '\n' ' ')"
fi
[ "$(field errors)" = 0 ] || die 4 "refused: $TARGET's fragments do not merge (tools/defconfig.py --check)"
"$PY" "$HERE/tools/defconfig.py" --check >/dev/null 2>&1 ||
  check "the defconfigs are stale or the tree fails its lint: run tools/defconfig.py --check"
missing="$(field missing)"
[ -z "$missing" ] || check "$TARGET needs files that do not exist yet: $missing"
case "$REPO" in
  /mnt/[a-z]/* | /[a-z]/*) check "the tree is on a Windows drive ($REPO); build from an ext4 clone" ;;
esac
case "$BUILD_DIR" in
  /mnt/[a-z]/* | /[a-z]/*) check "THIMSY_BUILD_DIR is on a Windows drive ($BUILD_DIR); use ext4" ;;
esac
TAG=""
SHA="$(git -C "$REPO" rev-parse HEAD 2>/dev/null || echo unknown)"
DIRTY=0
[ -z "$(git -C "$REPO" status --porcelain 2>/dev/null)" ] || DIRTY=1
if [ "$publish" = 1 ]; then
  [ "$DIRTY" = 0 ] || check "--publish needs a clean tree (git status shows changes)"
  # A release is tagged v and a digit ("v0.1.0"); its version, without the v,
  # is what System Information shows ("Thimsy 0.1.0 test 48", W40-D15g).
  TAG="$(git -C "$REPO" describe --exact-match --tags --match 'v[0-9]*' HEAD 2>/dev/null)" ||
    check "--publish needs HEAD to carry a release tag, v and a digit (v0.1.0)"
  # Buildroot never removes what an earlier build put in an output tree, so a
  # public build starts from an empty one (security-2, build-integration-3).
  clean=1
fi
# ro.thimsy.build.version (post-build.d/20-build-props.sh: the container has
# linux/ only, not the repository's .git).
VERSION="${TAG:-$(git -C "$REPO" describe --tags --always --dirty 2>/dev/null || echo 0.0.0-dev)}"
# ro.thimsy.build.date, System Information's Build Date: the commit's time
# (empty without git: 20-build-props.sh then takes SOURCE_DATE_EPOCH, which
# Buildroot sets to its own release's date).
BUILD_EPOCH="$(git -C "$REPO" log -1 --format=%ct HEAD 2>/dev/null || true)"
# ro.thimsy.release and ro.thimsy.commit, as Android's scripts/build.sh and
# mods/05-version.sh make them (S-7): the release name the builder gives, and
# the commit with -dirty when tracked files differ from it.
RELEASE="${THIMSY_RELEASE:-}"
if [ -n "$RELEASE" ]; then
  case "$RELEASE" in
    " "* | *" " | *"  "* | *[!A-Za-z0-9._\ -]*)
      die 2 "THIMSY_RELEASE must be up to 40 letters, digits, dots, hyphens and underscores, in words split by single spaces: \"$RELEASE\"" ;;
  esac
  [ "${#RELEASE}" -le 40 ] || die 2 "THIMSY_RELEASE is longer than 40 characters: \"$RELEASE\""
fi
COMMIT="${THIMSY_COMMIT-$(git -C "$REPO" rev-parse --short=7 HEAD 2>/dev/null || true)}"
if [ -z "${THIMSY_COMMIT+set}" ] && [ -n "$COMMIT" ] &&
  ! git -C "$REPO" diff --quiet HEAD -- 2>/dev/null; then
  COMMIT="$COMMIT-dirty"
fi
# Android's rule (05-version.sh): 7 to 40 hex digits, optionally -dirty.
hex="${COMMIT%-dirty}"
case "$hex" in
  "") [ -z "$COMMIT" ] || die 2 "THIMSY_COMMIT must be a git commit hash, optionally with -dirty: \"$COMMIT\"" ;;
  *[!0-9a-f]*) die 2 "THIMSY_COMMIT must be a git commit hash, optionally with -dirty: \"$COMMIT\"" ;;
  *) { [ "${#hex}" -ge 7 ] && [ "${#hex}" -le 40 ]; } ||
       die 2 "THIMSY_COMMIT must be 7 to 40 hex digits, optionally with -dirty: \"$COMMIT\"" ;;
esac
OS_VERSION="${THIMSY_OS_VERSION:-}"
# Default: the newest Linux release tag (v and a digit) git describe reaches,
# without its v. The stock firmware's tag v.1.0.0-ANBERNICRGCUBE never matches.
# With no such tag OS_VERSION stays empty and 20-build-props.sh writes
# 0.0.0-dev (CU-REG-BUILD-10).
if [ -n "$TAG" ]; then
  # A public build shows its own tag's version, never an override.
  [ -z "$OS_VERSION" ] || [ "$OS_VERSION" = "${TAG#v}" ] ||
    check "--publish: THIMSY_OS_VERSION=$OS_VERSION differs from HEAD's tag $TAG"
  OS_VERSION="${TAG#v}"
fi
if [ -z "$OS_VERSION" ]; then
  OS_VERSION="$(git -C "$REPO" describe --tags --match 'v[0-9]*' --abbrev=0 2>/dev/null | sed 's/^v//')"
fi
# A hardware pack's cards carry its tier's root (card.sh: output-<sdk_from>/
# images). The tier writes images/thimsy-build.stamp when it is built; a public
# hardware pack needs a public tier build of this very commit
# (build-integration-4, security-2).
STAMP_NAME="thimsy-build.stamp"
if [ "$KIND" = hw ]; then
  stamp="$BUILD_DIR/output-$SDK_FROM/images/$STAMP_NAME"
  sget() { sed -n "s/^$1=//p" "$stamp" 2>/dev/null | head -n 1; }
  tsha="$(sget sha)" tpub="$(sget publish)" tdirty="$(sget dirty)"
  twhy="$SDK_FROM's images ($stamp) are from ${tsha:-an unknown build} (publish=${tpub:-?}, dirty=${tdirty:-?}), HEAD is $SHA"
  if [ "$publish" = 1 ]; then
    { [ "$tsha" = "$SHA" ] && [ "$tpub" = 1 ] && [ "$tdirty" = 0 ]; } ||
      check "--publish $TARGET: $twhy; run linux/build.sh --publish $SDK_FROM first"
  elif [ "$guarded" = 1 ] && [ "$fetch" = 0 ] && { [ "$tsha" != "$SHA" ] || [ "$tdirty" != 0 ]; }; then
    say "warning: $twhy: the cards will carry that root"
  fi
fi
# The output tree: a fetch run has its own, so its defconfig without the forced
# hash checks never reaches a real build's tree.
OUT_NAME="output-$TARGET"
if [ "$fetch" = 1 ]; then
  OUT_NAME="output-$TARGET-fetch"
  MAKE_TARGETS="source"
else
  goals=""
  for w in $MAKE_TARGETS; do
    case "$w" in -* | *=*) ;; *) goals="$goals $w" ;; esac
  done
  if [ -z "$goals" ]; then
    if [ "$KIND" = tier ]; then goals="all sdk"; else goals="all"; fi
    MAKE_TARGETS="${MAKE_TARGETS:+$MAKE_TARGETS }$goals"
  fi
fi
# Cards are put together from the tier's images, and by "card" from the hardware
# pack's: a build that failed or stopped leaves older or half-made ones there,
# and no stamp.
case "$KIND  $MAKE_TARGETS " in
  "hw "*" all "* | "hw "*" target-post-image "*)
    [ "$publish" = 1 ] || [ -n "$tsha" ] ||
      check "$SDK_FROM has no finished build ($stamp): the cards would carry an older root; run linux/build.sh $SDK_FROM first" ;;
esac
if [ -n "$DEVICES" ]; then
  csha="$(sed -n "s/^sha=//p" "$BUILD_DIR/$OUT_NAME/images/$STAMP_NAME" 2>/dev/null | head -n 1)"
  [ "$csha" = "$SHA" ] ||
    check "card: $TARGET's last finished build is from ${csha:-no commit}, HEAD is $SHA: run linux/build.sh $TARGET first"
fi
# Nothing says which packages of such a tree are out of date, and going on would
# record it as made from this commit. Nor does anything say what another Buildroot
# changed: a package it did not touch keeps its copy of an older library.
if [ -z "$DEVICES" ] && [ "$fetch" = 0 ] && [ "$clean" = 0 ] && [ -d "$BUILD_DIR/$OUT_NAME/per-package" ]; then
  if [ ! -f "$BUILD_DIR/$OUT_NAME/thimsy-tree.json" ]; then
    check "$OUT_NAME has no record of what its packages were built from (thimsy-tree.json): start over with --clean"
  elif ! grep -qF "\"buildroot\": \"$BR_VERSION\"" "$BUILD_DIR/$OUT_NAME/thimsy-tree.json"; then
    check "$OUT_NAME was built with another Buildroot than $BR_VERSION: start over with --clean"
  fi
fi
[ "$publish" = 0 ] || MAKE_TARGETS="$MAKE_TARGETS legal-info"

# -- The guard, before any work. It re-runs this script holding the lock. ----
if [ "$guarded" = 0 ]; then
  step guard "sh tools/build_guard.sh${force:+ $force} -- (this script, holding the build lock)"
  if [ "$dry" = 0 ]; then
    if [ -n "$DEVICES" ]; then
      # shellcheck disable=SC2086
      set -- card $DEVICES
    else
      set -- "$TARGET" "$@"
    fi
    [ "$clean" = 0 ] || set -- --clean "$@"
    [ "$publish" = 0 ] || set -- --publish "$@"
    [ "$fetch" = 0 ] || set -- --fetch "$@"
    # Forced past the memory check, the tests are too (they ask the guard again).
    [ -z "$force" ] || export THIMSY_GUARD_MEM_FLOOR_KB=0 THIMSY_GUARD_LIGHT_MEM_FLOOR_KB=0
    exec sh "$HERE/tools/build_guard.sh" ${force:+"$force"} -- sh "$HERE/build.sh" --guarded "$@"
  fi
fi
# What the build will call itself: printed in a dry run, logged by the guarded run.
version_step

# -- The image's tests, before anything is made or emptied. -------------------
tests=0
if [ "$fetch" = 0 ]; then
  set -f
  for w in $MAKE_TARGETS; do
    case "$w" in
      -* | *=* | legal-info | source | *-source | *-extract | *-patch | *-configure | *-dirclean | *-reconfigure | \
        *-rebuild | *-legal-info | *-show-* | show-* | graph-* | *config | printvars) ;;   # no image
      *) tests=1 ;;
    esac
  done
  set +f
fi
if [ "$tests" = 1 ]; then
  # The image is made from HEAD (the archives below) and the tests read the files: with an edit there they
  # would say nothing of the image.
  [ -z "$(git -C "$REPO" status --porcelain -- $FROM_HEAD 2>/dev/null)" ] ||
    check "uncommitted changes in $FROM_HEAD: the image is built from the last commit, but its tests would read the changed files; commit or stash them (git status)"
  step tests "tests/before_build.sh $TEST_IMAGE (a test that fails stops the build here)"
  if [ "$dry" = 0 ]; then
    mkdir -p "$WORK"
    # This run holds the build lock, which the tests' own guard would take for another build's.
    THIMSY_GUARD_LOCK="$WORK/tests-guard.lock" bash "$REPO/tests/before_build.sh" "$TEST_IMAGE" ||
      die 1 "the tests failed: no image is made"
  fi
fi

# run CMD...: run it, or print it in a dry run.
run() {
  if [ "$dry" = 1 ]; then return 0; fi
  "$@"
}
sha256() { sha256sum "$1" | cut -d' ' -f1; }

DL="$WORK/dl"
SRC="$DL/thimsy-src"
IMAGES="$WORK/images/$TARGET"
# A public build's images directory holds only what this run writes.
[ "$publish" = 0 ] || step clean "rm -rf images/$TARGET and /build/output-$TARGET (--publish implies --clean)"
[ "$publish" = 0 ] || run rm -rf "$IMAGES"
run mkdir -p "$SRC" "$IMAGES" "$BUILD_DIR"
# The container builds from a copy of linux/ (file times kept: Buildroot compares
# them), so a checkout or an edit during the hours it runs reaches no image.
TREE="$BUILD_DIR/thimsy-tree"
run rm -rf "$TREE"
run cp -a "$HERE" "$TREE"
# What the tarballs below are made of, for tools/tree_changes.py.
ARCHIVES="$BUILD_DIR/thimsy-archives-$TARGET"
[ "$dry" = 1 ] || : >"$ARCHIVES"

# -- Buildroot itself, checked against its pinned hash. -----------------------
BR_TAR="$DL/buildroot-$BR_VERSION.tar.xz"
[ -n "$DEVICES" ] || step buildroot "buildroot-$BR_VERSION.tar.xz into $DL, sha256 $BR_SHA256"
if [ "$dry" = 0 ] && [ -z "$DEVICES" ] && [ "$(sha256 "$BR_TAR" 2>/dev/null)" != "$BR_SHA256" ]; then
  curl -fSL --retry 3 -o "$BR_TAR" "https://buildroot.org/downloads/buildroot-$BR_VERSION.tar.xz"
  [ "$(sha256 "$BR_TAR")" = "$BR_SHA256" ] || die 1 "buildroot: bad sha256"
fi

# -- Source tarballs (E.1) and their hash files. ------------------------------
# hashfile PKG FILE: Buildroot reads <global patch dir>/<pkg>/<pkg>.hash, and the
# container adds dl/thimsy-src/hash to BR2_GLOBAL_PATCH_DIR. The lines of
# package/PKG/extra-downloads.hash (the package's other downloads) go in too.
hashfile() {
  mkdir -p "$SRC/hash/$1"
  printf '# Written by linux/build.sh for %s at %s\nsha256  %s  %s\n' \
    "$1" "$SHA" "$(sha256 "$SRC/$2")" "$2" >"$SRC/hash/$1/$1.hash"
  if [ -f "$HERE/package/$1/extra-downloads.hash" ]; then
    grep -v '^#' "$HERE/package/$1/extra-downloads.hash" >>"$SRC/hash/$1/$1.hash" || true
  fi
}
# archive PKG NAME DIR: git archive of DIR at HEAD as NAME-<sha>.tar.gz. PKG "-"
# for a tarball a recipe unpacks itself, not a download: no hash file.
archive() {
  step archive "git archive HEAD:$3 -> dl/thimsy-src/$2-$SHA.tar.gz (package $1)"
  [ "$dry" = 0 ] || return 0
  git -C "$REPO" cat-file -e "HEAD:$3" 2>/dev/null || die 1 "$3/ is not in HEAD"
  git -C "$REPO" archive --format=tar.gz --prefix="$2-$SHA/" \
    -o "$SRC/$2-$SHA.tar.gz" "HEAD:$3"
  printf '%s=%s\n' "$2" "$3" >>"$ARCHIVES"
  [ "$1" = - ] || hashfile "$1" "$2-$SHA.tar.gz"
}
if [ -n "$DEVICES" ]; then
  step card "$TARGET's post-image again, for $DEVICES (no sources or Buildroot download: the tree is built)"
else
archive libthimsy libthimsy libthimsy
archive thimsy-nano nano nano
# The shipped emulator definitions (CU-EMU-DEFS), package thimsy-emulators.
archive thimsy-emulators emulators mods/emulators
# The universal hotkey profiles, package thimsy-hotkeys (CU-W40-D2-1).
archive thimsy-hotkeys hotkeys mods/hotkeys
# Thimsy's 4:3 and 8:7 Cropped presets, which the retroarch package unpacks
# beside RetroArch's own shaders (CU-RA-PATCH-7).
archive - retroarch-presets mods/retroarch-shaders
# Thimsy's YabaSanshiro 2 fork and Linux frontend, which the
# yabasanshiro2 package unpacks and applies (CU-YABA2-LINUX-1). A
# package archive, not "-": the recipe takes it as an extra download,
# so legal-info saves it as corresponding source beside the upstream
# tarball, and the hash file written here (plus the package's
# extra-downloads.hash lines) is the one Buildroot reads.
archive yabasanshiro2 yabasanshiro2 tools/yabasanshiro2
# Thimsy's shaders for the emulators (owner54-6, CU-BORDER-DEFAULT): its border
# shader and sharp-bilinear-simple, the same files Android's mods/54-shaders.sh
# ships, which the retroarch package installs in shaders_glsl/thimsy (and
# shaders_slang/thimsy) for the Linux provisioning rules to select once
# (CU-SYNC56-7).
archive - emulator-shaders mods/shaders/thimsy
# The border shader in PPSSPP's form, for the ppsspp package.
archive - ppsspp-shaders mods/shaders/ppsspp
# The emulators' player limits (mods/gammapad/players.txt), shared with
# Android's gammapad, which the thimsy-padd package installs for its player
# slots (OA-85).
archive - gammapad mods/gammapad
# RetroArch's per-game multitap table (mods/retroarch-multitap/games.json),
# shared with Android, which the thimsy-hotkeys package installs for Nano's
# once-files (OA-86).
archive - retroarch-multitap mods/retroarch-multitap
# Joey64's first-run writers (mods/joey64/seed.sh), shared with Android's setup
# hook, which the joey64 package installs beside its Linux first run
# (CU-JOEY64-LINUX-4).
archive - joey64-seed mods/joey64
# The assets: nano_tree.py's export (tracked files plus the fetched upstream
# assets, decision I2), filtered through package/thimsy-data/assets.list before
# it is packed reproducibly. Everything committed ships (OA-64 A45: no licence
# gate); the list leaves out only the originals ASSETS.md records a replacement
# for, so the tarball legal-info saves and --publish publishes holds the
# replacements' sources, not those originals (security-1). thimsy-data's
# install applies the same list again.
# export-assets takes its output directory as a positional argument.
step archive "nano_tree.py export-assets, filtered by package/thimsy-data/assets.list -> dl/thimsy-src/nano-assets-$SHA.tar.gz (package thimsy-data)"
step theme "scripts/colorful_theme.sh prepare (HEAD's, downloads in dl/colorful-theme) into the export before the filter, Slate removed, and mods/nano-theme.props as .thimsy-defaults/ (OA-1)"
step arcade "mods/buttonmap-arcade's tables and FinalBurn Neo's licence (HEAD's) into the export's nano_xmb/buttonmap/arcade/ before the filter (W37-arcade)"
step sound "scripts/boot_sound.sh fetch (HEAD's, download in dl/boot-sound) into the export's nano_xmb/audio/esde_boot.mp3 before the filter (W40-D9a)"
step systems "scripts/nano_systems.py --linux (HEAD's) writes the export's gammaos/nano_systems.json before the filter (parity-02)"
if [ "$dry" = 0 ]; then
  [ -f "$REPO/tools/nano-tree/nano_tree.py" ] ||
    die 1 "tools/nano-tree/nano_tree.py is missing (step G0); cannot export the assets"
  assets="$BUILD_DIR/nano-assets-$SHA"
  rm -rf "$assets"
  "$PY" "$REPO/tools/nano-tree/nano_tree.py" export-assets "$assets/export"
  # The default ES-DE theme is Android's (OA-1): Colorful (Simplified), prepared
  # by the script mods/50-nano.sh runs, at HEAD, with the same pins and console
  # pictures, so both builds ship the same tree; the filter below still applies
  # assets.list to it. Slate is not shipped, as on Android.
  git -C "$REPO" archive -o "$assets/theme-src.tar" HEAD scripts/colorful_theme.sh mods/console-pictures scripts/boot_sound.sh \
    scripts/check_buttonmap_assets.py mods/buttonmap-arcade scripts/colorful_tiles.py
  mkdir -p "$assets/theme-src"
  tar -xf "$assets/theme-src.tar" -C "$assets/theme-src"
  theme_sh="$assets/theme-src/scripts/colorful_theme.sh"
  themes="$assets/export/nano_esde_themes"
  rm -f "$themes/slate-es-de.zip"
  mkdir -p "$themes"
  THIMSY_PYTHON="$PY" bash "$theme_sh" prepare "$DL/colorful-theme" "$themes/$(bash "$theme_sh" name)" ||
    die 1 "the Colorful theme could not be prepared (scripts/colorful_theme.sh)"
  THIMSY_PYTHON="$PY" bash "$theme_sh" tiles "$themes/$(bash "$theme_sh" name)" "$themes/colorful-tiles-es-de" ||
    die 1 "the Colorful Tiles theme could not be made (scripts/colorful_tiles.py)"
  # The arcade cores' per-game tables (arcade_controls_plan.md 7.1 and its
  # Android / Linux parity line; W37-arcade), at HEAD: mods/buttonmap-arcade's
  # tables and FinalBurn Neo's licence beside its table (D4), where Android's
  # mods/51-buttonmap-arcade.sh installs them, nano_xmb/buttonmap/arcade/
  # (/system/etc links there). The button map and the arcade remap read them.
  arcade="$assets/export/nano_xmb/buttonmap/arcade"
  mkdir -p "$arcade"
  for f in $(git -C "$REPO" ls-tree --name-only HEAD mods/buttonmap-arcade/); do
    case "${f##*/}" in
      *.tsv | LICENSE.*.txt) git -C "$REPO" show "HEAD:$f" >"$arcade/${f##*/}" || die 1 "$f could not be read at HEAD" ;;
    esac
  done
  if [ -s "$arcade/fbneo.tsv" ] && [ ! -s "$arcade/LICENSE.fbneo.txt" ]; then
    die 1 "fbneo.tsv without LICENSE.fbneo.txt: FinalBurn Neo's data needs its licence beside it"
  fi
  # The ES-DE home's startup sound (FEATURE-GAPS E-19; W40-D9a), the file
  # Android's mods/57-boot-sound.sh installs, by the same script and pin at
  # HEAD: Nano plays it from nano_xmb/audio/ (/system/etc links there).
  # assets.list keeps it (ASSETS.md:172).
  sound="$(bash "$assets/theme-src/scripts/boot_sound.sh" fetch "$DL/boot-sound")" ||
    die 1 "the ES-DE startup sound could not be fetched (scripts/boot_sound.sh)"
  mkdir -p "$assets/export/nano_xmb/audio"
  cp "$sound" "$assets/export/nano_xmb/audio/esde_boot.mp3"
  # The game systems list (parity-02): Android's mods/nano-systems.txt through
  # HEAD's scripts/nano_systems.py --linux, keeping the systems a shipped
  # emulator definition lists, so a fresh Linux home lists the same systems
  # as Android minus what Linux cannot run. The catalog and icons are the
  # export's; the script, the list and the definitions are HEAD's, so the
  # file follows the commit being built. Installed at
  # /usr/share/thimsy/system/etc/gammaos/nano_systems.json (assets.list),
  # which /system/etc links to: Nano's kBundledSystems.
  git -C "$REPO" archive -o "$assets/systems-src.tar" HEAD \
    scripts/nano_systems.py mods/nano-systems.txt mods/emulators
  mkdir -p "$assets/systems-src" "$assets/export/gammaos"
  tar -xf "$assets/systems-src.tar" -C "$assets/systems-src"
  "$PY" -I "$assets/systems-src/scripts/nano_systems.py" --linux "$assets/systems-src/mods/emulators" \
    "$assets/systems-src/mods/nano-systems.txt" "$assets/export/nano_xmb/daijishou" \
    "$assets/export/nano_xmb/icons_retroarch" - - "$assets/export/gammaos/nano_systems.json" ||
    die 1 "the game systems list could not be written (scripts/nano_systems.py --linux)"
  rm -rf "$assets/systems-src" "$assets/systems-src.tar"
  # The licence texts legal-info saves with the package (thimsy-data.mk's
  # LICENSE_FILES), at HEAD like the rest: ATTRIBUTION.md, NOTICE and the
  # texts of mods/licenses, which Android's image has too.
  mkdir -p "$assets/licences"
  for f in ATTRIBUTION.md NOTICE mods/licenses/FontAwesome-OFL.txt mods/licenses/RoundedMplus-OFL.txt \
    mods/licenses/ES-DE-MIT.txt mods/licenses/Daijishou-MIT.txt; do
    git -C "$REPO" show "HEAD:$f" >"$assets/licences/${f##*/}" || die 1 "$f is not in HEAD"
  done
  "$PY" "$HERE/tools/assets_allowlist.py" filter --list "$HERE/package/thimsy-data/assets.list" \
    --licence "$assets/licences/ATTRIBUTION.md" --licence "$assets/licences/NOTICE" \
    --licence "$assets/licences/FontAwesome-OFL.txt" --licence "$assets/licences/RoundedMplus-OFL.txt" \
    --licence "$assets/licences/ES-DE-MIT.txt" --licence "$assets/licences/Daijishou-MIT.txt" \
    "$assets/export" "$assets/nano-assets-$SHA"
  # As scripts/build.sh does for Android's image: a lost or empty file of the
  # Button Map (a drawing, a pad table, an arcade table) stops the build.
  "$PY" -I "$assets/theme-src/scripts/check_buttonmap_assets.py" --arcade "$assets/nano-assets-$SHA" ||
    die 1 "the Button Map's files are not complete (scripts/check_buttonmap_assets.py)"
  # Nano's theme settings, the lines Android's build.prop gets (OA-1), at HEAD:
  # thimsy-data installs them as /usr/share/thimsy/persist-defaults.props.
  mkdir -p "$assets/nano-assets-$SHA/.thimsy-defaults"
  git -C "$REPO" show HEAD:mods/nano-theme.props \
    >"$assets/nano-assets-$SHA/.thimsy-defaults/nano-theme.props" || die 1 "mods/nano-theme.props is not in HEAD"
  rm -rf "$assets/export" "$assets/theme-src" "$assets/theme-src.tar"
  epoch="$(git -C "$REPO" log -1 --format=%ct HEAD)"
  tar -C "$assets" --sort=name --mtime="@$epoch" --owner=0 --group=0 --numeric-owner \
    -cf - "nano-assets-$SHA" | gzip -9n >"$SRC/nano-assets-$SHA.tar.gz"
  rm -rf "$assets"
  printf 'nano-assets=sha256:%s\n' "$(sha256 "$SRC/nano-assets-$SHA.tar.gz")" >>"$ARCHIVES"
  hashfile thimsy-data "nano-assets-$SHA.tar.gz"
fi
# The pack-in games (FEATURE-GAPS E-25, CU-W40-D9b-1), package thimsy-packins:
# Android's scripts/bundled_roms.py at HEAD on HEAD's mods/bundled-roms.txt and
# pack-in-media.txt, as mods/30-bundled-roms.sh runs it on the Nano base, but
# with no GammaOS pack ("-": the list takes no game from it), ROMs/ and ES-DE/ at the top, and Nano's index naming
# @GAMES@, the games drive's folder, which D60firstboot fills in. Downloads are
# checked by their sha256 and cached in dl/pack-ins. A game that needs an
# emulator the target's build-time defconfig does not select is left out (needs=).
step packins "scripts/bundled_roms.py (HEAD's, no pack, --root= --device-root=@GAMES@/ --installs=<$TARGET's build defconfig>, nano; downloads in dl/pack-ins) -> dl/thimsy-src/pack-ins-$SHA.tar.gz (package thimsy-packins)"
if [ "$dry" = 0 ]; then
  packins="$BUILD_DIR/pack-ins-$SHA"
  rm -rf "$packins"
  mkdir -p "$packins/src" "$packins/pack-ins-$SHA"
  git -C "$REPO" archive -o "$packins/src.tar" HEAD scripts/bundled_roms.py mods/bundled-roms.txt \
    mods/pack-in-media.txt mods/pack-in-art mods/rom-licenses mods/rom-files
  tar -xf "$packins/src.tar" -C "$packins/src"
  epoch="$(git -C "$REPO" log -1 --format=%ct HEAD)"
  "$PY" "$HERE/tools/defconfig.py" --build "$TARGET" --out "$packins/defconfig" ||
    die 1 "the pack-in games could not be built (tools/defconfig.py --build $TARGET)"
  SOURCE_DATE_EPOCH="$epoch" "$PY" -I "$packins/src/scripts/bundled_roms.py" --root= --device-root=@GAMES@/ \
    --installs="$packins/defconfig" \
    "$packins/src/mods/bundled-roms.txt" - "$packins/out.tar" "$DL/pack-ins" \
    "$packins/src/mods/rom-licenses" "$packins/src/mods/rom-files" "$packins/src/mods/pack-in-media.txt" nano ||
    die 1 "the pack-in games could not be built (scripts/bundled_roms.py)"
  tar -xf "$packins/out.tar" -C "$packins/pack-ins-$SHA"
  # The list names every game's license: the package's LICENSE_FILES.
  cp "$packins/src/mods/bundled-roms.txt" "$packins/pack-ins-$SHA/bundled-roms.txt"
  tar -C "$packins" --sort=name --mtime="@$epoch" --owner=0 --group=0 --numeric-owner \
    -cf - "pack-ins-$SHA" | gzip -9n >"$SRC/pack-ins-$SHA.tar.gz"
  rm -rf "$packins"
  printf 'pack-ins=sha256:%s\n' "$(sha256 "$SRC/pack-ins-$SHA.tar.gz")" >>"$ARCHIVES"
  hashfile thimsy-packins "pack-ins-$SHA.tar.gz"
fi
if [ "$publish" = 1 ]; then
  step archive "git archive HEAD -> images/$TARGET/thimsy-os-$TAG-source.tar.gz (the whole repository, I41)"
  run git -C "$REPO" archive --format=tar.gz --prefix="thimsy-os-$TAG/" \
    -o "$IMAGES/thimsy-os-$TAG-source.tar.gz" HEAD
fi
# The ScreenScraper developer credentials (OA-59): when $THIMSY_SS_CREDS or the
# gitignored keys/screenscraper_dev.local.txt exists, Android's generator
# (nano/gen_ss_creds.py) writes the obfuscated header into the build directory,
# off the repository, dl/ and images/, and thimsy-nano.mk copies it into Nano's
# extracted source before CMake runs. The raw file is only read; the tarballs
# above, the source archive and legal-info never hold it or the header. Without
# the file Nano builds without built-in credentials.
# A fetch run builds nothing, so it reads no credentials.
[ "$fetch" = 1 ] ||
step creds "tools/ss_creds.py prepare: \$THIMSY_SS_CREDS or keys/screenscraper_dev.local.txt -> $SS_DIR/$SS_HEADER, obfuscated (no file: Nano without built-in credentials)"
if [ "$dry" = 0 ] && [ "$fetch" = 0 ]; then
  "$PY" "$HERE/tools/ss_creds.py" prepare --repo "$REPO" --out "$BUILD_DIR/$SS_DIR/$SS_HEADER" \
    --not-under "$DL" --not-under "$WORK/images" >/dev/null ||
    die 1 "the ScreenScraper developer credentials could not be prepared (tools/ss_creds.py)"
  [ ! -f "$BUILD_DIR/$SS_DIR/$SS_HEADER" ] || SS_CREDS_H="/build/$SS_DIR/$SS_HEADER"
fi
fi

# -- The build-time defconfig (CU-REG-BUILD). --------------------------------
# The committed defconfig plus the features fragments, with each linux.d
# directory expanded; the container gives it to Buildroot.
DEFCONFIG_NAME="thimsy-defconfig-$TARGET"
step defconfig "tools/defconfig.py --build $TARGET -> \$THIMSY_BUILD_DIR/$DEFCONFIG_NAME (features: $(field features | sed 's/^$/none/'))"
if [ "$dry" = 0 ]; then
  "$PY" "$HERE/tools/defconfig.py" --build "$TARGET" --out "$BUILD_DIR/$DEFCONFIG_NAME" ||
    die 1 "the build-time defconfig of $TARGET could not be written (tools/defconfig.py --build)"
fi

# -- What this output tree must build again (tools/tree_changes.py). ----------
STATE_NAME="thimsy-tree-$TARGET.json"
REBUILD=""
if [ -z "$DEVICES" ] && [ "$fetch" = 0 ]; then
  step changes "tools/tree_changes.py: the packages whose patches, recipe or files of ours changed since the last build in $OUT_NAME, cleaned with what depends on them"
  if [ "$dry" = 0 ]; then
    REBUILD="$("$PY" "$TREE/tools/tree_changes.py" --repo "$REPO" --commit "$SHA" --archives "$ARCHIVES" --buildroot "$BR_VERSION" \
      --old "$BUILD_DIR/$OUT_NAME/thimsy-tree.json" --out "$BUILD_DIR/$STATE_NAME")" ||
      die 1 "what changed since the last build could not be worked out (tools/tree_changes.py)"
    REBUILD="$(printf '%s' "$REBUILD" | tr '\n' ' ')"
    [ "$clean" = 0 ] || REBUILD=""
    [ -z "$REBUILD" ] || say "changed since the last build in $OUT_NAME: $REBUILD"
  fi
fi
# The tarballs hold HEAD, but are named by the commit read at the start.
[ "$dry" = 1 ] || [ "$(git -C "$REPO" rev-parse HEAD 2>/dev/null || echo unknown)" = "$SHA" ] ||
  die 1 "HEAD moved away from $SHA while the sources were packed: run it again"

# -- Buildroot in Docker. -----------------------------------------------------
envtxt=""
[ -z "$DEVICES" ] || envtxt=" THIMSY_DEVICES=\"$DEVICES\""
[ "${THIMSY_PANEL_CONSOLE:-0}" != 1 ] || envtxt="$envtxt THIMSY_PANEL_CONSOLE=1"
LOG_NAME="build.log"
if [ "$fetch" = 1 ]; then
  LOG_NAME="fetch.log"
  step docker "$DOCKER_IMAGE ($PLATFORM): make O=/build/$OUT_NAME ${TARGET}_defconfig with BR2_DOWNLOAD_FORCE_CHECK_HASHES off in this tree only, tools/defconfig.py --verify-config, then make source and <package>-extract for the packages with a licence file whose hash waits, BR_NO_CHECK_HASH_FOR the downloads whose hashes wait (tools/pin_hashes.py --placeholders; log: images/$TARGET/$LOG_NAME)"
  step pin "tools/pin_hashes.py --check --dl dl --build \$THIMSY_BUILD_DIR/$OUT_NAME/build: the placeholders filled in this tree's hash files, a mismatch stops"
else
  step docker "$DOCKER_IMAGE ($PLATFORM): make O=/build/$OUT_NAME ${TARGET}_defconfig, tools/defconfig.py --verify-config, then make $MAKE_TARGETS (log: images/$TARGET/$LOG_NAME; environment THIMSY_BUILD_TARGET=$TARGET$envtxt)"
fi
[ "$dry" = 0 ] || exit 0
# --init: a stop signal (Ctrl-C, docker stop) ends the build. Without it the shell is
# process 1, which ignores them, and the build goes on alone after the lock is gone.
docker rm "$CONTAINER" >/dev/null 2>&1 || true # a stopped one left behind; never a running one
docker run --rm --init --name "$CONTAINER" --platform "$PLATFORM" \
  -v "$BUILD_DIR":/build -v "$DL":/dl -v "$IMAGES":/images -v "$TREE":/thimsy:ro \
  -e BR_VERSION="$BR_VERSION" -e TARGET="$TARGET" -e KIND="$KIND" -e SDK_FROM="$SDK_FROM" \
  -e SDK_NAME="$SDK_NAME" -e MAKE_TARGETS="$MAKE_TARGETS" -e CLEAN="$clean" \
  -e THIMSY_GIT_SHA="$SHA" -e THIMSY_BUILD_TARGET="$TARGET" -e THIMSY_DEVICES="$DEVICES" \
  -e THIMSY_VERSION="$VERSION" -e THIMSY_DIRTY="$DIRTY" -e PUBLISH="$publish" -e STAMP_NAME="$STAMP_NAME" \
  -e THIMSY_COMMIT="$COMMIT" -e THIMSY_RELEASE="$RELEASE" -e THIMSY_OS_VERSION="$OS_VERSION" \
  -e THIMSY_BUILD_EPOCH="$BUILD_EPOCH" -e THIMSY_PANEL_CONSOLE="${THIMSY_PANEL_CONSOLE:-0}" \
  -e DEFCONFIG_NAME="$DEFCONFIG_NAME" -e FETCH="$fetch" -e OUT_NAME="$OUT_NAME" -e LOG_NAME="$LOG_NAME" \
  -e SS_CREDS_H="$SS_CREDS_H" -e SS_HEADER="$SS_HEADER" -e REBUILD="$REBUILD" -e STATE_NAME="$STATE_NAME" \
  "$DOCKER_IMAGE" sh -euc '
  export DEBIAN_FRONTEND=noninteractive FORCE_UNSAFE_CONFIGURE=1
  apt-get -qq update >/dev/null
  # bison and flex: Buildroot builds its own for the target Mesa, but its
  # host-mesa3d (the shader compiler Panfrost needs) only looks in PATH.
  apt-get -qq install -y --no-install-recommends build-essential file wget cpio unzip \
    rsync bc git ca-certificates python3 perl patch xz-utils bzip2 gzip libncurses-dev \
    cmake bison flex >/dev/null
  B="/build/buildroot-$BR_VERSION"
  # hexdump, which makes C of the prebuilt boot ROMs (libretro-sameboy.mk).
  apt-get -qq install -y --no-install-recommends bsdextrautils >/dev/null
  # A public build never runs a Buildroot tree that somebody may have edited.
  [ "$PUBLISH" = 0 ] || rm -rf "$B"
  if [ ! -d "$B" ]; then
    # Unpacked beside its name first: a cut extraction is never taken for the tree.
    rm -rf /build/.unpack && mkdir /build/.unpack
    tar -xJf "/dl/buildroot-$BR_VERSION.tar.xz" -C /build/.unpack
    mv "/build/.unpack/buildroot-$BR_VERSION" "$B"
  fi
  O="/build/$OUT_NAME"
  # The record first, then the stamps: a half-emptied tree is refused or built, never trusted.
  [ "$CLEAN" = 0 ] || rm -rf "$O/thimsy-tree.json" "$O/build" "$O"
  # Seen by the post-build and post-image scripts (20-build-props.sh, card.sh).
  export THIMSY_BUILD_TARGET THIMSY_GIT_SHA THIMSY_VERSION THIMSY_COMMIT THIMSY_RELEASE THIMSY_OS_VERSION THIMSY_BUILD_EPOCH
  if [ -n "$THIMSY_DEVICES" ]; then
    export THIMSY_DEVICES
    [ -f "$O/.config" ] || { echo "card: $O is not built: run linux/build.sh $TARGET first" >&2; exit 1; }
  else
    unset THIMSY_DEVICES
  fi
  if [ "$KIND" = hw ] && [ -z "${THIMSY_DEVICES:-}" ] && [ "$FETCH" = 0 ]; then
    # A hardware pack builds with the SDK of its tier (hw-common.fragment).
    sdk="/build/output-$SDK_FROM/images/$SDK_NAME.tar.gz"
    [ -f "$sdk" ] || { echo "no SDK at $sdk: build $SDK_FROM first (its default targets include sdk)" >&2; exit 1; }
    rm -rf /build/sdk && mkdir -p /build/sdk && tar -xzf "$sdk" -C /build/sdk
    "/build/sdk/$SDK_NAME/relocate-sdk.sh"
  fi
  # The build-time defconfig build.sh wrote (tools/defconfig.py --build).
  cp "/build/$DEFCONFIG_NAME" /tmp/defconfig
  gpd="$(sed -n "s/^BR2_GLOBAL_PATCH_DIR=\"\(.*\)\"\$/\1/p" /tmp/defconfig)"
  printf "BR2_GLOBAL_PATCH_DIR=\"%s /dl/thimsy-src/hash\"\n" "$gpd" >>/tmp/defconfig
  if [ "$FETCH" = 1 ]; then
    # This run only (BUILD-4): under BR2_DOWNLOAD_FORCE_CHECK_HASHES Buildroot hands
    # its download wrapper an empty BR_NO_CHECK_HASH_FOR, so the downloads whose
    # hashes wait could not be taken. The tree is output-<target>-fetch, never
    # the tree of a real build.
    sed -i "/^BR2_DOWNLOAD_FORCE_CHECK_HASHES=/d; /^# BR2_DOWNLOAD_FORCE_CHECK_HASHES is not set/d" /tmp/defconfig
    echo "# BR2_DOWNLOAD_FORCE_CHECK_HASHES is not set" >>/tmp/defconfig
  fi
  # make defconfig drops what it cannot use with at most a warning: the warnings
  # are shown, and every value the defconfig sets must be in the .config (BUILD-7).
  make -C "$B" O="$O" BR2_EXTERNAL=/thimsy BR2_DEFCONFIG=/tmp/defconfig defconfig >/tmp/defconfig.log 2>&1 ||
    { cat /tmp/defconfig.log >&2; exit 1; }
  grep -i "warning" /tmp/defconfig.log >&2 || true
  python3 /thimsy/tools/defconfig.py --verify-config /tmp/defconfig "$O/.config" || exit 1
  if [ "$FETCH" = 1 ]; then
    ! grep -qx "BR2_DOWNLOAD_FORCE_CHECK_HASHES=y" "$O/.config" ||
      { echo "--fetch: BR2_DOWNLOAD_FORCE_CHECK_HASHES is still on in $O/.config" >&2; exit 1; }
    # The placeholders of the packages this .config enables: their downloads are
    # taken without a hash, and a package with a licence file whose hash waits is
    # extracted, so pin_hashes.py finds the file in the tree. A name that may be
    # either (a .json, COPYING) gets both.
    python3 /thimsy/tools/pin_hashes.py --placeholders --config "$O/.config" >/tmp/placeholders
    nocheck="" extract=""
    while read -r pkg kind f; do
      [ "$kind" = file ] || nocheck="$nocheck $f"
      [ "$kind" = download ] ||
        case " $extract " in *" $pkg-extract "*) ;; *) extract="$extract $pkg-extract" ;; esac
    done </tmp/placeholders
    # shellcheck disable=SC2086
    make -C "$B" O="$O" THIMSY_GIT_SHA="$THIMSY_GIT_SHA" THIMSY_SRC_DIR=/dl/thimsy-src \
      THIMSY_FETCH_NO_CHECK_HASH_FOR="$nocheck" source $extract >"/images/$LOG_NAME" 2>&1 ||
      { tail -40 "/images/$LOG_NAME" >&2; exit 1; }
    exit 0
  fi
  grep -qx "BR2_DOWNLOAD_FORCE_CHECK_HASHES=y" "$O/.config" ||
    { echo "$O/.config lacks BR2_DOWNLOAD_FORCE_CHECK_HASHES=y: a real build checks every download (G2d-7)" >&2; exit 1; }
  # The stamp says which commit the images are from; it goes first, so a failed
  # build leaves none (build.sh reads a tier stamp before a hardware pack).
  [ -n "${THIMSY_DEVICES:-}" ] || rm -f "$O/images/$STAMP_NAME"
  if [ -z "${THIMSY_DEVICES:-}" ]; then
    # Every option that changed between two runs that built something is kept in
    # thimsy-options: a package made before that is not built again until --clean.
    [ ! -f "$O/thimsy-tree.config" ] || diff "$O/thimsy-tree.config" "$O/.config" |
      sed -n "s/^[<>] \(# \)\{0,1\}\(BR2_[A-Za-z0-9_]*\).*/\2/p" >>"$O/thimsy-options"
    cp "$O/.config" "$O/thimsy-tree.config"
    if [ -s "$O/thimsy-options" ]; then
      echo "build.sh: warning: options changed since $O was started; a package built with the old ones is kept, only --clean builds all with the new: $(sort -u "$O/thimsy-options" | tr "\n" " ")" >&2
    fi
  fi
  # built P: the folders package P has in build/, of every version (dirclean knows only
  # the present one). Those of a longer name (linux-headers for linux) are another package.
  built() {
    for d in "$O/build/$1" "$O/build/$1"-*; do
      [ -d "$d" ] || continue
      for l in "$O/per-package/$1"-*; do
        case "${d##*/}" in "${l##*/}" | "${l##*/}"-*) continue 2 ;; esac
      done
      echo "$d"
    done
  }
  # The packages to clean. The list stays in the tree until all are: a run stopped in
  # between leaves the rest to the next one, whatever commit that builds.
  again="$O/thimsy-again"
  for p in $REBUILD; do
    for q in "$p" "host-$p"; do
      if [ -d "$O/per-package/$q" ] || [ -n "$(built "$q")" ]; then echo "$q" >>"$again"; fi
    done
  done
  # Those of ours the .config does not select (any more). Buildroot names no package that
  # is off as a dependent: switched on again later, it would bring the old files it was
  # built with, or count as built with its file in images/ gone (syncthing.erofs, below).
  if [ -z "${THIMSY_DEVICES:-}" ]; then
    for mk in /thimsy/package/*/*.mk /thimsy/gpl/package/*/*.mk; do
      p="$(basename "$mk" .mk)"
      if [ -d "$O/per-package/$p" ] &&
        ! grep -qx "BR2_PACKAGE_$(echo "$p" | tr a-z- A-Z_)=y" "$O/.config"; then echo "$p" >>"$again"; fi
    done
  fi
  # forget P: package P leaves the tree, every version of it.
  forget() {
    built "$1" | while read -r d; do rm -rf "$d"; done
    rm -rf "$O/per-package/$1"
  }
  if [ -s "$again" ]; then
    # A package whose recipe is gone has no make rules to ask or to clean with.
    find "$B" /thimsy/package /thimsy/gpl/package -name "*.mk" >/tmp/recipes
    for p in $(sort -u "$again"); do
      if grep -qF "/${p#host-}/${p#host-}.mk" /tmp/recipes; then
        echo "$p"
      else
        echo "build.sh: removing $p, which has no recipe any more" >&2
        forget "$p"
      fi
    done >"$again.new"
    mv "$again.new" "$again"
  fi
  if [ -s "$again" ]; then
    # Each package has its own copy of the files of those it depends on
    # (BR2_PER_PACKAGE_DIRECTORIES), and the image is put together from all the
    # copies: one left in a dependent would bring the old file back.
    make -s -C "$B" O="$O" THIMSY_GIT_SHA="$THIMSY_GIT_SHA" THIMSY_SRC_DIR=/dl/thimsy-src \
      $(sort -u "$again" | sed "s/\$/-show-recursive-rdepends/") >/tmp/rdepends
    set --
    for p in $(cat "$again" /tmp/rdepends | tr -s " " "\n" | sort -u); do
      case "$p" in rootfs-*) continue ;; esac
      if [ -d "$O/per-package/$p" ] || [ -n "$(built "$p")" ]; then set -- "$@" "$p"; fi
    done
    if [ $# -gt 0 ]; then
      printf "%s\n" "$@" >>"$again"
      echo "build.sh: cleaning: $*" >&2
      make -s -C "$B" O="$O" THIMSY_GIT_SHA="$THIMSY_GIT_SHA" THIMSY_SRC_DIR=/dl/thimsy-src \
        $(printf "%s-dirclean " "$@") >/dev/null
      # A finished folder of another version left here would count as built when the
      # tree goes back to that version, with nothing of it left in per-package/.
      for p in "$@"; do forget "$p"; done
    fi
  fi
  rm -f "$again"
  if [ -z "${THIMSY_DEVICES:-}" ]; then
    cp "/build/$STATE_NAME" "$O/thimsy-tree.json.new"
    mv "$O/thimsy-tree.json.new" "$O/thimsy-tree.json"
  fi
  # "all" builds the images; only then do they match the tree, and get a stamp.
  full=0
  case " $MAKE_TARGETS " in *" all "*) full=1 ;; esac
  # target/ is put together from the package directories at the end of "all" and never
  # emptied: a file no overlay or package has any more would stay in the image.
  # The earlier Bluetooth pack goes with it: bt_pack.py takes from there what target/ lacks.
  if [ "$full" = 1 ] && [ -d "$O/per-package" ]; then rm -rf "$O/target" "$O/build/thimsy-bt-pack-work"; fi
  # images/ is not emptied either (what a package puts there comes only when it is built),
  # and a card takes a pack that lies there. "all" makes the GPU packs every time.
  if [ "$full" = 1 ]; then
    rm -f "$O"/images/gpu-*.erofs
    grep -qx "BR2_PACKAGE_SYNCTHING=y" "$O/.config" || rm -f "$O/images/syncthing.erofs"
  fi
  # Nano configured with other credentials than this run has (OA-59): its
  # configure hook runs only once per build tree, so its stamps go, as
  # thimsy-nano-reconfigure would remove them, and it is configured and built
  # again with the header of this run (or none).
  nb="$O/build/thimsy-nano-$THIMSY_GIT_SHA"
  if [ -z "${THIMSY_DEVICES:-}" ] && [ -f "$nb/.stamp_configured" ]; then
    stale=0
    if [ -n "$SS_CREDS_H" ]; then
      cmp -s "$SS_CREDS_H" "$nb/$SS_HEADER" || stale=1
    elif [ -e "$nb/$SS_HEADER" ]; then
      stale=1
    fi
    [ "$stale" = 0 ] || rm -f "$nb/.stamp_configured" "$nb/.stamp_built" "$nb"/.stamp_*installed
  fi
  # shellcheck disable=SC2086
  make -C "$B" O="$O" THIMSY_GIT_SHA="$THIMSY_GIT_SHA" THIMSY_SRC_DIR=/dl/thimsy-src \
    ${SS_CREDS_H:+THIMSY_NANO_SS_CREDS_H="$SS_CREDS_H"} \
    $MAKE_TARGETS >"/images/$LOG_NAME" 2>&1 || { tail -40 "/images/$LOG_NAME" >&2; exit 1; }
  # The kernel, BusyBox and U-Boot drop an option they do not know without a word: what our
  # fragments ask for and the built ones lack is shown. A report: it stops nothing.
  [ -n "${THIMSY_DEVICES:-}" ] || python3 /thimsy/tools/defconfig.py --compare-settings "$O" || true
  if [ "$full" = 1 ]; then
    mkdir -p "$O/images"
    printf "sha=%s\nversion=%s\ntarget=%s\npublish=%s\ndirty=%s\n" "$THIMSY_GIT_SHA" \
      "$THIMSY_VERSION" "$TARGET" "$PUBLISH" "$THIMSY_DIRTY" >"$O/images/$STAMP_NAME"
  fi
  # What an earlier build left there under the name of another version or device
  # goes first; the copy replaces the rest. --publish emptied it before this run.
  if [ -n "${THIMSY_DEVICES:-}" ]; then
    for d in $THIMSY_DEVICES; do
      rm -rf "/images/cards/$d" /images/thimsy-linux-*"-$d.update.tar"
    done
    rm -rf /images/cards/.family /images/cards/.programs
  elif [ "$PUBLISH" = 0 ]; then
    rm -rf /images/cards /images/legal-info /images/thimsy-linux-*.update.tar /images/thimsy-*.img* /images/*.erofs
  fi
  # programs-cache is for the next build in this tree (10-erofs.sh).
  for f in "$O"/images/*; do
    [ "${f##*/}" = programs-cache ] || cp -r --sparse=never "$f" /images/
  done
  [ ! -d "$O/legal-info" ] || cp -r "$O/legal-info" /images/
' || die 1 "the build failed; log: $IMAGES/$LOG_NAME"
if [ "$fetch" = 1 ]; then
  # The placeholders filled from what the fetch run took (the files belong to
  # root, which the container runs as; reading them is enough). A hash that
  # differs from a pinned one stops here: a real alarm, never overwritten.
  "$PY" "$HERE/tools/pin_hashes.py" --check --dl "$DL" --build "$BUILD_DIR/$OUT_NAME/build" ||
    die 1 "tools/pin_hashes.py --check: a download does not match its pinned hash (see above)"
  "$PY" "$HERE/tools/lint_packages.py" -q || true
  say "fetched: $TARGET; commit the hash files tools/pin_hashes.py filled (git status linux/)"
  exit 0
fi
say "done: $IMAGES"
