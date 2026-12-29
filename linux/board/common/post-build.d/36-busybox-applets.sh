#!/bin/sh
# 36-busybox-applets.sh TARGET_DIR: BusyBox has no tool that the image takes
# from another package.
# SPDX-License-Identifier: MIT
#
# The image's sh runs BusyBox's own tools without looking for a program of that
# name (CONFIG_FEATURE_SH_STANDALONE, board/common/busybox.fragment; BOOT-1S
# 1.5). A tool that another package installs over BusyBox's link (util-linux's
# lsblk) would then be one program for sh and another one for everything else. So
# each such tool is switched off in the fragment, and one that is not stops the
# build here. BusyBox's list is busybox.links in its build directory.
#
# Environment: Buildroot's BUILD_DIR (else TARGET_DIR's sibling "build").
set -eu

target=${1:?usage: 36-busybox-applets.sh TARGET_DIR}
build=${BUILD_DIR:-$(dirname "$target")/build}

# After an update of BusyBox the older version's directory can still be there.
bb=
for d in "$build"/busybox-*; do
	[ -f "$d/busybox.links" ] || continue
	if [ -z "$bb" ] || [ "$d/busybox.links" -nt "$bb/busybox.links" ]; then
		bb=$d
	fi
done
if [ -z "$bb" ]; then
	echo "36-busybox-applets: no busybox.links under $build: not checked" >&2
	exit 0
fi
grep -q '^CONFIG_FEATURE_SH_STANDALONE=y' "$bb/.config" || exit 0

found=
while read -r link; do
	name=${link##*/}
	for d in bin sbin usr/bin usr/sbin; do
		f=$target/$d/$name
		if [ -L "$f" ]; then
			to=$(readlink "$f")
			[ "${to##*/}" = busybox ] && continue
		elif [ ! -e "$f" ]; then
			continue
		fi
		found="$found $name"
		break
	done
done < "$bb/busybox.links"
if [ -n "$found" ]; then
	echo "36-busybox-applets: another package's program is in the root under these names of BusyBox's; switch BusyBox's off in linux/board/common/busybox.fragment (\"# CONFIG_<NAME> is not set\"), then build busybox again:$found" >&2
	exit 1
fi
