#!/bin/sh
# 10-erofs.sh BINARIES_DIR [tier NAME | hw FAMILY] [--family=FAMILY]:
# each device's read-only root (IMPLEMENTATION E.1, E.6; decision D25).
# SPDX-License-Identifier: MIT
#
# In a tier tree: checks the root Buildroot made (rootfs.erofs, under
# fakeroot, so users.table and device.table are applied) and that it fits
# the smallest root slot of the families whose layout keeps the programs in the
# system (test1g). Nothing is written.
#
# In a hardware pack's tree, once per device (lib/card.sh says where each
# part comes from): the tier's rootfs.erofs is unpacked with fsck.erofs, the
# family's GPU pack over it, then this tree's modules and firmware, the
# family's overlay, the device's JSON at /usr/share/thimsy/device.json and its
# board identity at /usr/share/thimsy/board-id, and mkfs.erofs writes cards/<id>/rootfs.erofs with the tier's EROFS
# options (lz4hc level and physical cluster size from BR2_CONFIG) or the ones
# card.conf's CARD_ROOT_PACK names, the
# time of the build (build.props' date, the commit's; else SOURCE_DATE_EPOCH) on
# every file, so that caches kept on /storage and checked against file times
# (fontconfig's) are not taken for another build's (CU-FONTCACHE), a name-based
# UUID and every file owned by
# root (users.table defines no other user). The result must fit the
# family's root partition: a warning from 75 % of it on, and no release above
# 90 %, since the partition is as large for the life of a card.
#
# The programs (linux/docs/programs.md 3): in a layout "<name>-1" the emulators,
# RetroArch's cores and shaders, the browser and PortMaster leave the unpacked root
# before any device's root is made. tools/program_pack.py makes a file of each
# (cards/.programs/), writes the list that names them into the root, and puts them
# and the free games into the bundle behind the card's partitions, from which a new
# card's first start copies them to the games drive. The kernel's modules, the GPU
# pack, the family's overlay, the Bluetooth pack and Syncthing are there by then,
# since a library any of them needs must stay. In a test1g layout nothing leaves.
#
# /usr/share/thimsy/card-layout says which layout the system is for (layout=,
# what thimsy-update holds an update file against) and which kernel it was
# built with (kernel=, card_kernel_mark; S00base compares it), and where the
# bundle is (bundle.*, D60firstboot).
#
# The GPU driver (CU-GPU-LINUX-3): before any root is made, lib/gpu_check.py
# checks that the root has every part of the family's driver set (for panfrost:
# Mesa's Gallium, EGL, GLES and GBM libraries, PanVK, its ICD file and the
# Vulkan loader) and names what is missing. lib/emulators_check.py does the
# same for the programs and cores the emulator definitions start.
#
# Bluetooth (decision OA-15): only a device whose JSON says "bluetooth": true
# gets the tier's bluetooth.erofs (BlueZ, D-Bus and D35bluetooth, from
# post-build.d/40-bt-pack.sh). The pack is unpacked on its own before any
# root is made, and a path it shares with the family's overlay (other than a
# directory both have) fails the build: neither silently replaces the other.
# The devices without it are made first; the unpacked pack (CARDS/.bt-pack)
# is then copied over the stage once with cp -a, before the first device with
# it (owners do not matter: mkfs.erofs runs with --all-root). A device with
# Bluetooth on a tier with no pack fails the build.
#
# Each root also gets /usr/share/thimsy/readahead.list, the files a start reads
# before the menu (lib/readahead_list.py, lib/readahead.src; BOOT-1500), by the
# family's recording of a start where there is one (board/FAMILY/readahead.rec).
#
# As the first part, it also removes what an earlier build in this tree left for
# the devices it makes: cards/<id>/, cards/.family/, the card and its update
# file. 30-genimage.sh and 50-update-file.sh take what is in cards/<id>/, and a
# build that fails half way must not leave the last one's card to be taken.
#
# (guess) fsck.erofs of the pinned erofs-utils (1.7 or later) has --extract
# and --overwrite; unpacking as root keeps owners and modes.
set -eu
CARD_PART=10-erofs
. "$(dirname "$0")/lib/card.sh"
card_init "$@"

