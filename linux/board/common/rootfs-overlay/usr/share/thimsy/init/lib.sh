# Thimsy init library: sourced by rcS, rcK, rcD, the S* and D* scripts.
# SPDX-License-Identifier: MIT
#
# POSIX sh for BusyBox ash. On the boot path every fork costs milliseconds,
# so this file uses shell builtins only (read, printf, case, test) and is
# sourced, never executed. Nothing here may start a program: check_rcs.py
# treats it as part of the synchronous rcS path.
# The exceptions are thimsy_persist, which the rcS path may not call
# (it has thimsy_persist_rcs), thimsy_in_setup, which only the deferred
# scripts call, and thimsy_late_modules_wait, which only rcD and
# the deferred scripts call.
#
# Test seams (docs/init.md):
#   THIMSY_ROOT     prefix for every path the scripts touch (empty on a device)
#   THIMSY_TOOLDIR  a directory whose executables replace the named tools
# A device sets neither.

R=${THIMSY_ROOT:-}

# thimsy_tool VAR name: VAR names the program to run for "name".
thimsy_tool() {
	if [ -n "${THIMSY_TOOLDIR:-}" ] && [ -x "$THIMSY_TOOLDIR/$2" ]; then
		eval "$1=\"\$THIMSY_TOOLDIR/$2\""
	else
		eval "$1=$2"
	fi
}

thimsy_tool MOUNT mount
thimsy_tool UMOUNT umount
thimsy_tool MODPROBE modprobe
thimsy_tool PROP thimsy-prop
thimsy_tool PADD thimsy-padd
thimsy_tool FSCK_EXT4 e2fsck
thimsy_tool SFDISK sfdisk
thimsy_tool PARTX partx
thimsy_tool MKFS_EXFAT mkfs.exfat
thimsy_tool DD dd
thimsy_tool CHOWN chown
thimsy_tool CHATTR chattr
thimsy_tool SYNC sync
thimsy_tool FSYNC fsync
thimsy_tool ALSACTL alsactl
thimsy_tool AMIXER amixer
thimsy_tool IP ip
thimsy_tool HOSTNAME hostname
thimsy_tool WPA wpa_supplicant
thimsy_tool UDHCPC udhcpc
thimsy_tool NTPD ntpd
thimsy_tool DROPBEAR dropbear
thimsy_tool DROPBEARKEY dropbearkey
thimsy_tool TCPSVD tcpsvd
thimsy_tool CRYPTPW cryptpw
thimsy_tool DBUS_DAEMON dbus-daemon
thimsy_tool DBUS_UUIDGEN dbus-uuidgen
thimsy_tool BLUETOOTHD bluetoothd
thimsy_tool FLOCK flock
thimsy_tool SHA256SUM sha256sum
thimsy_tool TAR tar
thimsy_tool READFILE thimsy-readfile
thimsy_tool SPLASH thimsy-splash
thimsy_tool READAHEAD thimsy-readahead

# Tunables; /etc/thimsy/init.conf may override them.
THIMSY_DATA_MOUNT_OPTS=noatime,nosuid,nodev,resuid=1000
THIMSY_GAMES_NAME=games
THIMSY_GAMES_LABEL=THIMSY
THIMSY_GAMES_MIN_MIB=64
THIMSY_INFO_NAME=info
THIMSY_INFO_MOUNT=/run/thimsy/info
THIMSY_FW_PATH_PARAM=/sys/module/firmware_class/parameters/path
THIMSY_NTP_SERVERS="0.pool.ntp.org 1.pool.ntp.org 2.pool.ntp.org"
THIMSY_SOUND_WAIT_S=5
THIMSY_BT_WAIT_S=5
THIMSY_MODULES_WAIT_S=10
THIMSY_SDIO_WAIT_S=3
THIMSY_MENU_WAIT_S=30
THIMSY_EMMC_WAIT_CS=200
THIMSY_EMMC_WAIT_POLLS=100000
if [ -r "$R/etc/thimsy/init.conf" ]; then
	. "$R/etc/thimsy/init.conf"
fi

