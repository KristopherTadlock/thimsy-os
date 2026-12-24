#!/bin/sh
# How many reports a second each Bluetooth controller sends, on a running device. Only reads: it
# sends the controllers nothing and sets nothing (docs/linux/TEST-PLAN.md, "Bluetooth controllers";
# DECISIONS.md CU-SYNC58-BT-5).
#
# Usage, as root on the device:  sh bt_pad_rate.sh [SECONDS]      (default 10, 1 to 600)
# Turn a stick on every controller, without stopping, until it has finished: most send a report only
# when something changed.
#
# For each controller: its name and the end of its address, its hidraw node, the reports in one
# second, and the connection interval that BlueZ has stored for it (none for a classic one: it has no
# such interval). A Bluetooth LE controller sends at most one report for each interval, in most
# firmware, so 90 a second is an interval of about 11.25 ms and 27 a second is about 37.5 ms. The
# reports counted are what games get. No key of a pairing is read out or printed.
#
# THIMSY_ROOT: a folder used instead of / (the test).
set -u

root=${THIMSY_ROOT:-}
secs=${1:-10}
case $secs in
	''|*[!0-9]*) echo "usage: sh bt_pad_rate.sh [SECONDS]" >&2; exit 2 ;;
esac
if [ "$secs" -lt 1 ] || [ "$secs" -gt 600 ]; then
	echo "bt_pad_rate: 1 to 600 seconds" >&2
	exit 2
fi

# value KEY FILE: the text after KEY= in the first line that has it.
value() {
	sed -n "s/^$1=//p" "$2" 2>/dev/null | head -n 1
}

# interval ADDRESS: BlueZ's stored connection interval, "" when there is none.
interval() {
	for info in "$root"/var/lib/bluetooth/*/"$1"/info; do
		[ -f "$info" ] || continue
		section=$(sed -n '/^\[ConnectionParameters\]/,/^$/p' "$info")
		min=$(printf '%s\n' "$section" | sed -n 's/^MinInterval=\([0-9]*\).*/\1/p' | head -n 1)
		max=$(printf '%s\n' "$section" | sed -n 's/^MaxInterval=\([0-9]*\).*/\1/p' | head -n 1)
		if [ -z "$min" ] || [ -z "$max" ]; then
			continue
		fi
		# Units of 1.25 ms.
		echo "stored interval $(ms "$min") to $(ms "$max") ms"
		return
	done
}

ms() {
	h=$(($1 * 125))
	printf '%d.%02d' $((h / 100)) $((h % 100))
}

# One read of a hidraw node is one report. conv=sync makes each read 256 bytes, so the bytes that
# come out are 256 for each report, whatever a report's own size is.
measure() {
	bytes=$(timeout "$secs" dd if="$1" bs=256 conv=sync 2>/dev/null | wc -c)
	reports=$((bytes / 256))
	tenths=$((reports * 10 / secs))
	line="$2: $((tenths / 10)).$((tenths % 10)) reports a second ($reports in $secs s)"
	[ -z "$3" ] || line="$line, $3"
	echo "$line"
}

found=0
for sys in "$root"/sys/class/hidraw/hidraw*; do
	uevent=$sys/device/uevent
	[ -f "$uevent" ] || continue
	id=$(value HID_ID "$uevent")
	case $id in
		0005:*) ;;   # BUS_BLUETOOTH, classic (hidp) and LE (uhid)
		*) continue ;;
	esac
	node=${sys##*/}
	if [ ! -r "$root/dev/$node" ]; then
		echo "$node: not readable; run this as root" >&2
		continue
	fi
	name=$(value HID_NAME "$uevent")
	addr=$(value HID_UNIQ "$uevent" | tr 'abcdef' 'ABCDEF')
	[ "$found" -gt 0 ] || echo "Turn a stick on every controller for $secs seconds."
	found=$((found + 1))
	stored=
	[ -z "$addr" ] || stored=$(interval "$addr")
	measure "$root/dev/$node" "${name:-no name} (${addr#"${addr%?????}"}), $node" "$stored" &
done
wait
if [ "$found" -eq 0 ]; then
	echo "No Bluetooth controller is connected."
	exit 1
fi
