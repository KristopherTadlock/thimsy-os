#!/bin/sh
# 20-build-props.sh TARGET_DIR: /usr/share/thimsy/build.props, the build's
# ro.* properties ("thimsy-prop boot" reads them; IMPLEMENTATION B.3).
# SPDX-License-Identifier: MIT
#
# Reproducible: the date is SOURCE_DATE_EPOCH's when set (Buildroot sets it
# with BR2_REPRODUCIBLE), and nothing depends on the build host.
#   THIMSY_VERSION       the version (build.sh passes the tag with --publish,
#                        else "git describe"), else "git describe" of the
#                        external tree, else 0.0.0-dev
#   THIMSY_GIT_SHA       the commit (build.sh passes it: in its container the
#                        external tree is linux/ alone, with no .git), else
#                        "git rev-parse" of the external tree
#   THIMSY_BUILD_TARGET  the targets.json name, else the defconfig's name
# Android's three version properties too (S-7; mods/05-version.sh writes them
# on Android), which Nano's System Information reads (NanoSysInfo.h):
#   ro.thimsy.version    THIMSY_OS_VERSION, else the version of the tag in
#                        THIMSY_VERSION (git describe's "-<n>-g<hash>" and
#                        "-dirty" and a leading "v" taken off) when it starts
#                        with a digit, else 0.0.0-dev (no tag: git describe
#                        --always gave a bare commit; or a tag that is not a
#                        Linux release, such as the stock v.1.0.0-ANBERNICRGCUBE)
#   ro.thimsy.release    THIMSY_RELEASE ("test 48"), only when given; up to 40
#                        letters, digits, dots, hyphens and underscores in words
#                        split by single spaces, as Android's rule
#   ro.thimsy.commit     THIMSY_COMMIT (build.sh: 7 hex digits, "-dirty" with
#                        uncommitted changes to tracked files), else the
#                        external tree's own git, the same way; left out
#                        without either
# ro.thimsy.build.type is "release" when root login is off and there is no
# serial getty (the release fragment, decision I37), else "dev".
set -eu

target=${1:?usage: 20-build-props.sh TARGET_DIR}
config=${BR2_CONFIG:-}
ext=${BR2_EXTERNAL_THIMSY_PATH:-}

# cfg SYMBOL: the value of a Buildroot symbol ("y", a string without quotes),
# or nothing.
cfg() {
	[ -n "$config" ] && [ -r "$config" ] || return 0
	sed -n "s/^$1=\"\{0,1\}\([^\"]*\)\"\{0,1\}\$/\1/p" "$config" | tail -n 1
}

version=${THIMSY_VERSION:-}
commit=
case ${THIMSY_GIT_SHA:-} in
*[!0-9a-f]* | "") ;;  # unset, or build.sh's "unknown"
*) commit=$(printf '%s' "$THIMSY_GIT_SHA" | cut -c1-12) ;;
esac
if [ -n "$ext" ] && command -v git > /dev/null 2>&1 &&
	git -C "$ext" rev-parse --git-dir > /dev/null 2>&1; then
	[ -n "$version" ] || version=$(git -C "$ext" describe --tags --always --dirty 2>/dev/null || :)
	[ -n "$commit" ] || commit=$(git -C "$ext" rev-parse --short=12 HEAD 2>/dev/null || :)
fi
[ -n "$version" ] || version=0.0.0-dev

# ro.thimsy.version: the product version Nano shows as "Thimsy <version>".
os_version=${THIMSY_OS_VERSION:-}
if [ -z "$os_version" ]; then
	v=${version#v}
	v=${v%-dirty}
	v=$(printf '%s' "$v" | sed 's/-[0-9][0-9]*-g[0-9a-f][0-9a-f]*$//')
	# Only a real version: it starts with a digit (the stock firmware's tag
	# v.1.0.0-ANBERNICRGCUBE does not), and is not a bare commit hash.
	case $v in
	[0-9]*)
		case $v in
		*[!0-9a-f]*) os_version=$v ;;
		*) if [ "${#v}" -ge 7 ]; then os_version=0.0.0-dev; else os_version=$v; fi ;;
		esac
		;;
	*) os_version=0.0.0-dev ;;
	esac
	[ -n "$os_version" ] || os_version=0.0.0-dev