THIMSY_CONFIG=$R/storage/.config/thimsy
# Root's own folder in it (0700, S00base's config_names, as wifi/ and
# bluetooth/): names root makes and removes again while Nano runs, which
# S00base therefore cannot make before Nano and keep -- D20sound's state
# (alsactl writes STATE.new beside it), D62fwcheck's temporary file and key. In the config folder itself
# (1770) nano could plant a link or a FIFO under such a name between
# its removal and its making, and a noclobber create does not refuse
# either: ash stats through the link and opens a FIFO's target, which
# blocks. In here nano can make no name at all.
THIMSY_CONFIG_ROOT=$THIMSY_CONFIG/root

# --- logging -------------------------------------------------------------

# Sets _up to the seconds since boot ("0" when /proc is not there yet).
thimsy_uptime() {
	_up=0
	if [ -r "$R/proc/uptime" ]; then
		read -r _up _idle < "$R/proc/uptime" || _up=0
	fi
}

# thimsy_log TAG MESSAGE: one line in /run/thimsy/log/boot.log.
thimsy_log() {
	thimsy_uptime
	if [ -d "$R/run/thimsy/log" ]; then
		printf '%s %s: %s\n' "$_up" "$1" "$2" >> "$R/run/thimsy/log/boot.log"
	fi
}

# thimsy_kmsg MESSAGE: one line in the kernel log (and the serial console).
thimsy_kmsg() {
	{ printf 'thimsy: %s\n' "$1"; } 2>/dev/null >> "$R/dev/kmsg" || :
}

# thimsy_warn TAG MESSAGE: both.
thimsy_warn() {
	thimsy_log "$1" "$2"
	thimsy_kmsg "$1: $2"
}

# thimsy_mark NAME: the boot clock's breadcrumb, /run/thimsy/boot/NAME.
thimsy_mark() {
	thimsy_uptime
	if [ -d "$R/run/thimsy/boot" ]; then
		printf '%s\n' "$_up" > "$R/run/thimsy/boot/$1"
	fi
}

# thimsy_module_kind NAME: KIND_OUT is what a module of device.json's "modules"
# is for: "gpu", which loads beside the other scripts (S03modules); "touch" (the touchscreen), "power" (the power sequence of the slot the
# built-in Wi-Fi sits on), "wifi" and "bluetooth", which wait for Nano's menu
# (D12drivers), or "now", which S03modules waits for. btrfs only looks like a radio's.
thimsy_module_kind() {
	case $1 in
	btrfs) KIND_OUT=now ;;
	panfrost | panthor | lima) KIND_OUT=gpu ;;
	goodix_ts | hynitron_cstxxx) KIND_OUT=touch ;;
	pwrseq_*) KIND_OUT=power ;;
	ath* | brcm* | iwl* | mt7* | rtl8* | rtw8*) KIND_OUT=wifi ;;
	bt* | hci_uart) KIND_OUT=bluetooth ;;
	*) KIND_OUT=now ;;
	esac
}

# thimsy_family_modules: FAMILY_MODULES_OUT is the family's late-modules list
# (usr/share/thimsy/family/<family>/late-modules: one module a line, "#" begins a
# comment), the drivers its kernel has as modules for every device of the family
# (CU-BOOT-1S-KERNEL-SIZE); empty where the family has no such file.
thimsy_family_modules() {
	FAMILY_MODULES_OUT=
	thimsy_family || return 0
	_list=$R/usr/share/thimsy/family/$FAMILY/late-modules
	[ -r "$_list" ] || return 0
	while read -r _m _rest || [ -n "$_m" ]; do
		case $_m in
		'' | '#'*) ;;
		*) FAMILY_MODULES_OUT="$FAMILY_MODULES_OUT $_m" ;;
		esac
	done < "$_list"
}