# overlay_clashes OVERLAY PACK REL: the paths under OVERLAY/REL that the
# unpacked tree PACK also has, each printed as " /path". A directory both
# have (not a link to one) is looked into instead of counted.
overlay_clashes() {
	for _e in "$1/$3"* "$1/$3".[!.]* "$1/$3"..?*; do
		[ -e "$_e" ] || [ -L "$_e" ] || continue
		_p=$3${_e##*/}
		[ -e "$2/$_p" ] || [ -L "$2/$_p" ] || continue
		if [ -d "$_e" ] && [ ! -L "$_e" ] && [ -d "$2/$_p" ] && [ ! -L "$2/$_p" ]; then
			overlay_clashes "$1" "$2" "$_p/"
		else
			printf ' /%s' "$_p"
		fi
	done
}

if [ "$ROLE" != hw ]; then
	root=$BIN/rootfs.erofs
	if [ "$ROLE" = none ]; then
		card_say "no tier or hardware pack named; skipped"
		exit 0
	fi
	card_is_erofs "$root" || card_die "$root is missing or not an EROFS image"
	size=$(card_size "$root")
	smallest=
	for b in "$EXT"/board/*/; do
		case $(card_layout_name "${b%/}") in
		*-1) continue ;;	# checked once the programs have left, in the hardware pack's tree
		esac
		cfg=$(card_layout_cfg "${b%/}")
		[ -f "$cfg" ] || continue
		slot=$(card_part_bytes "$cfg" root)
		[ -n "$slot" ] || continue
		if [ -z "$smallest" ] || [ "$slot" -lt "$smallest" ]; then
			smallest=$slot
		fi
	done
	if [ -n "$smallest" ] && [ "$size" -gt "$smallest" ]; then
		card_die "rootfs.erofs is $size bytes; the smallest root slot is $smallest"
	fi
	card_say "tier ${TIER_NAME:-?}: rootfs.erofs, $size bytes (root slot ${smallest:-checked when a card is made})"
	exit 0
fi

card_device_list
rm -rf "$CARDS/.family" "$CARDS/.programs"
for id in $DEVICES; do
	rm -rf "${CARDS:?}/$id"
	rm -f "$BIN/thimsy-$id.img" "$BIN/thimsy-$id.img.bmap" \
		"$BIN"/thimsy-linux-*"-$id.update.tar"
done
card_tier_images
tier_root=$TIER_IMAGES/rootfs.erofs
card_is_erofs "$tier_root" || card_die "$tier_root is missing or not an EROFS image"
slot=$(card_part_bytes "$CARD_CFG" root)
[ -n "$slot" ] || card_die "$CARD_CFG has no root partition size"

level=$(card_cfg BR2_TARGET_ROOTFS_EROFS_LZ4HC_LEVEL 12)
pcluster=$(card_cfg BR2_TARGET_ROOTFS_EROFS_PCLUSTERSIZE 16384)
case $CARD_ROOT_PACK in
lz4hc16) pack_args="-zlz4hc,$level -C$pcluster" ;;
lz4hc64) pack_args="-zlz4hc,$level -C65536" ;;
zstd9)
	# A kernel without it cannot read a single file of such a root.
	grep -qs '^CONFIG_EROFS_FS_ZIP_ZSTD=y' "${BASE_DIR:-/nowhere}"/build/linux-*/.config ||
		card_die "CARD_ROOT_PACK=zstd9 needs a kernel with CONFIG_EROFS_FS_ZIP_ZSTD=y"
	pack_args="-zzstd,9 -C65536"
	;;
*) card_die "board/$FAMILY/card.conf: CARD_ROOT_PACK=$CARD_ROOT_PACK is not lz4hc16, lz4hc64 or zstd9" ;;
esac
epoch=$(card_epoch)

