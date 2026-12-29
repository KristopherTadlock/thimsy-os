#!/bin/sh
# 50-update-file.sh BINARIES_DIR hw --family=rk3566: each device's whole update
# file, thimsy-linux-<version>-full-<id>.update.tar in BINARIES_DIR, a release
# artefact System Update installs (linux/docs/update.md; plan 10.3's "the
# update file"; DECISIONS.md CU-UPDATER, CU-ONE-COPY).
# SPDX-License-Identifier: MIT
#
# For each device: linux/src/thimsy-update/tools/mkupdate.py whole packs the
# images the card holds, cards/<id>/boot.img (25-boot-img.sh) and
# cards/<id>/rootfs.erofs (10-erofs.sh). It installs over any version of this
# card layout, and it is the file that brings back a card that cannot start.
# The smaller file from one release to the next is tools/release_update.py's.
# No U-Boot: a trial start never runs a new one, so a changed one goes out on
# newly written cards only.
#
# When the programs are on the games drive (linux/docs/programs.md), 10-erofs.sh
# has left them and their list in cards/.programs/, and each file holds all of
# them: a card whose library the installer kept gets them from it too.
#
# Each image is checked against its entry's size, with the device id and family
# thimsy-update compares with ro.thimsy.device.id and ro.thimsy.family, and the
# layout it compares with card-layout. The version is card_release's (the GPT
# GUIDs' release). The release name and the commit are ro.thimsy.release and
# ro.thimsy.commit of the root in the file (its build.props, which 10-erofs.sh
# keeps in cards/<id>/): the root is the tier's, built by a run of its own, so
# this run's THIMSY_RELEASE and commit may not be what the unit will show.
# Deterministic: the archive's times are SOURCE_DATE_EPOCH (card_epoch).
set -eu
CARD_PART=50-update-file
. "$(dirname "$0")/../../common/post-image.d/lib/card.sh"
card_init "$@"
card_need_hw
card_device_list

mk=$EXT/src/thimsy-update/tools/mkupdate.py
[ -f "$mk" ] || card_die "no $mk"
[ -n "$CARD_LAYOUT" ] || card_die "board/$FAMILY/card.conf sets no CARD_LAYOUT"
set --
[ ! -d "$CARDS/.programs" ] || set -- --programs "$CARDS/.programs"
version=$(card_release)
max_boot=$(card_part_bytes "$CARD_CFG" boot)
max_root=$(card_part_bytes "$CARD_CFG" root)
for v in "$max_boot" "$max_root"; do
	case $v in
	'' | *[!0-9]*) card_die "$CARD_CFG: the boot and root entries need explicit sizes" ;;
	esac
done

# root_prop NAME: ro.thimsy.NAME of the device's root, or nothing.
root_prop() {
	[ -f "$in/build.props" ] || return 0
	sed -n "s/^ro\.thimsy\.$1=//p" "$in/build.props" | tail -n 1
}

for id in $DEVICES; do
	in=$CARDS/$id
	for f in boot.img rootfs.erofs; do
		[ -f "$in/$f" ] || card_die "$id: no $in/$f"
	done
	out=$BIN/thimsy-linux-$version-full-$id.update.tar
	rm -f "$out"
	card_say "$id: update file $(basename "$out")"
	SOURCE_DATE_EPOCH=$(card_epoch) $PY "$mk" whole --layout "$CARD_LAYOUT" \
		--device "$id" --family "$FAMILY" \
		--version "$version" --release "$(root_prop release)" --commit "$(root_prop commit)" \
		--boot "$in/boot.img" --max-boot "$max_boot" \
		--root "$in/rootfs.erofs" --max-root "$max_root" "$@" -o "$out" ||
		card_die "$id: mkupdate.py failed"
	$PY "$mk" read "$out" > /dev/null || card_die "$id: the update file does not read back"
done