# thimsy_late_modules_wait TAG: until the drivers D12drivers loads after the
# menu are there, at most THIMSY_MODULES_WAIT_S seconds (a driver that hangs
# must not hold the rest); at once where the device has none. For what looks for
# a radio: rcD before D30net, and D30net and D35bluetooth when Nano's switches
# start them first. The first mark gives the drivers their usual priority
# (D12drivers); the second is for the next one to ask, which waits no more.
thimsy_late_modules_wait() {
	_b=$R/run/thimsy/boot
	[ -e "$_b/late-modules" ] || return 0
	[ -e "$_b/late-modules-done" ] && return 0
	[ -e "$_b/late-modules-given-up" ] && return 0
	thimsy_mark late-modules-wanted
	_i=0
	while [ ! -e "$_b/late-modules-done" ]; do
		if [ "$_i" -ge $((THIMSY_MODULES_WAIT_S * 10)) ]; then
			thimsy_mark late-modules-given-up
			thimsy_warn "$1" "the late drivers are still loading after $THIMSY_MODULES_WAIT_S s: going on"
			return 0
		fi
		sleep 0.1 2>/dev/null || sleep 1 # rcs-allow: sleep (not called on the rcS path)
		_i=$((_i + 1))
	done
}

# thimsy_menu_shown: true once the menu's first frame is on the screen (Nano's
# sys.thimsy.nano.menu_shown, for the whole boot; the store writes no newline).
thimsy_menu_shown() {
	_shown=
	if [ -r "$R/run/thimsy/props/sys.thimsy.nano.menu_shown" ]; then
		read -r _shown < "$R/run/thimsy/props/sys.thimsy.nano.menu_shown" || :
	fi
	[ "$_shown" = 1 ]
}

# thimsy_in_setup: true while Nano's setup wizard is up (sys.gammaos.nano.setup_active).
# By thimsy-readfile, as thimsy_persist: nano may put a FIFO under the name.
thimsy_in_setup() {
	[ "$("$READFILE" --max 16 "$R/run/thimsy/props/sys.gammaos.nano.setup_active" 2>/dev/null)" = 1 ] # rcs-allow: READFILE (not called on the rcS path)
}

# thimsy_status KEY: the boot screen's line, a key of
# nano/bootscreen/NanoBootStatus.h, which thimsy-splash and Nano read in
# /run/thimsy/boot (docs/init.md, "The boot screen").
thimsy_status() {
	if [ -d "$R/run/thimsy/boot" ]; then
		printf '%s\n' "$1" > "$R/run/thimsy/boot/status"
	fi
}

# --- small helpers ---------------------------------------------------------

# thimsy_lower_hex STRING: LOWER_OUT is STRING with A-F lowered (GUIDs).
thimsy_lower_hex() {
	_in=$1
	LOWER_OUT=
	while [ -n "$_in" ]; do
		_c=${_in%"${_in#?}"}
		_in=${_in#?}
		case $_c in
		A) _c=a ;; B) _c=b ;; C) _c=c ;; D) _c=d ;; E) _c=e ;; F) _c=f ;;
		esac
		LOWER_OUT=$LOWER_OUT$_c
	done
}

# thimsy_json_str LINE KEY: JSON_OUT is KEY's string value in LINE, one line of JSON
# written with sorted keys and no spaces (the info FAT's firmware.json); the first KEY in
# the line wins. firmware.json format 1 (docs/linux/DEVICE-CATALOG.md 6.1) has device,
# release and manifest_version only at the top level and path and sha256 only in its file
# entries, so those keys read right. A value with an escaped quote is cut at it.
thimsy_json_str() {
	JSON_OUT=
	case $1 in
	*"\"$2\":\""*) ;;
	*) return 1 ;;
	esac
	_v=${1#*"\"$2\":\""}
	JSON_OUT=${_v%%\"*}
}

# thimsy_json_num LINE KEY: JSON_OUT is KEY's whole number in LINE (as thimsy_json_str).
thimsy_json_num() {
	JSON_OUT=
	case $1 in
	*"\"$2\":"*) ;;
	*) return 1 ;;
	esac
	_v=${1#*"\"$2\":"}
	_v=${_v%%,*}
	JSON_OUT=${_v%%\}*}
	case $JSON_OUT in
	'' | *[!0-9]*)
		JSON_OUT=
		return 1
		;;
	esac
}