stage=$CARDS/.root-stage
rm -rf "$stage"
mkdir -p "$stage"

# The tier root, then the family's GPU pack over it.
card_say "unpacking $tier_root"
fsck.erofs --extract="$stage" --overwrite "$tier_root" ||
	card_die "fsck.erofs could not unpack $tier_root"
if [ -n "${CARD_GPU_PACK:-}" ]; then
	pack=$TIER_IMAGES/gpu-$CARD_GPU_PACK.erofs
	if [ -f "$pack" ]; then
		card_is_erofs "$pack" || card_die "$pack is not an EROFS image"
		card_say "GPU pack $CARD_GPU_PACK"
		fsck.erofs --extract="$stage" --overwrite "$pack" ||
			card_die "fsck.erofs could not unpack $pack"
	else
		# The tier was built without thimsy-gpu-pack (or without this
		# driver): its root still has Mesa.
		card_say "no gpu-$CARD_GPU_PACK.erofs in the tier; the tier root's own Mesa is used"
	fi
fi

# The hardware pack: modules and firmware (merged /usr: usr/lib is the real
# directory; a lib that is a directory is copied too).
target=${TARGET_DIR:-}
if [ -n "$target" ]; then
	for d in usr/lib/modules usr/lib/firmware lib/modules lib/firmware; do
		[ -d "$target/$d" ] && [ ! -L "$target/$d" ] || continue
		case $d in
		lib/*) [ ! -L "$target/lib" ] || continue ;;
		esac
		card_say "hardware pack: /$d"
		mkdir -p "$stage/$d"
		cp -a "$target/$d/." "$stage/$d/"
	done
else
	card_say "TARGET_DIR is not set: no modules or firmware"
fi

# The family's overlay (its rcS hook). Folders 0755 and files 0644 (0755 with an
# x bit) whatever the checkout's umask, as Buildroot copies the overlays it is
# given: cp -a gives the root's /, /etc and /usr the overlay folders' modes, and
# Nano, which is not root, must be able to enter them.
overlay=$BOARD/common/rootfs-overlay
if [ -d "$overlay" ]; then
	card_say "family overlay board/$FAMILY/common/rootfs-overlay"
	overlay_tree=$CARDS/.overlay
	rm -rf "$overlay_tree"
	mkdir -p "$overlay_tree"
	cp -a "$overlay/." "$overlay_tree/"
	chmod -R u=rwX,go=rX "$overlay_tree"
	cp -a "$overlay_tree/." "$stage/"
	rm -rf "$overlay_tree"
	for h in "$stage"/usr/share/thimsy/family/*/hook; do
		if [ -f "$h" ]; then chmod 0755 "$h"; fi
	done
fi
mkdir -p "$stage/usr/share/thimsy"

# Bluetooth (decision OA-15): devices without it first, then the pack, then
# the devices with it. Checked before any root is made.
plain=
with_bt=
for id in $DEVICES; do
	json=$BOARD/devices/$id.json
	[ "$(card_json "$json" family)" = "$FAMILY" ] || card_die "$json is not for family $FAMILY"
	# card_die in $(...) ends only the subshell: stop here too.
	bt=$(card_json_bool "$json" bluetooth) || exit 1
	if [ "$bt" = true ]; then
		with_bt="$with_bt $id"
	else
		plain="$plain $id"
	fi
done
bt_pack=$TIER_IMAGES/bluetooth.erofs
bt_tree=$CARDS/.bt-pack
rm -rf "$bt_tree"
if [ -n "$with_bt" ]; then
	card_is_erofs "$bt_pack" ||
		card_die "$bt_pack is missing or not an EROFS image, and${with_bt} has Bluetooth: list bluetooth in the tier's fragments"
	mkdir -p "$bt_tree"
	card_say "unpacking $bt_pack"
	fsck.erofs --extract="$bt_tree" --overwrite "$bt_pack" ||
		card_die "fsck.erofs could not unpack $bt_pack"
	if [ -d "$overlay" ]; then
		clashes=$(overlay_clashes "$overlay" "$bt_tree" "")
		[ -z "$clashes" ] ||
			card_die "board/$FAMILY/common/rootfs-overlay and the Bluetooth pack both have:$clashes"
	fi
