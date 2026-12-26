#!/bin/sh
# 20-build-props.sh TARGET_DIR: /usr/share/thimsy/build.props, the build's
# ro.* properties ("thimsy-prop boot" reads them; IMPLEMENTATION B.3), and
# /etc/os-release naming Thimsy (below).
# SPDX-License-Identifier: MIT
#
# Reproducible: nothing depends on the build host. The date (System
# Information's Build Date) is the commit's:
#   THIMSY_BUILD_EPOCH   seconds since 1970 (build.sh: HEAD's commit time),
#                        else SOURCE_DATE_EPOCH, else now. Not
#                        SOURCE_DATE_EPOCH first: Buildroot sets that itself
#                        with BR2_REPRODUCIBLE, to its own release's date, the
#                        same for every build of ours; and setting it to the
#                        commit's would change what every package embeds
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
#
# /etc/os-release: Buildroot writes its own (NAME=Buildroot, ID=buildroot,
# its VERSION_ID), and nothing in the fragments can name the system instead,
# so it is rewritten here, where ro.thimsy.version is already worked out:
# NAME="Thimsy", ID=thimsy and VERSION/VERSION_ID/PRETTY_NAME from that
# version (docs/linux/research/portmaster.md 3.3). PortMaster's
# device_info.txt takes CFW_NAME from the first of OS_NAME, NAME and ID and
# CFW_VERSION from OS_VERSION, then VERSION_ID, so OS_NAME and OS_VERSION
# are dropped rather than left to shadow Thimsy's; any other line Buildroot
# or a package put there is kept. The file lives at /usr/lib/os-release with
# /etc/os-release a link to it (the usual layout, and the one place both
# readers look), whichever of the two Buildroot made: writing through a
# link Buildroot left could follow an absolute one onto the build host.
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
# A release tier whose .config has either after all (a default no fragment turned
# off, or another package's "select") would start SSH at boot. Only a tier: a
# hardware pack's own tree has both by default and nothing of it but modules and
# firmware reaches a card. The developer tools (devtools.fragment) stop it too: they
# take the screen and stop games, and only the .config shows a "default y" or "select".
case " $* " in
*" tier "*)
	if [ "$build_type" = dev ] && [ "$(cfg BR2_THIMSY_FLAVOUR_RELEASE)" = y ]; then
		echo "20-build-props.sh: a release tier with root login or a serial getty (BR2_TARGET_ENABLE_ROOT_LOGIN, BR2_TARGET_GENERIC_GETTY in $config)" >&2
		exit 1
	fi
	if [ "$(cfg BR2_PACKAGE_THIMSY_DEVTOOLS)" = y ] && [ "$(cfg BR2_THIMSY_FLAVOUR_RELEASE)" = y ]; then
		echo "20-build-props.sh: a release tier with the developer tools (BR2_PACKAGE_THIMSY_DEVTOOLS in $config)" >&2
		exit 1
	fi
	;;
esac

epoch=${THIMSY_BUILD_EPOCH:-}
case $epoch in
*[!0-9]*)
	echo "20-build-props.sh: THIMSY_BUILD_EPOCH must be seconds since 1970: \"$epoch\"" >&2
	exit 1
	;;
esac
[ -n "$epoch" ] || epoch=${SOURCE_DATE_EPOCH:-}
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

# /etc/os-release (see the header): Thimsy's name and version over
# Buildroot's, its other lines kept. The version is quoted, with the
# characters a shell would act on escaped: control.txt sources this file,
# and THIMSY_OS_VERSION is the builder's to choose. A newline in it would
# still break out of the quoting into a line of its own, so the version
# must be printable ASCII, as a version is.
case $os_version in
*[!\ -~]*)
	echo "20-build-props.sh: the version must be printable ASCII: \"$os_version\"" >&2
	exit 1
	;;
esac
os_version_q=$(printf '%s' "$os_version" |
	sed 's/\\/\\\\/g; s/"/\\"/g; s/\$/\\$/g; s/`/\\`/g')
etc_os=$target/etc/os-release
lib_os=$target/usr/lib/os-release
# The lines to keep come from whichever file is really there. A link is
# never read through either: an absolute one (Buildroot's /etc/os-release
# -> /usr/lib/os-release) names the build host's file from here, and its
# lines would leak into the image in place of the target's own.
keep_from=
if [ -f "$etc_os" ] && [ ! -L "$etc_os" ]; then
	keep_from=$etc_os
elif [ -f "$lib_os" ] && [ ! -L "$lib_os" ]; then
	keep_from=$lib_os
fi
mkdir -p "$target/etc" "$target/usr/lib"
for os_path in "$etc_os" "$lib_os"; do
	if [ -d "$os_path" ] && [ ! -L "$os_path" ]; then
		echo "20-build-props.sh: $os_path is a folder, not os-release" >&2
		exit 1
	fi
done
tmp=$lib_os.tmp
rm -f "$tmp"   # never write through a link left under the temporary name
{
	echo 'NAME="Thimsy"'
	echo 'ID=thimsy'
	echo "VERSION=\"$os_version_q\""
	echo "VERSION_ID=\"$os_version_q\""
	echo "PRETTY_NAME=\"Thimsy $os_version_q\""
	if [ -n "$keep_from" ]; then
		# grep's 1 is "no line kept", not a failure to read. The tab is a
		# literal one: in a bracket expression \t is backslash or t, not tab,
		# so a tab-indented NAME= would survive and override Thimsy's.
		tab=$(printf '\t')
		grep -a -v -E "^[ $tab]*(export[ $tab]+)?(OS_NAME|OS_VERSION|NAME|ID|VERSION|VERSION_ID|PRETTY_NAME)[ $tab]*=" \
			"$keep_from" || [ $? -eq 1 ]
	fi
} > "$tmp"
mv "$tmp" "$lib_os"
chmod 0644 "$lib_os"
ln -sfn ../usr/lib/os-release "$etc_os"

echo "build.props: $version ($build_type, $build_target; Thimsy $os_version${release:+ $release}${android_commit:+, commit $android_commit})"
