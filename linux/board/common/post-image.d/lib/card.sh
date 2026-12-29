# card.sh: shared by board/*/post-image.d/* (sourced, never run).
# SPDX-License-Identifier: MIT
#
# The per-device cards (IMPLEMENTATION E.1, E.6; decisions D13, D25, I39) are
# put together in a hardware pack's tree, after its kernel and U-Boot are
# built, from:
#   - the tier root: rootfs.erofs from the tier tree named by the target's
#     "sdk_from" (configs/targets.json), built by Buildroot under fakeroot;
#   - the family's GPU pack, gpu-<driver>.erofs from the same tier tree, when
#     thimsy-gpu-pack has made one (else the tier root's own Mesa is used);
#   - for a device whose JSON says "bluetooth": true only, the tier's
#     bluetooth.erofs (BlueZ, D-Bus and D35bluetooth; post-build.d/
#     40-bt-pack.sh, decision OA-15); a tier without one fails such a card;
#   - the hardware pack: this tree's usr/lib/modules and usr/lib/firmware,
#     and board/<family>/common/rootfs-overlay (the family hook);
#   - the device: board/<family>/devices/<id>.json, at
#     /usr/share/thimsy/device.json in the root (thimsy-prop's default path)
#     and at thimsy/device.json on the data partition (beside install.json).
# Parts, in order: 10-erofs.sh (each device's root), 20-data.sh (each data
# partition), the family's own steps (rk3566: 22-uboot.sh, 25-boot-img.sh),
# 28-info.sh (each info entry's FAT, OA-2), 30-genimage.sh (each card, with
# its pinned GPT GUIDs, OA-9), 40-gpt-check.sh (each card checked).
#
# Arguments (post-image.sh passes BINARIES_DIR, then BR2_ROOTFS_POST_SCRIPT_ARGS):
#   BINARIES_DIR [tier NAME | hw FAMILY] [--family=FAMILY] [--tier-dir=DIR]
# "tier" trees make no card: 10-erofs.sh only checks their root. "hw FAMILY"
# and "--family=FAMILY" both name the family; post-image.sh runs
# board/FAMILY/post-image.d/ only for "--family=FAMILY".
#
# Environment (Buildroot sets the first ones; the THIMSY_ ones are seams for
# build.sh and the tests):
#   BR2_EXTERNAL_THIMSY_PATH  linux/ (default: three levels above this file)
#   BR2_CONFIG                .config (the EROFS options are read from it)
#   TARGET_DIR                this tree's target (the hardware pack's files)
#   BASE_DIR                  this tree's output directory, output-<target>
#   SOURCE_DATE_EPOCH         timestamps and the filesystem UUIDs (else 0)
#   THIMSY_VERSION            the release the cards' GPT GUIDs are pinned for
#                             (else build.props's, else 0.0.0-dev; card_release)
#   THIMSY_TIER_DIR           the tier tree's output directory (default: the
#                             sibling output-<sdk_from> of BASE_DIR)
#   THIMSY_BUILD_TARGET       this tree's targets.json name (default: from BASE_DIR)
#   THIMSY_DEVICES            device ids to build (default: every devices/*.json)
#   THIMSY_PYTHON             the Python that runs tools/*.py (default python3)
#   THIMSY_TOOLS_DIR          where fit.py, card_image.py and gpt_check.py are
#                             (default linux/tools)
#
# The card's layout is card.conf's CARD_LAYOUT (tools/gpt_check.py CARD_LAYOUTS;
# docs/linux/DECISIONS.md, CU-ONE-COPY): "<name>-1", the release's, is the board's
# genimage.cfg, and its programs are files on the games drive (linux/docs/programs.md);
# "<name>-test1g" its genimage-test1g.cfg, whose system still holds the programs, and
# which a target that is published refuses.
# Tools come from PATH, which Buildroot starts with HOST_DIR/bin: fsck.erofs,
# mkfs.erofs, mkfs.ext4, genimage, and bmaptool when the host has it.
#
# Outputs, under BINARIES_DIR:
#   cards/<id>/rootfs.erofs, data.ext4, info.vfat, boot.img (FIT families),
#   genimage.cfg (the board's with the device's GUIDs) and the other genimage
#   inputs; thimsy-<id>.img (the card) and thimsy-<id>.img.bmap;
#   cards/.programs/ (the programs' files and their list) and programs-cache/ (the
#   same files for the next run), when the programs are not in the system.

