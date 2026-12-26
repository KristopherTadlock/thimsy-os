#!/bin/sh
# 35-no-build-files.sh TARGET_DIR: the build's own bookkeeping must not be in
# the root.
# SPDX-License-Identifier: MIT
#
# A recipe that copies its whole build directory takes Buildroot's files with
# it (the first image had 2.5 MB of them). They are no use on the device, and
# .files-list* holds the build machine's times and inode numbers, so two builds
# of one commit differ. A name below anywhere in the root stops the build:
#   .stamp_*, .files-list*, .applied_patches_list   Buildroot's, in every
#                     package's build directory (package/pkg-generic.mk,
#                     support/scripts/apply-patches.sh)
#   .br2-external*    Buildroot's, in the output directory
#   .git, .svn, .hg   a checkout's or a submodule's
#   *.js.map, *.css.map   a web page's source maps. Not every *.map: a keymap
#                     has that name too
# The recipe is what to repair. Buildroot takes nothing back out of an output
# tree, so there the files stay until the package is cleaned (PKG-dirclean)
# and they are deleted from target/ too.
set -eu

target=${1:?usage: 35-no-build-files.sh TARGET_DIR}
[ -d "$target" ] || {
	echo "35-no-build-files: $target is not a directory" >&2
	exit 1
}

found=$(cd "$target" && find . \( -name '.stamp_*' -o -name '.files-list*' \
	-o -name .applied_patches_list -o -name '.br2-external*' \
	-o -name .git -o -name .svn -o -name .hg \
	-o -name '*.js.map' -o -name '*.css.map' \) -print)
if [ -n "$found" ]; then
	echo "35-no-build-files: files of the build are in the root; repair the recipe that installs them, then clean that package (PKG-dirclean) and delete them from $target:" >&2
	printf '%s\n' "$found" | sed 's/^\./  /' >&2
	exit 1
fi
