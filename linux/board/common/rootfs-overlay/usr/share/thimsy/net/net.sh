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
# back when the cable goes. A wired network without a default route (no
# router, or one the kernel refuses) keeps none: Wi-Fi stays the one in use,
# in its own subnet too, whose addresses the cable's may be the same as.

NET_RUN=$R/run/thimsy/net
RESOLV=$R/etc/resolv.conf

net_wired() {
	case $1 in
	eth[0-9]) return 0 ;;
	esac
	return 1
}

# net_metric IFACE: METRIC_OUT, the metric of its routes, and METRIC_BEHIND,
# its subnet's while it has no default route: behind Wi-Fi's.
net_metric() {
	METRIC_OUT=600
	METRIC_BEHIND=600
	if net_wired "$1"; then
		METRIC_OUT=10${1#eth}
		METRIC_BEHIND=70${1#eth}
	fi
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

# net_route ACTION NET IFACE METRIC [IP]: the route to NET, on the link itself.
net_route() {
	"$IP" route "$1" "$2" dev "$3" scope link ${5:+src "$5"} metric "$4" 2>/dev/null
}

# net_default IFACE IP ROUTER SUBNET PREFIX: the default route. The kernel takes
# only a router it has a route to: one outside the subnet (a /32 lease's always
# is) gets a route of its own first, as on Android. 0.0.0.0 and the address
# itself, which it takes too, are no router.
net_default() {
	case $3 in
	'' | 0.0.0.0 | "$2") return 1 ;;
	esac
	_host=
	if ! net_subnet "$3" "$5" || [ "$SUBNET_OUT" != "$4" ]; then
		_host=$3/32
		net_route replace "$_host" "$1" "$METRIC_OUT" "$2" || :
	fi
	"$IP" route replace default via "$3" dev "$1" metric "$METRIC_OUT" 2>/dev/null && return 0
	thimsy_log $TAG "no default route through $3"
	[ -z "$_host" ] || net_route del "$_host" "$1" "$METRIC_OUT" || :
	return 1
}

# net_address IFACE IP PREFIX ROUTER: the address, the route to its subnet and
# the default route ("" for no router), with the interface's metric. False when
# the address was not set. DEFAULT_OUT is 1 when the default route was. The
# kernel's own subnet route has no metric, and the first one made would win:
# Wi-Fi's, usually, with the cable in the same network. A wired subnet's route
# starts behind Wi-Fi's and goes before it once there is a default route.
net_address() {
	DEFAULT_OUT=0
	net_metric "$1"
	_subnet=
	if net_subnet "$2" "$3"; then
		_subnet=$SUBNET_OUT
		"$IP" addr replace "$2/$3" broadcast + dev "$1" noprefixroute 2>/dev/null &&
			net_route replace "$_subnet" "$1" "$METRIC_BEHIND" "$2" || return 1
	else
		"$IP" addr replace "$2/$3" broadcast + dev "$1" 2>/dev/null || return 1
	fi
	net_default "$1" "$2" "$4" "$_subnet" "$3" && DEFAULT_OUT=1
	[ "$METRIC_BEHIND" != "$METRIC_OUT" ] || return 0
	# What a lease before this one set with the other metric goes.
	if [ $DEFAULT_OUT = 1 ]; then
		[ -z "$_subnet" ] || {
			net_route replace "$_subnet" "$1" "$METRIC_OUT" "$2" &&
				net_route del "$_subnet" "$1" "$METRIC_BEHIND"
		}
	else
		[ -z "$_subnet" ] || net_route del "$_subnet" "$1" "$METRIC_OUT"
		"$IP" route del default dev "$1" metric "$METRIC_OUT" 2>/dev/null
	fi
	return 0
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
# whose script takes it too. False when the file or the proxy could not be
# written: wpa-action then does not count its network as applied.
net_publish() {
	(
		exec 8> "$NET_RUN/publish.lock"
		"$FLOCK" 8 || :
		_bad=0
		for _w in "$NET_RUN"/resolv.eth[0-9] "$NET_RUN/resolv.wifi"; do
			[ -r "$_w" ] || continue
			while IFS= read -r _l; do
				printf '%s\n' "$_l" || _bad=1
			done < "$_w" > "$RESOLV" || _bad=1
			[ $_bad = 0 ] || thimsy_log $TAG "could not write the name servers"
			break
		done
		# A network's proxy is only Wi-Fi's (wpa-action's settings).
		_proxy=
		if ! wired_up; then
			[ -r "$NET_RUN/active" ] || exit $_bad
			while IFS='=' read -r _k _v; do
				[ "$_k" = proxy ] && _proxy=$_v
			done < "$NET_RUN/active"
		fi
		thimsy_persist persist.thimsy.net.proxy ''
		[ "$PERSIST_OUT" = "$_proxy" ] && exit $_bad
		"$PROP" set persist.thimsy.net.proxy "$_proxy" > /dev/null 2>&1 || {
			_bad=1
			thimsy_log $TAG "could not set the proxy"
		}
		exit $_bad
	)
}