fi

# ro.thimsy.release: Android's rule (05-version.sh).
release=${THIMSY_RELEASE:-}
if [ -n "$release" ]; then
	case $release in
	" "* | *" " | *"  "* | *[!A-Za-z0-9._\ -]*) bad_release=1 ;;
	*) bad_release=0 ;;
	esac
	if [ "$bad_release" = 1 ] || [ "${#release}" -gt 40 ]; then
		echo "20-build-props.sh: THIMSY_RELEASE must be up to 40 letters, digits, dots, hyphens and underscores, in words split by single spaces: \"$release\"" >&2
		exit 1
	fi
fi

# ro.thimsy.commit: Android's form, 7 to 40 hex digits and an optional -dirty.
android_commit=${THIMSY_COMMIT:-}
if [ -z "$android_commit" ] && [ -n "$ext" ] && command -v git > /dev/null 2>&1 &&
	git -C "$ext" rev-parse --git-dir > /dev/null 2>&1; then
	android_commit=$(git -C "$ext" rev-parse --short=7 HEAD 2>/dev/null || :)
	if [ -n "$android_commit" ] && ! git -C "$ext" diff --quiet HEAD -- 2>/dev/null; then
		android_commit=$android_commit-dirty
	fi
fi
hex=${android_commit%-dirty}
case $hex in
"" | *[!0-9a-f]*) android_commit= ;;
*) if [ "${#hex}" -lt 7 ] || [ "${#hex}" -gt 40 ]; then android_commit=; fi ;;
esac

build_target=${THIMSY_BUILD_TARGET:-}
if [ -z "$build_target" ]; then
	build_target=$(cfg BR2_DEFCONFIG)
	build_target=${build_target##*/}
	build_target=${build_target%_defconfig}
fi
[ -n "$build_target" ] || build_target=unknown

if [ "$(cfg BR2_TARGET_ENABLE_ROOT_LOGIN)" = y ] || [ "$(cfg BR2_TARGET_GENERIC_GETTY)" = y ]; then
	build_type=dev
else
	build_type=release
fi

epoch=${SOURCE_DATE_EPOCH:-}
if [ -z "$epoch" ]; then
	epoch=$(date -u +%s)
fi
date_utc=$(date -u -d "@$epoch" +%Y-%m-%dT%H:%M:%SZ 2>/dev/null ||
	date -u -r "$epoch" +%Y-%m-%dT%H:%M:%SZ 2>/dev/null || echo "$epoch")

# The value limit is Android's (91 bytes); keep every value short.
clip() {
	printf '%s' "$1" | cut -c1-91
}

out=$target/usr/share/thimsy/build.props
mkdir -p "${out%/*}"
tmp=$out.tmp
{
	echo "# Written by post-build.d/20-build-props.sh; read by thimsy-prop boot."
	echo "ro.thimsy.build.version=$(clip "$version")"
	echo "ro.thimsy.build.commit=$(clip "$commit")"
	echo "ro.thimsy.build.target=$(clip "$build_target")"
	echo "ro.thimsy.build.type=$build_type"
	echo "ro.thimsy.build.date=$date_utc"
	echo "ro.thimsy.build.date.utc=$epoch"
	echo "ro.thimsy.build.arch=$(clip "$(cfg BR2_ARCH)")"
	echo "ro.thimsy.version=$(clip "$os_version")"
	[ -z "$release" ] || echo "ro.thimsy.release=$release"
	[ -z "$android_commit" ] || echo "ro.thimsy.commit=$android_commit"
} > "$tmp"
mv "$tmp" "$out"
chmod 0644 "$out"
echo "build.props: $version ($build_type, $build_target; Thimsy $os_version${release:+ $release}${android_commit:+, commit $android_commit})"
