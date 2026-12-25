# net.sh: what the two networks, Wi-Fi and wired, share (CU-FIRST-BOOT-9).
# SPDX-License-Identifier: MIT
#
# Sourced after init/lib.sh by wpa-action, wired-action and udhcpc.script,
# never run. Only eth0 to eth9 are a wired network, as on Android
# (EthernetTracker's default eth\d): the kernel names a USB adapter ethN and
# a link to another device's gadget, or this device's own gadget, usbN.
#
# As on Android the wired network is the one in use while it has a way out,
# with Wi-Fi left connected behind it: its default route has the smaller
# metric, and so has the route to its own subnet, for when both are the same
# home network. The name servers and the proxy are its own too. Each network's name
# servers are kept in $NET_RUN (resolv.wifi, resolv.ethN), so Wi-Fi's come
# back when the cable goes. A wired network without a router keeps none:
# Wi-Fi stays the one in use.

NET_RUN=$R/run/thimsy/net
RESOLV=$R/etc/resolv.conf

net_wired() {
	case $1 in
	eth[0-9]) return 0 ;;
	esac
	return 1
}

# net_metric IFACE: METRIC_OUT, its default route's metric.
net_metric() {
	METRIC_OUT=600
	net_wired "$1" && METRIC_OUT=10${1#eth}
	return 0
}

# net_subnet IP PREFIX: SUBNET_OUT, "NETWORK/PREFIX" of the address. False for
# one with no subnet (/32), and for what is no plain A.B.C.D (a hand edit).
net_subnet() {
	SUBNET_OUT=
	[ "$2" -ge 1 ] 2>/dev/null && [ "$2" -le 31 ] || return 1
	_rest=$1. _bits=$2 _net=
	for _i in 1 2 3 4; do
		_o=${_rest%%.*}
		_rest=${_rest#*.}
		case $_o in
		0 | [1-9] | [1-9][0-9] | [1-9][0-9][0-9]) ;;
		*) return 1 ;;
		esac
		if [ "$_bits" -ge 8 ]; then
			_m=255
		elif [ "$_bits" -le 0 ]; then
			_m=0
		else
			_m=$((256 - (1 << (8 - _bits))))
		fi
		_net=$_net${_net:+.}$((_o & _m))
		_bits=$((_bits - 8))
	done
	[ -z "$_rest" ] || return 1
	SUBNET_OUT=$_net/$2
}

# net_address IFACE IP PREFIX: the address, and the route to its subnet with
# the interface's metric. The kernel's own has none, and the first one made
# would win: Wi-Fi's, usually, with the cable in the same network.
net_address() {
	if net_subnet "$2" "$3"; then
		net_metric "$1"
		"$IP" addr replace "$2/$3" broadcast + dev "$1" noprefixroute 2>/dev/null &&
			"$IP" route replace "$SUBNET_OUT" dev "$1" scope link src "$2" \
				metric "$METRIC_OUT" 2>/dev/null
	else
		"$IP" addr replace "$2/$3" broadcast + dev "$1" 2>/dev/null
	fi
}

# net_run_dir: true while $NET_RUN is a folder root owns and no link (D30net's
# header): what is in it steers root.
net_run_dir() {
	mkdir -p "$NET_RUN" 2>/dev/null
	[ -d "$NET_RUN" ] && [ ! -L "$NET_RUN" ] && [ -O "$NET_RUN" ]
}

# udhcpc_runs PID: true while PID runs and is udhcpc (/proc/PID/comm: pids
# are reused).
udhcpc_runs() {
	kill -0 "$1" 2>/dev/null || return 1
	[ -r "$R/proc/$1/comm" ] || return 1
	_comm=
	read -r _comm < "$R/proc/$1/comm" || :
	[ "$_comm" = "${UDHCPC##*/}" ]
}

# stop_dhcp PIDFILE: TERM the running udhcpc and wait up to 2 s for it to end
# (then KILL it), and only then remove its pidfile. udhcpc removes its -p file
# as it exits, so one still running would remove the next one's; and it takes
# the signal only once its script has returned, so one still in "bound"
# would set its lease over a static address applied after it.
stop_dhcp() {
	[ -r "$1" ] || return 0
	_pid=
	read -r _pid < "$1" || :
	case $_pid in
	'' | *[!0-9]*) ;;
	*)
		if udhcpc_runs "$_pid"; then
			kill -TERM "$_pid" 2>/dev/null || :
			_i=0
			while udhcpc_runs "$_pid" && [ "$_i" -lt 20 ]; do
				sleep 0.1 2>/dev/null || sleep 1
				_i=$((_i + 1))
			done
			if udhcpc_runs "$_pid"; then
				thimsy_log $TAG "udhcpc $_pid did not end; killed"
				kill -KILL "$_pid" 2>/dev/null || :
			fi
		fi
		;;
	esac
	rm -f "$1"
}

# wired_up: true while a wired network is the one in use.
wired_up() {
	for _w in "$NET_RUN"/resolv.eth[0-9]; do
		[ -e "$_w" ] && return 0
	done
	return 1
}

# net_publish: /etc/resolv.conf and the proxy from the network in use. The
# file is written in place: it is the one every program's own view links to.
# The lock (fd 8) is only for this, never held while udhcpc is waited for,
# whose script takes it too.
net_publish() {
	(
		exec 8> "$NET_RUN/publish.lock"
		"$FLOCK" 8 || :
		for _w in "$NET_RUN"/resolv.eth[0-9] "$NET_RUN/resolv.wifi"; do
			[ -r "$_w" ] || continue
			while IFS= read -r _l; do
				printf '%s\n' "$_l"
			done < "$_w" > "$RESOLV"
			break
		done
		# A network's proxy is only Wi-Fi's (wpa-action's settings).
		_proxy=
		if ! wired_up; then
			[ -r "$NET_RUN/active" ] || exit 0
			while IFS='=' read -r _k _v; do
				[ "$_k" = proxy ] && _proxy=$_v
			done < "$NET_RUN/active"
		fi
		thimsy_persist persist.thimsy.net.proxy ''
		[ "$PERSIST_OUT" = "$_proxy" ] && exit 0
		"$PROP" set persist.thimsy.net.proxy "$_proxy" > /dev/null 2>&1 ||
			thimsy_log $TAG "could not set the proxy"
	)
}
