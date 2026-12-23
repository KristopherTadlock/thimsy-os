#!/bin/bash
# Scratch (never merged): repeats launch_e2e.py's classes for a number of seconds, in LANES parallel lanes.
# usage: repeat.sh BIN SECONDS LANES CLASS...
bin=$1; secs=$2; lanes=$3; shift 3
cd "$(dirname "$0")/../../linux/src/thimsy-session/tests/e2e" || exit 2
out=$(mktemp -d)
lane() {
	local end=$((SECONDS + secs)) n=0 bad=0
	while [ $SECONDS -lt $end ] && [ $bad -lt 4 ]; do
		n=$((n + 1))
		if ! ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 THIMSY_SESSION_BIN=$bin \
			setarch "$(uname -m)" -R timeout 300 python3 -B launch_e2e.py "${@:2}" > "$out/$1.txt" 2>&1; then
			bad=$((bad + 1))
			cp "$out/$1.txt" "$out/fail-$1-$n.txt"
		fi
	done
	echo "$n $bad" > "$out/count-$1"
}
for l in $(seq "$lanes"); do lane "$l" "$@" & done
wait
for f in "$out"/fail-*; do [ -e "$f" ] && { echo "=== $f"; cat "$f"; }; done
cat "$out"/count-* | awk '{n += $1; b += $2} END {print "REPEAT " n " runs, " b " failed"; exit b > 0}'
