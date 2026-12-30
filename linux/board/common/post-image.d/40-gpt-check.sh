#!/bin/sh
# 40-gpt-check.sh BINARIES_DIR [tier NAME | hw FAMILY] [--family=FAMILY]:
# every card genimage wrote, checked by tools/gpt_check.py (IMPLEMENTATION
# E.6; decisions I7, I39).
# SPDX-License-Identifier: MIT
#
# Hardware pack trees only. For each device, thimsy-<id>.img is read with
#   gpt_check.py IMAGE --mode image --family FAMILY --layout thimsy
#                --info-mib MIB [--card-layout NAME] --release RELEASE --device ID
#                [--idbloader-size BYTES] [--bundle CONF]
# The family is passed explicitly (an image's path does not name it), and
# the idbloader's size is the size of the idbloader.img genimage took, so
# the check does not have to guess its end from the last non-zero sector.
# The info size is the board's card.conf CARD_INFO_MIB (DEVICE-CATALOG.md
# 6.1, 6.5): 64 MiB on RK3566, 1 MiB on QEMU. The layout's name is its
# CARD_LAYOUT: root must have that layout's size, and both copies of the
# update record must be there and blank. With the programs on the games drive
# the guard and the bundle must be in their places (linux/docs/programs.md 2).
# The release (card_release) and the device make it check the GPT GUIDs
# 30-genimage.sh pinned (OA-9).
# Any problem fails the build: no card with a vold-mounted entry other than
# info (OA-2), a broken GPT, other GUIDs or a misplaced partition leaves
# this step.
set -eu
CARD_PART=40-gpt-check
. "$(dirname "$0")/lib/card.sh"
card_init "$@"
card_need_hw
card_device_list
release=$(card_release)
info_mib=${CARD_INFO_MIB:-}
case $info_mib in
'' | *[!0-9]*) card_die "board/$FAMILY/card.conf sets no CARD_INFO_MIB (DEVICE-CATALOG.md 6.1)" ;;
esac

uses_idbloader=0
for f in $(card_cfg_images "$CARD_CFG"); do
	if [ "$f" = idbloader.img ]; then uses_idbloader=1; fi
done

failed=
for id in $DEVICES; do
	card=$BIN/thimsy-$id.img
	[ -f "$card" ] || card_die "$id: no card $card"
	if [ "$uses_idbloader" = 1 ]; then
		idb=$CARDS/$id/idbloader.img
		[ -f "$idb" ] || card_die "$id: no $idb to size the idbloader by"
		set -- --idbloader-size "$(card_size "$idb")"
	else
		set --
	fi
	[ -z "$CARD_LAYOUT" ] || set -- "$@" --card-layout "$CARD_LAYOUT"
	if card_has_bundle; then set -- "$@" --bundle "$CARDS/.family/bundle.conf"; fi
	card_say "$id: gpt_check"
	if ! $PY "$TOOLS/gpt_check.py" "$card" --mode image --family "$FAMILY" --layout thimsy \
		--info-mib "$info_mib" --release "$release" --device "$id" "$@"; then
		failed="$failed $id"
		# Not left to be taken: build.sh's next "card" run, for another device,
		# copies everything in BINARIES_DIR.
		rm -f "$card" "$card.bmap"
	fi
done
[ -z "$failed" ] || card_die "the GPT check failed for:$failed"
