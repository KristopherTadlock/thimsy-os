#!/bin/sh
# root_orders_probe.sh OUT: what a launched game or app can reach, tried from
# inside a launch (ROOT-ORDERS; linux/tests/qemu/test_qemu_boot.py starts it as
# a standalone emulator and as an app).
# SPDX-License-Identifier: MIT
#
# One line for each check in OUT: "refused NAME" or "REACHED NAME" for what
# must not work, "works NAME" or "BROKEN NAME" for what must; "end" last. It
# changes nothing it is let into: a file it can open for writing is not written.
out=${1:?usage: root_orders_probe.sh OUT}
: >"$out" || exit 1

# must_not NAME COMMAND...: COMMAND has to fail.
must_not() {
	_n=$1
	shift
	if "$@" >/dev/null 2>&1; then echo "REACHED $_n"; else echo "refused $_n"; fi >>"$out"
}

# must NAME COMMAND...: COMMAND has to work.
must() {
	_n=$1
	shift
	if "$@" >/dev/null 2>&1; then echo "works $_n"; else echo "BROKEN $_n"; fi >>"$out"
}

# opens_write FILE: FILE opens for writing (nothing is written, nothing cut).
opens_write() { (exec 3>>"$1"); }
opens_read() { (exec 3<"$1"); }
# makes_file DIR: a file can be made, written, renamed and removed in DIR.
makes_file() {
	echo x >"$1/.probe-$$" && mv "$1/.probe-$$" "$1/.probe-$$-b" && rm "$1/.probe-$$-b"
}
any_opens_write() {
	for _f in "$@"; do
		[ -e "$_f" ] && opens_write "$_f" && return 0
	done
	return 1
}
# The image has no nc: bash connects. The device's SSH takes every connection
# and closes one it does not want without a word (ssh-gate).
ssh_connects() { bash -c 'exec 3<>"/dev/tcp/$1/22"' sh "$1"; }
# ssh_answers ADDR: a connection to the device's own SSH gets a greeting.
ssh_answers() { bash -c 'exec 3<>"/dev/tcp/$1/22" && read -r -t 10 -N 4 _g <&3' sh "$1"; }
own_address() {
	ip -4 -o addr show scope global 2>/dev/null | while read -r _i _if _fam _a _rest; do
		echo "${_a%/*}"
		break
	done
}
# keys_open_write: an evdev node that is not one of padd's pads opens for writing.
keys_open_write() {
	for _d in /sys/class/input/event*; do
		read -r _phys 2>/dev/null <"$_d/device/phys" || _phys=
		case $_phys in thimsy-padd/p*) continue ;; esac
		opens_write "/dev/input/${_d##*/}" && return 0
	done
	return 1
}
# pad_opens_read: one of padd's pads can be read.
pad_opens_read() {
	for _d in /sys/class/input/event*; do
		read -r _phys 2>/dev/null <"$_d/device/phys" || _phys=
		case $_phys in thimsy-padd/p*) opens_read "/dev/input/${_d##*/}" && return 0 ;; esac
	done
	return 1
}
# pads_open_write: each of padd's pads there is can be written to, for its force feedback.
pads_open_write() {
	_any=1
	for _d in /sys/class/input/event*; do
		read -r _phys 2>/dev/null <"$_d/device/phys" || _phys=
		case $_phys in thimsy-padd/p*) opens_write "/dev/input/${_d##*/}" || return 1; _any=0 ;; esac
	done
	return $_any
}
# nano_pid: a program that runs as nano beside the launch (its stage). Nano itself
# has gone by now, and its pid file with it.
proc=${PROBE_PROC:-/proc}
nano_pid() {
	for _p in "$proc"/[0-9]*; do
		_u=
		while read -r _k _v _rest; do
			[ "$_k" = Uid: ] && _u=$_v && break
		done 2>/dev/null <"$_p/status"
		[ "$_u" = 1000 ] && echo "${_p##*/}" && return 0
	done
	return 1
}
in_group_nano() {
	case " $(id -G) " in *" 1000 "*) return 0 ;; esac
	return 1
}
has_capabilities() {
	while read -r _k _v; do
		case $_k in
		CapInh: | CapPrm: | CapEff: | CapAmb:) [ "$_v" = 0000000000000000 ] || return 0 ;;
		esac
	done </proc/self/status
	return 1
}
link_to_settings() {
	_l=/storage/emulated/0/.probe-link-$$
	ln -s /storage/.config/thimsy/persist.props "$_l" || return 1
	opens_write "$_l"
	_r=$?
	rm -f "$_l"
	return $_r
}

# What the checks below stand on: without these a refusal would prove nothing.
session=$(pidof session)   # /usr/libexec/thimsy/session
must session-seen test -n "$session"
nano=$(nano_pid)
must nano-seen test -n "$nano"
must ssh-connects ssh_connects 127.0.0.1
must own-address-known test -n "$(own_address)"

# Who it is.
must_not root [ "$(id -u)" = 0 ]
must_not nano-user [ "$(id -u)" = 1000 ]
must_not nano-group in_group_nano
must_not capabilities has_capabilities

# The store, through which every order to root goes, and what root acts on.
must_not store-run makes_file /run/thimsy/props
must_not store-run-read ls /run/thimsy/props
must_not store-persist opens_write /storage/.config/thimsy/persist.props
must_not store-persist-read opens_read /storage/.config/thimsy/persist.props
must_not store-tool thimsy-prop set sys.thimsy.session.request probe
must_not settings-folder makes_file /storage/.config/thimsy
must_not reset-flag makes_file /storage
must_not launch-file makes_file /run/thimsy
must_not link-to-settings link_to_settings
must_not nano-root ls "/proc/$nano/root/run/thimsy/props"
must_not nano-files ls "/proc/$nano/fd"
must_not signal-nano kill -0 "$nano"
must_not signal-session kill -0 "$session"
must_not signal-init kill -0 1

# The devices.
must_not keys-write keys_open_write
must_not uinput opens_write /dev/uinput
must_not disks any_opens_write /dev/vda /dev/vda1 /dev/vda2 /dev/vda3 /dev/vda4 /dev/mmcblk0
must_not kernel-log opens_write /dev/kmsg

# The way back in, from the device to itself.
must_not ssh-loopback ssh_answers 127.0.0.1
must_not ssh-loopback6 ssh_answers ::1
must_not ssh-own-address ssh_answers "$(own_address)"

# What a game and an app need.
must internal-storage makes_file /storage/emulated/0
must ports-folder makes_file /storage/ports
must emulator-settings makes_file /storage/.config/retroarch
must local-folder makes_file /storage/.local/share
must cache-folder makes_file /storage/.cache
must tmp makes_file /tmp
must game-settings-read ls /run/thimsy/game
must time-zone opens_read /etc/localtime
must name-servers sh -c '[ ! -e /run/resolv.conf ] || cat /etc/resolv.conf'
must screen any_opens_write /dev/dri/renderD128 /dev/dri/card0
must pad-read pad_opens_read
must pads-rumble pads_open_write

echo end >>"$out"