fi

# The programs leave the root (linux/docs/programs.md 3).
bundle_conf=
listed=
if card_has_bundle; then
	programs=$CARDS/.programs
	sync_tree=$CARDS/.syncthing
	rm -rf "$sync_tree"
	set --
	# Whichever devices this run makes: the programs must come out the same.
	if [ ! -d "$bt_tree" ] && [ -f "$bt_pack" ]; then
		mkdir -p "$bt_tree"
		fsck.erofs --extract="$bt_tree" --overwrite "$bt_pack" ||
			card_die "fsck.erofs could not unpack $bt_pack"
	fi
	[ ! -d "$bt_tree" ] || set -- --also "$bt_tree"
	if [ -f "$TIER_IMAGES/syncthing.erofs" ]; then
		mkdir -p "$sync_tree"
		fsck.erofs --extract="$sync_tree" --overwrite "$TIER_IMAGES/syncthing.erofs" ||
			card_die "fsck.erofs could not unpack $TIER_IMAGES/syncthing.erofs"
		set -- "$@" --also "$sync_tree"
	fi
	card_say "the programs leave the system"
	$PY "$TOOLS/program_pack.py" split --root "$stage" --table "$TOOLS/programs.json" \
		--definitions "$stage/usr/share/thimsy/emulators" "$@" --tier-build "$CARD_TIER_DIR/build" \
		--cache "$BIN/programs-cache" --out "$programs" ||
		card_die "the programs could not be taken out of the system (named above): tools/programs.json"
	rm -rf "$sync_tree"
	listed=$programs/programs.json
	# The free games go the same way; Nano's index of them stays.
	mkdir -p "$programs/pack-ins"
	for d in ROMs ES-DE; do
		if [ -d "$stage/usr/share/thimsy/pack-ins/$d" ]; then
			mv "$stage/usr/share/thimsy/pack-ins/$d" "$programs/pack-ins/$d"
		fi
	done
	# games starts 2 MiB behind info (D60firstboot, gpt_check.py GAMES_GAP_MIB).
	info_at=$(card_part_bytes "$CARD_CFG" info offset)
	info_size=$(card_part_bytes "$CARD_CFG" info)
	[ -n "$info_at" ] && [ -n "$info_size" ] || card_die "$CARD_CFG has no info partition (OA-2)"
	mkdir -p "$CARDS/.family"
	bundle_conf=$CARDS/.family/bundle.conf
	$PY "$TOOLS/program_pack.py" bundle --opt "$programs/opt" --packins "$programs/pack-ins" \
		--games-start $(((info_at + info_size) / 1048576 + 2)) -o "$CARDS/.family/bundle.img" \
		--conf "$bundle_conf" --guard "$CARDS/.family/guard.img" || card_die "cannot make the bundle"
	rm -rf "$programs/pack-ins"
fi
{
	printf 'layout=%s\nkernel=%s\n' "$CARD_LAYOUT" "$(card_kernel_mark)"
	[ -z "$bundle_conf" ] || cat "$bundle_conf"
} > "$stage/usr/share/thimsy/card-layout.new"
mv "$stage/usr/share/thimsy/card-layout.new" "$stage/usr/share/thimsy/card-layout"
chmod 0644 "$stage/usr/share/thimsy/card-layout"

# The whole driver set is in the root, or no card is made (CU-GPU-LINUX-3).
if [ -n "${CARD_GPU_PACK:-}" ]; then
	$PY "$(dirname "$0")/lib/gpu_check.py" "$stage" "$CARD_GPU_PACK" ||
		card_die "the root has no working $CARD_GPU_PACK driver set (named above): check the tier's Mesa and gpu-$CARD_GPU_PACK.erofs"