card_die() {
	printf '%s: %s\n' "${CARD_PART:-card}" "$*" >&2
	exit 1
}

card_say() {
	printf '%s: %s\n' "${CARD_PART:-card}" "$*"
}

# card_init "$@": ROLE (tier, hw or none), FAMILY, BIN, EXT, BOARD, TOOLS,
# PY, CARDS. Dies on a bad argument.
card_init() {
	BIN=${1:-}
	[ -n "$BIN" ] || card_die "usage: $0 BINARIES_DIR [tier NAME | hw FAMILY] [--family=FAMILY]"
	shift
	ROLE=none
	FAMILY=
	TIER_NAME=
	CARD_TIER_DIR=${THIMSY_TIER_DIR:-}
	_want=
	for _a in "$@"; do
		case $_a in
		--family=*) FAMILY=${_a#--family=} ;;
		--tier-dir=*) CARD_TIER_DIR=${_a#--tier-dir=} ;;
		tier | hw)
			ROLE=$_a
			_want=$_a
			continue
			;;
		-*) card_die "unknown option '$_a'" ;;
		*)
			if [ "$_want" = hw ] && [ -z "$FAMILY" ]; then
				FAMILY=$_a
			elif [ "$_want" = tier ]; then
				TIER_NAME=$_a
			fi
			;;
		esac
		_want=
	done
	if [ -n "$FAMILY" ] && [ "$ROLE" = none ]; then
		ROLE=hw
	fi
	case $FAMILY in
	*/* | .*) card_die "bad family '$FAMILY'" ;;
	esac
	_here=$(cd "$(dirname "$0")" && pwd)
	EXT=${BR2_EXTERNAL_THIMSY_PATH:-}
	if [ -z "$EXT" ]; then
		# board/<x>/post-image.d/NAME: linux/ is three levels up.
		EXT=$(cd "$_here/../../.." && pwd)
	fi
	TOOLS=${THIMSY_TOOLS_DIR:-$EXT/tools}
	PY=${THIMSY_PYTHON:-python3}
	CARDS=$BIN/cards
	BOARD=
	CARD_GPU_PACK=
	CARD_INFO_MIB=
	CARD_LAYOUT=
	CARD_ROOT_PACK=lz4hc16
	CARD_CFG=
	if [ "$ROLE" = hw ]; then
		[ -n "$FAMILY" ] || card_die "a hardware pack names its family (hw FAMILY or --family=FAMILY)"
		BOARD=$EXT/board/$FAMILY
		[ -d "$BOARD" ] || card_die "no board directory $BOARD"
		if [ -f "$BOARD/card.conf" ]; then
			. "$BOARD/card.conf"
		fi
		CARD_CFG=$(card_layout_cfg "$BOARD")
		[ -f "$CARD_CFG" ] || card_die "no $CARD_CFG"
		case $CARD_LAYOUT in
		*-test*)
			_target=$(card_target)
			if [ -n "$_target" ] && card_published "$_target"; then
				card_die "$_target is a release, and board/$FAMILY/card.conf's CARD_LAYOUT=$CARD_LAYOUT is for test cards only"
			fi
			;;
		esac
	fi
}

# card_layout_name BOARDDIR: the layout its card.conf names, or nothing.
card_layout_name() {
	[ ! -f "$1/card.conf" ] || sed -n 's/^CARD_LAYOUT=//p' "$1/card.conf" | tail -n 1
}

# card_has_bundle: true when this run's cards have their programs on the games drive
# (linux/docs/programs.md): the layouts "<name>-1". 10-erofs.sh made CARDS/.programs and the bundle.
card_has_bundle() {
	case $CARD_LAYOUT in
	*-1) return 0 ;;
	esac
	return 1
}

# card_layout_cfg BOARDDIR: the genimage.cfg of the layout its card.conf names.
card_layout_cfg() {
	_layout=$(card_layout_name "$1")
	case $_layout in
	'' | *-1) printf '%s\n' "$1/genimage.cfg" ;;
	*) printf '%s\n' "$1/genimage-${_layout##*-}.cfg" ;;
	esac
}

# card_target: this tree's name in targets.json, or nothing.
card_target() {
	_t=${THIMSY_BUILD_TARGET:-}
	if [ -z "$_t" ]; then
		_t=${BASE_DIR:-}
		_t=${_t##*/}
		_t=${_t#output-}
	fi
	printf '%s\n' "$_t"
}

