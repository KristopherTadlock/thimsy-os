#!/bin/sh
# 20-data.sh BINARIES_DIR [tier NAME | hw FAMILY] [--family=FAMILY]:
# each device's data partition, ext4 (IMPLEMENTATION E.6; decision I7).
# SPDX-License-Identifier: MIT
#
# Hardware pack trees only. For each device: cards/<id>/data.ext4, the size
# of genimage.cfg's data partition, made with "mkfs.ext4 -d" from a small
# tree: thimsy/device.json (beside install.json, which the installer adds;
# plan 8.4) and, when the tier built it, the Syncthing pack at
# thimsy/packs/syncthing.erofs (OQ-SYNCTHING, OA-83: an optional pack, not in
# the root; thimsy-session mounts it only while Syncthing runs, and the
# installer's profile may leave it out). S00base makes the rest of /storage
# on first boot. Timestamps
# come from SOURCE_DATE_EPOCH (E2FSPROGS_FAKE_TIME) and the UUID is
# name-based, so a rebuild gives the same bytes.
#
# The first boot of a new card grows this ext4 to as much as 4 GiB, mounted
# (D60firstboot, CU-DATA-ROOM-2). -i 16384: an inode for 16 KiB, as mke2fs
# itself takes for a filesystem of that size; for one of the image's size it
# would take four times as many, and the grown one would lose 256 MiB to
# their tables. -m 3: 3 % is kept for root and Nano (init.conf's resuid), so
# settings can still be saved when games and apps have filled the rest
# (CU-DATA-ROOM-4); the kernel keeps the share when the ext4 grows.
set -eu
CARD_PART=20-data
. "$(dirname "$0")/lib/card.sh"
card_init "$@"
card_need_hw
card_device_list
card_tier_images

size=$(card_part_bytes "$CARD_CFG" data)
[ -n "$size" ] || card_die "$CARD_CFG has no data partition size"
kib=$((size / 1024))
epoch=$(card_epoch)

for id in $DEVICES; do
	json=$BOARD/devices/$id.json
	out=$CARDS/$id
	stage=$out/data-stage
	rm -rf "$stage"
	mkdir -p "$stage/thimsy"
	cp "$json" "$stage/thimsy/device.json"
	chmod 0644 "$stage/thimsy/device.json"
	if [ -f "$TIER_IMAGES/syncthing.erofs" ]; then
		mkdir -p "$stage/thimsy/packs"
		cp "$TIER_IMAGES/syncthing.erofs" "$stage/thimsy/packs/syncthing.erofs"
		chmod 0644 "$stage/thimsy/packs/syncthing.erofs"
	fi
	rm -f "$out/data.ext4"
	uuid=$(card_uuid "$id:data:$epoch")
	card_say "$id: mkfs.ext4 (${kib} KiB)"
	E2FSPROGS_FAKE_TIME=$epoch mkfs.ext4 -F -q -L thimsy-data -U "$uuid" \
		-b 4096 -I 256 -i 16384 -J size=16 -m 3 -E root_owner=0:0 -d "$stage" "$out/data.ext4" "${kib}k" ||
		card_die "$id: mkfs.ext4 failed"
	[ "$(card_size "$out/data.ext4")" -le "$size" ] ||
		card_die "$id: data.ext4 is larger than the data partition ($size bytes)"
	rm -rf "$stage"
done