# thimsy_device_id: DEVICE_ID is device.json's top-level "id" (the first "id" in the
# file: tools/thimsy-import and the hand-written descriptors put it on the second line).
thimsy_device_id() {
	DEVICE_ID=
	[ -r "$R/usr/share/thimsy/device.json" ] || return 1
	while IFS= read -r _l; do
		case $_l in
		*'"id"'*:*)
			_v=${_l#*'"id"'}
			_v=${_v#*:}
			_v=${_v#*'"'}
			DEVICE_ID=${_v%%'"'*}
			break
			;;
		esac
	done < "$R/usr/share/thimsy/device.json"
	[ -n "$DEVICE_ID" ]
}

# thimsy_partname DISK N: PARTNAME_OUT is the kernel's name of entry N.
thimsy_partname() {
	case $1 in
	*[0-9]) PARTNAME_OUT=${1}p$2 ;;
	*) PARTNAME_OUT=$1$2 ;;
	esac
}

# thimsy_persist KEY DEFAULT: PERSIST_OUT is KEY from persist.props.
# The file is libthimsy's (key=value lines, B.3); values with escapes are
# not needed by the init scripts. It is nano's, in a folder nano may write
# (S00base nano_owner), and this runs as root beside Nano's processes (the
# deferred scripts, wpa-action): thimsy-readfile opens the name in one step,
# following no link and waiting on no FIFO, and reads a regular file of at
# most 1 MiB (libthimsy's kMaxPersistFileBytes) or nothing. Anything else
# reads as no file, so the default. The shell's own test-then-open left a
# moment in which a FIFO put under the name held the script (review round 2,
# what CU-REVIEW-26 left). It starts a program, so the rcS path uses
# thimsy_persist_rcs (check_rcs.py).
thimsy_persist() {
	PERSIST_OUT=$2
	_text=$("$READFILE" --max 1048576 "$THIMSY_CONFIG/persist.props" 2>/dev/null) || return 0 # rcs-allow: READFILE (not called on the rcS path)
	while IFS='=' read -r _k _v; do
		if [ "$_k" = "$1" ]; then
			PERSIST_OUT=$_v
		fi
	done <<EOF
$_text
EOF
}

# thimsy_persist_rcs KEY DEFAULT: thimsy_persist with shell builtins only,
# for the rcS path, where nothing runs as nano yet and S00base has removed a
# persist.props that is a link or not a regular file (persist_files). Only a
# regular file that is not a link is opened, and the test and the open are
# two steps: after rcS a nano process could change the name between them,
# which is why nothing else may call it (check_rcs.py).
thimsy_persist_rcs() {
	PERSIST_OUT=$2
	[ -f "$THIMSY_CONFIG/persist.props" ] && [ ! -L "$THIMSY_CONFIG/persist.props" ] || return 0
	[ -r "$THIMSY_CONFIG/persist.props" ] || return 0
	while IFS='=' read -r _k _v; do
		if [ "$_k" = "$1" ]; then
			PERSIST_OUT=$_v
		fi
	done < "$THIMSY_CONFIG/persist.props"
}

# thimsy_ro KEY DEFAULT: RO_OUT is the read-only property KEY, as S02props'
# "thimsy-prop boot" wrote it (/run/thimsy/props/ro/KEY: device.json's
# scalars as ro.thimsy.device.*), else DEFAULT.
thimsy_ro() {
	RO_OUT=
	if [ -r "$R/run/thimsy/props/ro/$1" ]; then
		read -r RO_OUT < "$R/run/thimsy/props/ro/$1" || :
	fi
	[ -n "$RO_OUT" ] || RO_OUT=$2
}

# thimsy_build_prop KEY DEFAULT: BUILD_PROP_OUT from /usr/share/thimsy/build.props.
thimsy_build_prop() {
	BUILD_PROP_OUT=$2
	[ -r "$R/usr/share/thimsy/build.props" ] || return 0
	while IFS='=' read -r _k _v; do
		if [ "$_k" = "$1" ]; then
			BUILD_PROP_OUT=$_v
		fi
	done < "$R/usr/share/thimsy/build.props"
}

# thimsy_own_file FILE / thimsy_own_dir DIR: true when the name is a regular
# file (a folder) this user (root, in the init scripts) owns, and no link.
# Root's names in a folder Nano's user may write (the config folder,
# /run/thimsy: CU-REVIEW-2 and -48) are trusted only while this holds: a name
# nano made first is a link, another kind of file, or nano's own. Builtins
# only, as this file must be; making such a name again is each script's own
# work (rm, then a noclobber create, so a name planted in between is not
# opened through).
thimsy_own_file() {
	[ -f "$1" ] && [ ! -L "$1" ] && [ -O "$1" ]
}