# card_published TARGET: true when targets.json lets TARGET be published.
card_published() {
	[ "$($PY -c '
import json, sys
with open(sys.argv[1], encoding="utf-8") as f:
    print(json.load(f)["targets"].get(sys.argv[2], {}).get("publish", False))
' "$EXT/configs/targets.json" "$1")" = True ]
}

# card_kernel: this tree's kernel, or nothing.
card_kernel() {
	for _k in "$BIN/Image" "$BIN/Image.zst"; do
		if [ -f "$_k" ]; then
			printf '%s\n' "$_k"
			return 0
		fi
	done
}

# card_kernel_mark: 12 hex digits that name the kernel. The boot image gives them on the
# kernel's command line (thimsy.kernel=) and the system has them in card-layout, so S00base
# sees when the two are not from one build.
card_kernel_mark() {
	_k=$(card_kernel)
	[ -n "$_k" ] || return 0
	sha256sum "$_k" | cut -c 1-12
}

# card_need_hw: exit 0 (skip the part) unless this is a hardware pack's tree.
card_need_hw() {
	if [ "$ROLE" != hw ]; then
		card_say "no card in a $ROLE tree; skipped"
		exit 0
	fi
}

# card_device_list: the device ids into DEVICES (space-separated, sorted).
# THIMSY_DEVICES limits them; an id with no JSON, or no device, is an error.
card_device_list() {
	DEVICES=
	if [ -n "${THIMSY_DEVICES:-}" ]; then
		for _d in $THIMSY_DEVICES; do
			case $_d in
			*[!a-z0-9-]* | -*) card_die "bad device id '$_d'" ;;
			esac
			[ -f "$BOARD/devices/$_d.json" ] || card_die "no $BOARD/devices/$_d.json"
		done
		DEVICES=$(printf '%s\n' $THIMSY_DEVICES | LC_ALL=C sort -u | tr '\n' ' ')
	else
		for _f in "$BOARD"/devices/*.json; do
			[ -f "$_f" ] || continue
			_d=${_f##*/}
			DEVICES="$DEVICES ${_d%.json}"
		done
		DEVICES=$(printf '%s\n' $DEVICES | LC_ALL=C sort | tr '\n' ' ')
	fi
	[ -n "$(printf '%s' "$DEVICES" | tr -d ' ')" ] ||
		card_die "no device for family $FAMILY (board/$FAMILY/devices/*.json, THIMSY_DEVICES)"
}

# card_json FILE KEY: a top-level string value of a JSON file (empty if absent
# or null). The file's "id" must equal its name: a copied JSON is refused.
card_json() {
	$PY -c '
import json, os, sys
path, key = sys.argv[1], sys.argv[2]
with open(path, encoding="utf-8") as f:
    d = json.load(f)
name = os.path.basename(path)[:-5]
if d.get("id") != name:
    sys.exit("%s: id %r is not the file name %r" % (path, d.get("id"), name))
v = d.get(key)
if v is None:
    v = ""
if not isinstance(v, str):
    sys.exit("%s: %s is not a string" % (path, key))
print(v)
' "$1" "$2" || card_die "cannot read $2 from $1"
}

# card_json_bool FILE KEY: "true" or "false" for a top-level boolean of a JSON
# file ("false" if absent); any other value is an error.
card_json_bool() {
	$PY -c '
import json, sys
path, key = sys.argv[1], sys.argv[2]
with open(path, encoding="utf-8") as f:
    v = json.load(f).get(key, False)
if not isinstance(v, bool):
    sys.exit("%s: %s is not true or false" % (path, key))
print("true" if v else "false")
' "$1" "$2" || card_die "cannot read $2 from $1"
}

