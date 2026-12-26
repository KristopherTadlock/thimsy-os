#!/bin/sh
# 25-dev-defaults.sh TARGET_DIR: first-start settings of development images.
# SPDX-License-Identifier: MIT
#
# Added to thimsy-data's persist-defaults.props, which S01props seeds into
# persist.props where the user has chosen nothing (CU-FIRST-BOOT-17):
# - USB Debugging on, so a computer on the cable reaches SSH when the screen
#   or the controls do not work;
# - Screen Off Timeout Never, so a test does not end in a deep sleep that no
#   unit has tried yet (docs/linux/TEST-PLAN.md, DEEPSLEEP).
# Release images are left as they are. Repeatable: the target is built again
# and again.
set -eu
target=${1:?usage: 25-dev-defaults.sh TARGET_DIR}
props=$target/usr/share/thimsy/persist-defaults.props
grep -qx 'ro.thimsy.build.type=dev' "$target/usr/share/thimsy/build.props" 2>/dev/null || exit 0
[ -f "$props" ] || exit 0
tmp=$props.tmp
grep -v -e '^persist\.thimsy\.usb\.debug=' -e '^persist\.thimsy\.system\.screen_off_timeout=' "$props" > "$tmp" || :
{
	echo "persist.thimsy.usb.debug=1"
	echo "persist.thimsy.system.screen_off_timeout=-1"
} >> "$tmp"
mv "$tmp" "$props"