thimsy_own_dir() {
	[ -d "$1" ] && [ ! -L "$1" ] && [ -O "$1" ]
}

# --- block devices ---------------------------------------------------------

# thimsy_uevent FILE: UE_* from a /sys/class/block/<name>/uevent file.
thimsy_uevent() {
	UE_DEVNAME= UE_DEVTYPE= UE_PARTN= UE_PARTNAME= UE_PARTUUID=
	[ -r "$1" ] || return 1
	while IFS='=' read -r _k _v; do
		case $_k in
		DEVNAME) UE_DEVNAME=$_v ;;
		DEVTYPE) UE_DEVTYPE=$_v ;;
		PARTN) UE_PARTN=$_v ;;
		PARTNAME) UE_PARTNAME=$_v ;;
		PARTUUID) UE_PARTUUID=$_v ;;
		esac
	done < "$1"
	return 0
}

# thimsy_is_emmc DISK: true for internal storage (device/type is MMC).
# SD cards say SD; anything else (virtio, USB) has no such file.
thimsy_is_emmc() {
	_t=
	if [ -r "$R/sys/class/block/$1/device/type" ]; then
		read -r _t < "$R/sys/class/block/$1/device/type" || :
	fi
	[ "$_t" = MMC ]
}

# thimsy_resolve_boot_disk: BOOT_DISK and ROOT_PART for the disk the root
# was mounted from, and BOOT_HOW for how it was found.
#
# The mounted root's major:minor (/proc/self/mountinfo) is what the kernel
# actually used, so it wins: two cards written from the same image carry the
# same PARTUUIDs. root=PARTUUID= and root=/dev/NAME from /proc/cmdline are
# used when the mounted root is not a block partition this can see.
thimsy_resolve_boot_disk() {
	BOOT_DISK= ROOT_PART= BOOT_HOW=
	_mm=
	if [ -r "$R/proc/self/mountinfo" ]; then
		while read -r _id _parent _majmin _mroot _mpoint _rest; do
			if [ "$_mpoint" = / ]; then
				_mm=$_majmin
			fi
		done < "$R/proc/self/mountinfo"
	fi
	if [ -n "$_mm" ]; then
		for _dv in "$R"/sys/class/block/*/dev; do
			[ -r "$_dv" ] || continue
			_x=
			read -r _x < "$_dv" || :
			if [ "$_x" = "$_mm" ]; then
				_p=${_dv%/dev}
				ROOT_PART=${_p##*/}
				BOOT_HOW=mountinfo
				break
			fi
		done
	fi
	if [ -z "$ROOT_PART" ]; then
		_cmd=
		if [ -r "$R/proc/cmdline" ]; then
			read -r _cmd < "$R/proc/cmdline" || :
		fi
		_root=
		set -f
		for _w in $_cmd; do
			case $_w in
			root=*) _root=${_w#root=} ;;
			esac
		done
		set +f
		case $_root in
		PARTUUID=*)
			_want=${_root#PARTUUID=}
			_want=${_want%%/*}
			thimsy_lower_hex "$_want"
			_want=$LOWER_OUT
			_hits=0
			for _ue in "$R"/sys/class/block/*/uevent; do
				thimsy_uevent "$_ue" || continue
				[ -n "$UE_PARTUUID" ] || continue
				thimsy_lower_hex "$UE_PARTUUID"
				if [ "$LOWER_OUT" = "$_want" ]; then
					_hits=$((_hits + 1))
					_p=${_ue%/uevent}
					ROOT_PART=${_p##*/}
				fi
			done
			if [ "$_hits" -gt 1 ]; then
				thimsy_warn boot-disk "root=PARTUUID=$_want is on $_hits partitions; not guessing"
				ROOT_PART=
			elif [ -n "$ROOT_PART" ]; then
				BOOT_HOW=partuuid
			fi
			;;
		/dev/*)
			_p=${_root#/dev/}
			if [ -e "$R/sys/class/block/$_p" ]; then
				ROOT_PART=$_p
				BOOT_HOW=devname
			fi
			;;
		esac
	fi
	[ -n "$ROOT_PART" ] || return 1
	if [ -e "$R/sys/class/block/$ROOT_PART/partition" ]; then
		for _d in "$R"/sys/class/block/*; do
			if [ -d "$_d/$ROOT_PART" ]; then
				BOOT_DISK=${_d##*/}
				break
			fi
		done
	else
		BOOT_DISK=$ROOT_PART
	fi
	[ -n "$BOOT_DISK" ]
}

# thimsy_find_part DISK NAME: FOUND_PART is DISK's partition whose GPT name
# is NAME. Only DISK is searched. Of several, the one with the lowest number:
# the image's own entries come first (E.6), and one the user added on a PC may
# have the same name. The glob's order is the names', p10 before p4.
thimsy_find_part() {
	FOUND_PART=
	_num=
	_same=0
	for _ue in "$R/sys/class/block/$1/$1"*/uevent; do
		thimsy_uevent "$_ue" || continue
		[ "$UE_PARTNAME" = "$2" ] || continue
		_same=$((_same + 1))
		if [ -z "$FOUND_PART" ] || [ "${UE_PARTN:-0}" -lt "$_num" ]; then
			_p=${_ue%/uevent}
			FOUND_PART=${_p##*/}
			_num=${UE_PARTN:-0}
		fi
	done
	if [ "$_same" -gt 1 ]; then
		thimsy_warn boot-disk "$_same partitions named $2 on $1; using $FOUND_PART"
	fi
	[ -n "$FOUND_PART" ]
}

# The boot disk as S00base resolved it, for D60firstboot and thimsy-session.
thimsy_save_bootdisk() {
	[ -d "$R/run/thimsy" ] || return 0
	printf 'BOOT_DISK=%s\nROOT_PART=%s\nDATA_PART=%s\nBOOT_HOW=%s\nBOOT_EMMC=%s\n' \
		"$BOOT_DISK" "$ROOT_PART" "${DATA_PART:-}" "$BOOT_HOW" "${BOOT_EMMC:-0}" \
		> "$R/run/thimsy/bootdisk"
}

thimsy_load_bootdisk() {
	BOOT_DISK= ROOT_PART= DATA_PART= BOOT_HOW= BOOT_EMMC=0
	[ -r "$R/run/thimsy/bootdisk" ] || return 1
	while IFS='=' read -r _k _v; do
		case $_k in
		BOOT_DISK) BOOT_DISK=$_v ;;
		ROOT_PART) ROOT_PART=$_v ;;
		DATA_PART) DATA_PART=$_v ;;
		BOOT_HOW) BOOT_HOW=$_v ;;
		BOOT_EMMC) BOOT_EMMC=$_v ;;
		esac
	done < "$R/run/thimsy/bootdisk"
	[ -n "$BOOT_DISK" ]
}

