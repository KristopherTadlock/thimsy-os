#!/bin/sh
# 45-font-cache.sh TARGET_DIR: fontconfig's cache of the image's fonts, made at
# build time, in /usr/share/thimsy/fontconfig-cache (etc/fonts/local.conf names
# it; /var/cache is a link to /tmp).
# SPDX-License-Identifier: MIT
#
# fontconfig takes a folder's cache as current while the folder's time is the
# one in the cache. So the image's times are the build's own (build.props'
# date, the commit's; post-image.d/10-erofs.sh gives it to every file): a
# cache a program kept on /storage from an older image is then not taken, and
# this one is, with no scan at a start (docs/linux/DECISIONS.md CU-FONTCACHE).
#
# The fonts' folders get that time here, so the cache records it. The host's
# fc-cache (thimsy-fonts depends on host-fontconfig; THIMSY_FC_CACHE overrides
# it) writes it with the target's configuration: its cache is the same for
# x86_64 and aarch64 ("le64"). SOURCE_DATE_EPOCH is taken away from it, since
# fontconfig would record Buildroot's date in place of the folder's.
set -eu

target=${1:?usage: 45-font-cache.sh TARGET_DIR}
[ -f "$target/etc/fonts/fonts.conf" ] && [ -d "$target/usr/share/fonts" ] || exit 0

fail() {
	echo "45-font-cache: $*" >&2
	exit 1
}

epoch=$(sed -n 's/^ro\.thimsy\.build\.date\.utc=//p' "$target/usr/share/thimsy/build.props")
case $epoch in
'' | *[!0-9]*) fail "no ro.thimsy.build.date.utc in build.props" ;;
esac
fc=${THIMSY_FC_CACHE:-${HOST_DIR:-}/bin/fc-cache}
[ -x "$fc" ] || fail "no host fc-cache at $fc"

cache=$target/usr/share/thimsy/fontconfig-cache
rm -rf "$cache"
mkdir -p "$cache"
find "$target/usr/share/fonts" -type d -exec touch -d "@$epoch" {} +
(
	unset SOURCE_DATE_EPOCH
	FONTCONFIG_PATH=/etc/fonts FONTCONFIG_FILE=/etc/fonts/fonts.conf "$fc" -y "$target" -s -f
) || fail "fc-cache failed"
# Every user reads it, whatever the build's umask.
chmod -R u=rwX,go=rX "$cache"
# A configuration that was not read would have had it write somewhere else.
set -- "$cache"/*-le64.cache-*
[ -f "$1" ] || fail "fc-cache wrote no cache into /usr/share/thimsy/fontconfig-cache"
