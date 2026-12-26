#!/bin/sh
# 30-permissions.sh TARGET_DIR: modes, mount points and runtime links of the
# read-only root, and the serial getty of dev images.
# SPDX-License-Identifier: MIT
#
# - the init scripts, D50ssh's helpers (ssh-gate, thimsy-ssh-passwd) and
#   the network's (wpa-action, udhcpc.script, wired-action) executable (a
#   checkout that lost its modes still works);
# - /init -> sbin/init, the program every kernel command line starts
#   (init=/init: tools/fit.py, run-qemu.sh; a disk root never tries /init by
#   itself). BusyBox takes its applet from the name it was started by, "init"
#   either way, and is PID 1 as the kernel execs it; the kernel has mounted
#   devtmpfs (CONFIG_DEVTMPFS_MOUNT) and S00base mounts the rest. A /init that
#   is a file (a splash of our own, later) is kept. The build stops unless
#   /init ends at an executable file of this root: the kernel does not fall
#   back from an init= that fails, it panics. BusyBox's /linuxrc is only for
#   an initrd, which Thimsy has none of: nothing needs it;
# - mount points: /storage (the data partition, S00base);
# - /etc/localtime -> /storage/.config/thimsy/localtime (Nano rewrites the
#   target; plan 5.2, "Time");
# - /etc/resolv.conf -> /run/resolv.conf: Buildroot's skeleton has the file in
#   /tmp, but a launched game or app has a /tmp of its own (ROOT-ORDERS-2) and
#   must still resolve names; /run is root's alone and the same for all;
# - /root stays the directory Buildroot's skeleton and system/device_table.txt
#   ("/root d 700") make: on dev builds, and release builds with SSH turned
#   on, S00base bind-mounts /storage/.config/thimsy/home/root over it at boot
#   (0700, owned by root), so SSH keys and shell history survive; release
#   builds with SSH off keep it empty and read-only (D50ssh binds it when
#   SSH is turned on later, through "S00base home"). A link here would
#   point at a path that does not exist at build time, which makedevs (run on
#   the device table under fakeroot) can't chmod and chown;
# - /dev/block/by-name is never part of the root (IMPLEMENTATION B.5);
# - dev images (BR2_TARGET_GENERIC_GETTY=y) get a getty line in inittab,
#   release images none (decision I37). The overlay's inittab replaces the
#   one Buildroot edits, so the line is added here.
# The /data, /system and /sdcard links are 10-android-links.sh's.
set -eu

target=${1:?usage: 30-permissions.sh TARGET_DIR}
config=${BR2_CONFIG:-}

cfg() {
	[ -n "$config" ] && [ -r "$config" ] || return 0
	sed -n "s/^$1=\"\{0,1\}\([^\"]*\)\"\{0,1\}\$/\1/p" "$config" | tail -n 1
}

# /init, and what it ends at. readlink -f follows the links on the build host,
# where an absolute one would leave the root, so the result must be under it.
if [ -L "$target/init" ] || [ ! -e "$target/init" ]; then
	ln -sfn sbin/init "$target/init"
fi
top=$(cd "$target" && pwd -P)
init=$(readlink -f "$target/init" 2> /dev/null) || init=
case $init in
"$top"/*) ;;
*) init= ;;
esac
if [ -z "$init" ] || [ ! -f "$init" ] || [ ! -x "$init" ]; then
	echo "30-permissions: /init (the command line's init=/init) is no executable file in the root: the kernel would panic (is BusyBox's init applet on?)" >&2
	exit 1
fi

# Executable scripts.
for f in "$target"/etc/init.d/rcS "$target"/etc/init.d/rcK "$target"/etc/init.d/rcD \
	"$target"/etc/init.d/S[0-9][0-9]* "$target"/etc/init.d/deferred/D[0-9][0-9]* \
	"$target"/usr/share/thimsy/family/*/hook \
	"$target"/usr/libexec/thimsy/ssh-gate "$target"/usr/sbin/thimsy-ssh-passwd \
	"$target"/usr/share/thimsy/net/wpa-action "$target"/usr/share/thimsy/net/udhcpc.script \
	"$target"/usr/share/thimsy/net/wired-action; do
	[ -f "$f" ] && chmod 0755 "$f"
done
for f in "$target"/usr/share/thimsy/init/lib.sh "$target"/usr/share/thimsy/net/net.sh \
	"$target"/etc/thimsy/init.conf; do
	[ -f "$f" ] && chmod 0644 "$f"
done

# Mount points.
mkdir -p "$target/storage" "$target/run" "$target/tmp"

# Links into the data partition.
ln -sfn /storage/.config/thimsy/localtime "$target/etc/localtime"
ln -sfn /run/resolv.conf "$target/etc/resolv.conf"
# /root: a plain directory (an earlier build of this tree made it a link).
if [ -L "$target/root" ]; then
	rm -f "$target/root"
fi
mkdir -p "$target/root"
chmod 0700 "$target/root"

# Never a by-name directory in the root.
if [ -e "$target/dev/block/by-name" ]; then
	echo "30-permissions: $target/dev/block/by-name must not exist" >&2
	exit 1
fi

# The serial getty.
inittab=$target/etc/inittab
if [ -f "$inittab" ]; then
	sed -i '/# THIMSY_SERIAL$/d' "$inittab"
	if [ "$(cfg BR2_TARGET_GENERIC_GETTY)" = y ]; then
		port=$(cfg BR2_TARGET_GENERIC_GETTY_PORT)
		baud=$(cfg BR2_TARGET_GENERIC_GETTY_BAUDRATE)
		term=$(cfg BR2_TARGET_GENERIC_GETTY_TERM)
		[ -n "$baud" ] && [ "$baud" != keep ] || baud=0
		[ -n "$term" ] || term=vt100
		if [ -n "$port" ]; then
			printf '%s::respawn:/sbin/getty -L %s %s %s # THIMSY_SERIAL\n' \
				"$port" "$port" "$baud" "$term" >> "$inittab"
		fi
	fi
fi