# --- the device family -----------------------------------------------------

# thimsy_family: FAMILY from /run/thimsy/family (S02props writes it), else
# from ro.thimsy.family, else the only family the root carries.
thimsy_family() {
	FAMILY=
	if [ -r "$R/run/thimsy/family" ]; then
		read -r FAMILY < "$R/run/thimsy/family" || :
		[ -n "$FAMILY" ] && return 0
	fi
	if [ -r "$R/run/thimsy/props/ro/ro.thimsy.family" ]; then
		read -r FAMILY < "$R/run/thimsy/props/ro/ro.thimsy.family" || :
		[ -n "$FAMILY" ] && return 0
	fi
	_n=0
	_only=
	for _d in "$R"/usr/share/thimsy/family/*/; do
		[ -d "$_d" ] || continue
		_n=$((_n + 1))
		_d=${_d%/}
		_only=${_d##*/}
	done
	if [ "$_n" -eq 1 ]; then
		FAMILY=$_only
	fi
	[ -n "$FAMILY" ]
}

# thimsy_family_hook ACTION: source the family's hook with THIMSY_HOOK=ACTION.
# Sourcing saves a fork on the boot path; the hook must not call exit.
thimsy_family_hook() {
	thimsy_family || return 0
	_hook=$R/usr/share/thimsy/family/$FAMILY/hook
	[ -r "$_hook" ] || return 0
	THIMSY_HOOK=$1
	. "$_hook"
}
