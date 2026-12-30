#!/bin/sh
# 25-boot-img.sh BINARIES_DIR hw --family=rk3566: each device's boot.img,
# the 512-byte header and the FIT of the zstd kernel and the device's DTB
# (tools/fit.py; IMPLEMENTATION E.6, decisions G2b-5 to G2b-7), and between them
# the device's start system, which installs an update between two starts
# (linux/docs/update.md; CU-ONE-COPY).
# SPDX-License-Identifier: MIT
#
# For each device: fit.py build --family rk3566 --device ID --dtb NAME.dtb
# with BINARIES_DIR/Image (or Image.zst) and the device's DTB, which
# Buildroot copies to BINARIES_DIR without its directory (the JSON's "dtb"
# is "rockchip/NAME.dtb"; a copy kept with its directory is found too).
# The id and the DTB's file name are passed on the command line (fit.py's
# --device-json reads the same two from the schema's "id" and "dtb"), so
# the name looked up here is the one the FIT carries. fit.py writes cards/<id>/fit/{boot.its,boot.itb,
# boot.img}; boot.img moves to cards/<id>/, where genimage takes it.
# fit.py refuses a FIT or boot.img that does not fit the family's map.
#
# The start system is an EROFS of tools/card_image.py start's folder: the tier's
# images/start/init (thimsy-start, package/thimsy-update) and *.pack (its texts,
# package/thimsy-nano), and a start.conf for this device and card layout. The
# kernel's mark goes on the command line (lib/card.sh, card_kernel_mark).
set -eu
CARD_PART=25-boot-img
. "$(dirname "$0")/../../common/post-image.d/lib/card.sh"
card_init "$@"
card_need_hw
card_device_list
card_tier_images
[ -n "$CARD_LAYOUT" ] || card_die "board/$FAMILY/card.conf sets no CARD_LAYOUT"
start_parts=$TIER_IMAGES/start
[ -f "$start_parts/init" ] || card_die "no $start_parts/init: build the tier with thimsy-update first"

BUILD_TARGET=$(card_target)
DEV_BOOTARGS="loglevel=7 panic=5 reserve_mem=2M:4096:oops ramoops.mem_name=oops ramoops.record_size=0x40000 ramoops.console_size=0x80000"
# Test cards for the faster start's checks (docs/linux/DECISIONS.md, CU-BOOT-1S-KERNEL): take
# the "#" off a line here and commit; a card made without it is as before. The first runs the
# power chip's bus at 400 kHz, only to compare the chips' registers and voltages with those of
# a card without it. The second makes the boot slot's first tuning sweep fail (2: the full one
# after it too), and the card must start all the same. The third wakes the RG Arc's panel with
# short waits, for the filmed test (patch 0124). The fourth switches that panel off with one
# wait at a restart (patch 0125; 0: with none). For a card that is there already,
# tools/fit.py words puts them into its boot.img without a build (CU-RESTART-2).
#DEV_BOOTARGS="$DEV_BOOTARGS i2c_rk3x.bus_hz=400000"
#DEV_BOOTARGS="$DEV_BOOTARGS dw_mmc_rockchip.fail_sweeps=1"
#DEV_BOOTARGS="$DEV_BOOTARGS panel_sitronix_st7701.rg_arc_short_waits=1"
#DEV_BOOTARGS="$DEV_BOOTARGS panel_sitronix_st7701.rg_arc_restart_off_ms=120"

kernel=$(card_kernel)
[ -n "$kernel" ] || card_die "no kernel (Image or Image.zst) in $BIN"

# THIMSY_PANEL_CONSOLE=1 (linux/build.sh hands it in): a test card for a start
# that stops before init, such as a root the kernel does not find ("rootwait=15"
# ends in a restart, with a black panel and no log on the card). It shows
# the kernel's text on the panel: tty0 as well, and fbcon takes the panel at
# once instead of at the first text (linux.d/bootscreen.fragment). The serial
# port stays last, so /dev/console and the login stay there. Release cards
# never do this.
PANEL_BOOTARGS=
if [ "${THIMSY_PANEL_CONSOLE:-0}" = 1 ]; then
	case $BUILD_TARGET in
	*_hw_dev)
		PANEL_BOOTARGS="fbcon=nodefer console=tty0 console=ttyS2,1500000n8"
		card_say "THIMSY_PANEL_CONSOLE=1: the kernel's text shows on the panel"
		;;
	*) card_say "THIMSY_PANEL_CONSOLE=1 is for *_hw_dev targets only: not used for $BUILD_TARGET" ;;
	esac
fi

for id in $DEVICES; do
	json=$BOARD/devices/$id.json
	dtb=$(card_json "$json" dtb)
	[ -n "$dtb" ] || card_die "$json names no dtb"
	base=${dtb##*/}
	if [ -f "$BIN/$base" ]; then
		dtb_file=$BIN/$base
	elif [ -f "$BIN/$dtb" ]; then
		dtb_file=$BIN/$dtb
	else
		card_die "$id: no $base in $BIN"
	fi
	out=$CARDS/$id
	rm -rf "$out/fit"
	mkdir -p "$out/fit"
	$PY "$TOOLS/card_image.py" start --pictures "$start_parts" --init "$start_parts/init" \
		--device-json "$json" --layout "$CARD_LAYOUT" -o "$out/start" ||
		card_die "$id: cannot put the start system together"
	epoch=$(card_epoch)
	mkfs.erofs -zlz4hc,12 -T"$epoch" -U"$(card_uuid "$id:start:$epoch")" --all-root \
		"$out/fit/start.erofs" "$out/start" || card_die "$id: mkfs.erofs failed for the start system"
	rm -rf "$out/start"
	# The board identity for boot.cmd's board check (the FIT's /thimsy node,
	# CU-W40-D16-3); without one the card's U-Boot checks nothing.
	set -- --family "$FAMILY" --device "$id" --dtb "$base"
	if [ -f "$BOARD/devices/$id.board-id" ]; then
		set -- "$@" --board-id "$BOARD/devices/$id.board-id"
	fi
	# A test card (thimsy_<family>_hw_dev) shows what the kernel does on the
	# serial port, stays 5 s at a panic instead of one, and keeps the kernel's
	# log in RAM through the restart, where S00devlog finds it
	# (CU-FIRST-BOOT-17). Later words win over the family's. Not on the panel:
	# that text came back between Nano and every game (fit.py's bootargs).
	case $BUILD_TARGET in
	*_hw_dev) set -- "$@" --bootargs-append "$DEV_BOOTARGS" ;;
	esac
	set -- "$@" --bootargs-append "thimsy.kernel=$(card_kernel_mark)"
	[ -z "$PANEL_BOOTARGS" ] || set -- "$@" --bootargs-append "$PANEL_BOOTARGS"
	card_say "$id: fit.py build ($base)"
	$PY "$TOOLS/fit.py" build "$@" \
		--kernel "$kernel" --dtb-file "$dtb_file" --start "$out/fit/start.erofs" --out-dir "$out/fit" ||
		card_die "$id: fit.py build failed"
	[ -f "$out/fit/boot.img" ] || card_die "$id: fit.py wrote no boot.img"
	rm -f "$out/boot.img"
	mv "$out/fit/boot.img" "$out/boot.img"
done
