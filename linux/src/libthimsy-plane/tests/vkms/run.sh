#!/bin/bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# Runs turned_vkms over every case on a vkms card (modprobe vkms enable_overlay=1 enable_writeback=1), as
# root: run.sh <turned_vkms> <libthimsy-plane.so> <folder for the logs and pictures of failures>.
# Exit 0 when every case passed. .github/workflows/turned-vkms.yml runs it; nothing here needs a device.
set -uo pipefail
prog=$(readlink -f "$1") hook=$(readlink -f "$2")
mkdir -p "$3" && out=$(readlink -f "$3") || exit 1
card=
for c in /sys/class/drm/card*-Virtual-*; do
	[ -e "$c" ] && card=/dev/dri/$(basename "$c" | cut -d- -f1) && break
done
[ -n "$card" ] || { echo "no vkms card" >&2; exit 1; }
passed=0 failed=0

run() { # shape, THIMSY_PANEL_ROTATION, path, extra
	local shape=$1 turn=$2 path=$3 extra=$4 name dir env=()
	name=$shape-$turn-$path${extra:+-$extra}
	dir=$out/$name
	mkdir -p "$dir/run"
	# The live orientation starts on a plane and needs the copy where vkms, which cannot scale, must fit.
	[ "$path" = none ] || [ "$extra" = live ] || env+=("THIMSY_TURN_PATH=$path")
	[ "$extra" != kept ] || env+=("THIMSY_STAGE_SOCK=$dir/stage.sock")
	[ "$extra" != menu ] || env+=("THIMSY_OVERLAY_SOCK=$dir/overlay.sock")
	if env "${env[@]}" THIMSY_PANEL_ROTATION="$turn" THIMSY_RUN_DIR="$dir/run" THIMSY_PERSIST_FILE="$dir/persist.props" \
		THIMSY_SHADER_CACHE="$dir/cache" THIMSY_COLOUR_FILE="$dir/colour" LD_PRELOAD="$hook" \
		timeout 90 "$prog" "$card" "$shape" "$path" "${extra:--}" "$dir" >"$dir/log" 2>&1; then
		passed=$((passed + 1))
		echo "PASS $name"
		rm -r "$dir"
	else
		failed=$((failed + 1))
		echo "FAIL $name (exit $?)"
		sed 's/^/    /' "$dir/log"
	fi
}

for shape in mesa legacy; do
	run $shape 0 none ""
	for turn in 90 180 270; do
		for path in plane overlay copy; do
			run $shape $turn $path ""
		done
	done
done
for turn in 90 180 270; do
	for path in plane overlay copy; do
		run mesa $turn $path menu
		run mesa $turn $path kept
	done
	for path in plane copy; do
		run mesa $turn $path shader
		run mesa $turn $path recreate
	done
done
run mesa 0 none shader
run mesa 0 none kept
run legacy 90 plane kept
run legacy 270 overlay kept
run mesa 90 plane live
run mesa 180 plane live
run legacy 90 plane restore
run legacy 270 overlay restore
run legacy 180 plane restore
echo "$((passed + failed)) cases, $failed failed"
[ $failed = 0 ]
