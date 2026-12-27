#!/bin/sh
# 50-update-file.sh BINARIES_DIR hw --family=rk3566: each device's update
# file, thimsy-linux-<version>-<id>.update.tar in BINARIES_DIR, the release
# artefact System Update installs (linux/docs/update.md; plan 10.3's "the
# update file"; DECISIONS.md CU-UPDATER).
# SPDX-License-Identifier: MIT
#
# For each device: linux/src/thimsy-update/tools/mkupdate.py packs the same
# images the card holds (genimage.cfg's boot and root entries): cards/<id>/boot.img
# (25-boot-img.sh) and cards/<id>/rootfs.erofs (10-erofs.sh); with
# CARD_UPDATE_LOADER=1 in the family's card.conf also the uboot entry's,
# cards/<id>/u-boot.itb (the family's, 22-uboot.sh), which is left out by
# default because a trial start never runs the new U-Boot. Each is checked
# against its entry's size, with the device id and family thimsy-update
# compares with ro.thimsy.device.id and ro.thimsy.family. The version is
# card_release's (the GPT GUIDs' release). The release name and the commit are
# ro.thimsy.release and ro.thimsy.commit of the root in the file (its
# build.props, which 10-erofs.sh keeps in cards/<id>/): the root is the tier's,
# built by a run of its own, so this run's THIMSY_RELEASE and commit may not be
# what the unit will show. Runs after 30-genimage.sh, which links
# u-boot.itb into cards/<id>/. Deterministic: the archive's times are
# SOURCE_DATE_EPOCH (card_epoch).
set -eu
CARD_PART=50-update-file
. "$(dirname "$0")/../../common/post-image.d/lib/card.sh"
card_init "$@"
card_need_hw
card_device_list

mk=$EXT/src/thimsy-update/tools/mkupdate.py
[ -f "$mk" ] || card_die "no $mk"
version=$(card_release)
max_uboot=$(card_part_bytes "$CARD_CFG" uboot)
max_boot=$(card_part_bytes "$CARD_CFG" boot)
max_root=$(card_part_bytes "$CARD_CFG" root)
for v in "$max_uboot" "$max_boot" "$max_root"; do
	case $v in
	'' | *[!0-9]*) card_die "$CARD_CFG: the uboot, boot and root entries need explicit sizes" ;;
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
	# "$@": the loader's arguments, or none (card.conf's CARD_UPDATE_LOADER).
	set --
	if [ "$CARD_UPDATE_LOADER" = 1 ]; then
		uboot=$in/u-boot.itb
		[ -f "$uboot" ] || uboot=$CARDS/.family/u-boot.itb
		[ -f "$uboot" ] || card_die "$id: no u-boot.itb in $in or $CARDS/.family"
		set -- --uboot "$uboot" --max-uboot "$max_uboot"
	fi
	out=$BIN/thimsy-linux-$version-$id.update.tar
	rm -f "$out"
	card_say "$id: update file $(basename "$out")$([ $# -gt 0 ] || echo ', without U-Boot (card.conf: CARD_UPDATE_LOADER)')"
	SOURCE_DATE_EPOCH=$(card_epoch) $PY "$mk" --device "$id" --family "$FAMILY" \
		--version "$version" --release "$(root_prop release)" --commit "$(root_prop commit)" \
		"$@" --boot "$in/boot.img" --max-boot "$max_boot" \
		--root "$in/rootfs.erofs" --max-root "$max_root" -o "$out" ||
		card_die "$id: mkupdate.py failed"
	$PY "$mk" --read "$out" > /dev/null || card_die "$id: the update file does not read back"
done