# card_part_bytes CFG NAME [offset]: the size (or the offset) of partition NAME in a
# genimage.cfg, in bytes (both are explicit there; test_layout.py refuses implicit ones).
card_part_bytes() {
	awk -v want="$2" -v key="${3:-size}" '
		/^[[:blank:]]*partition[[:blank:]]+/ { name = $2; sub(/[[:blank:]]*\{.*/, "", name); inpart = 1; next }
		inpart && /^[[:blank:]]*\}/ { inpart = 0; name = ""; next }
		inpart && name == want && $0 ~ ("^[[:blank:]]*" key "[[:blank:]]*=") {
			v = $0; sub(/^[^=]*=[[:blank:]]*/, "", v); gsub(/["[:blank:];]/, "", v)
			m = 1
			if (v ~ /[kK]$/) m = 1024
			else if (v ~ /M$/) m = 1048576
			else if (v ~ /G$/) m = 1073741824
			if (m != 1) v = substr(v, 1, length(v) - 1)
			printf "%.0f\n", v * m
			exit
		}
	' "$1"
}

# card_cfg_images CFG: the files a genimage.cfg's partitions take, one per line.
card_cfg_images() {
	sed -n 's/^[[:space:]]*image[[:space:]]*=[[:space:]]*"\([^"]*\)".*/\1/p' "$1"
}

# card_cfg_output CFG: the name of the image a genimage.cfg writes.
card_cfg_output() {
	sed -n 's/^image[[:space:]]\{1,\}\([^[:space:]{]*\)[[:space:]]*{.*/\1/p' "$1" | head -n 1
}

# card_size FILE: its size in bytes.
card_size() {
	wc -c < "$1" | tr -d ' '
}

# card_epoch: SOURCE_DATE_EPOCH, else 0 (reproducible either way).
card_epoch() {
	printf '%s\n' "${SOURCE_DATE_EPOCH:-0}"
}

# card_release: the release the cards are built for, which the GPT GUIDs are
# pinned to (OA-9): THIMSY_VERSION (build.sh exports it), else
# ro.thimsy.build.version from this tree's build.props (20-build-props.sh),
# else 0.0.0-dev, that script's own last resort.
card_release() {
	_rel=${THIMSY_VERSION:-}
	if [ -z "$_rel" ] && [ -n "${TARGET_DIR:-}" ] &&
		[ -r "$TARGET_DIR/usr/share/thimsy/build.props" ]; then
		_rel=$(sed -n 's/^ro\.thimsy\.build\.version=//p' \
			"$TARGET_DIR/usr/share/thimsy/build.props" | tail -n 1)
	fi
	printf '%s\n' "${_rel:-0.0.0-dev}"
}

# card_uuid TEXT: a name-based UUID (uuid5), so a rebuild gives the same one.
card_uuid() {
	$PY -c 'import sys, uuid; print(uuid.uuid5(uuid.NAMESPACE_URL, "thimsy:" + sys.argv[1]))' "$1" ||
		card_die "cannot make a UUID"
}

# card_cfg SYMBOL DEFAULT: a Buildroot symbol's value from BR2_CONFIG.
card_cfg() {
	_v=
	if [ -n "${BR2_CONFIG:-}" ] && [ -r "$BR2_CONFIG" ]; then
		_v=$(sed -n "s/^$1=\"\{0,1\}\([^\"]*\)\"\{0,1\}\$/\1/p" "$BR2_CONFIG" | tail -n 1)
	fi
	printf '%s\n' "${_v:-$2}"
}

# card_tier_images: the tier tree's images directory, into TIER_IMAGES.
card_tier_images() {
	if [ -z "$CARD_TIER_DIR" ]; then
		[ -n "${BASE_DIR:-}" ] || card_die "THIMSY_TIER_DIR is not set and BASE_DIR is unknown"
		_target=$(card_target)
		_from=$($PY -c '
import json, sys
with open(sys.argv[1], encoding="utf-8") as f:
    t = json.load(f)["targets"].get(sys.argv[2])
if not t or not t.get("sdk_from"):
    sys.exit("targets.json: %s has no sdk_from" % sys.argv[2])
print(t["sdk_from"])
' "$EXT/configs/targets.json" "$_target") || card_die "cannot find the tier of $_target"
		CARD_TIER_DIR=$(dirname "$BASE_DIR")/output-$_from
	fi
	TIER_IMAGES=$CARD_TIER_DIR/images
	[ -d "$TIER_IMAGES" ] || card_die "no tier images at $TIER_IMAGES: build the tier first"
}

# card_is_erofs FILE: true when FILE starts like an EROFS image (the
# superblock's magic 0xE0F5E1E2 at byte 1024).
card_is_erofs() {
	[ -f "$1" ] || return 1
	[ "$(od -An -tx1 -j1024 -N4 "$1" 2>/dev/null | tr -d ' \n')" = e2e1f5e0 ]
}

# card_link SRC DST: DST as a hard link to SRC, or a copy where links fail.
card_link() {
	rm -f "$2"
	ln "$1" "$2" 2>/dev/null || cp "$1" "$2" || card_die "cannot copy $1 to $2"
}