fi

# So are the emulators: Nano says nothing of a definition whose program is not there.
$PY "$(dirname "$0")/lib/emulators_check.py" "$stage" ${listed:+--programs "$listed"} ||
	card_die "the root lacks emulators its definitions start (named above): check the package's install path against mods/emulators"

for id in $plain ${with_bt:+--bluetooth} $with_bt; do
	if [ "$id" = --bluetooth ]; then
		card_say "Bluetooth pack"
		cp -a "$bt_tree/." "$stage/" ||
			card_die "could not copy the Bluetooth pack into the stage"
		continue
	fi
	json=$BOARD/devices/$id.json
	out=$CARDS/$id
	mkdir -p "$out"
	cp "$json" "$stage/usr/share/thimsy/device.json"
	chmod 0644 "$stage/usr/share/thimsy/device.json"
	# The board identity S04board checks (tools/catalog.py build writes it from
	# the catalog; DEVICE-CATALOG.md 7). A device without one boots unchecked.
	rm -f "$stage/usr/share/thimsy/board-id"
	if [ -f "$BOARD/devices/$id.board-id" ]; then
		cp "$BOARD/devices/$id.board-id" "$stage/usr/share/thimsy/board-id"
		chmod 0644 "$stage/usr/share/thimsy/board-id"
	else
		card_say "$id: no board-id: its card boots without the board check"
	fi
	# What this root says about its build, for 50-update-file.sh's manifest.
	if [ -f "$stage/usr/share/thimsy/build.props" ]; then
		cp "$stage/usr/share/thimsy/build.props" "$out/build.props"
	fi
	# What the start reads before the menu, from this very root (BOOT-1500), and
	# those files' links in .start, which put them next to each other (BOOT-1S). A
	# card without either starts as well, only slower: no reason to end here.
	$PY "$(dirname "$0")/lib/readahead_list.py" "$stage" \
		"$(dirname "$0")/lib/readahead.src" "$BOARD/readahead.rec" || {
		rm -rf "$stage/usr/share/thimsy/readahead.list" "$stage/.start"
		card_say "$id: no read-ahead list: its start is not sped up"
	}
	rm -f "$out/rootfs.erofs"
	# The time of every file: the build's own, not SOURCE_DATE_EPOCH, which is Buildroot's
	# version's date, the same for every build, and which mkfs.erofs takes over -T.
	times=
	if [ -f "$stage/usr/share/thimsy/build.props" ]; then
		times=$(sed -n 's/^ro\.thimsy\.build\.date\.utc=//p' "$stage/usr/share/thimsy/build.props")
	fi
	case $times in
	'' | *[!0-9]*) times=$epoch ;;
	esac
	uuid=$(card_uuid "$id:root:$epoch")
	card_say "$id: mkfs.erofs"
	# shellcheck disable=SC2086 # two words
	(
		unset SOURCE_DATE_EPOCH
		mkfs.erofs $pack_args -T"$times" -U"$uuid" --all-root "$out/rootfs.erofs" "$stage"
	) || card_die "$id: mkfs.erofs failed"
	rm -rf "$stage/.start"
	size=$(card_size "$out/rootfs.erofs")
	[ "$size" -le "$slot" ] ||
		card_die "$id: rootfs.erofs is $size bytes; the root partition holds $slot"
	card_say "$id: rootfs.erofs, $size bytes (slot $slot)"
	if [ "$size" -gt $((slot / 100 * 75)) ]; then
		card_say "$id: WARNING: the system fills $((size / (slot / 100))) % of its partition, which never grows"
		case $CARD_LAYOUT in
		*-test*) ;;
		*)
			[ "$size" -le $((slot / 100 * 90)) ] ||
				card_die "$id: a system may fill 90 % of its partition at most: later updates need the rest"
			;;
		esac
	fi
done
rm -rf "$stage" "$bt_tree"
