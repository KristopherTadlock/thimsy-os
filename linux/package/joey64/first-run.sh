# Joey64's first start on Linux, answered before it happens (CU-JOEY64-LINUX-4).
# SPDX-License-Identifier: MIT
#
# Sourced by joey64-run, which the launch runs as the user its kind has (game or app;
# ROOT-ORDERS-1): never as root, so every file
# and folder made here is the game user's own and Joey64 can rewrite it, and no root write ever goes through a
# name the game user could plant (CU-REVIEW-48). It runs before Joey64 starts, so it never races a first launch.
#
# The writers (each file whole or not at all) and the used-profile guard are mods/joey64/seed.sh's, which
# Android's setup hook uses too (installed beside this file as seed.sh): the same players 1-4 and buttons in
# controls/all.json, the same hotkeys.json, connecting.json (the new-controller question answered Never) and
# toggleface.done bytes, and the same DataStore protobuf writer. Android binds the players to gammapad's slot devices, Linux to thimsy-padd's
# (OA-86): only the devices' descriptors and player 1's name differ. What Linux adds is the folders, as plain paths under Android's own key
# names, which Joey64's Linux build reads (SettingsStore.kt and DataFolder.kt at the pinned release,
# v0.2.18-linux4; Android's hold content:// URIs there):
#   files/datastore/launcher_settings.preferences_pb (Joey64's root is JOEY64_HOME, item 4 section 2)
#     rom_folders         string set: the N64 ROMs folder, <games drive>/ROMs/n64, else internal storage's
#                         /storage/emulated/0/ROMs/n64 (Android's hook gives primary:ROMs/n64 the same way;
#                         Nano's ROM seeding adds every other drive's later, CU-JOEY64-LINUX-5)
#     import_asked        bool, shared key: the "import saves from RetroArch" offer is answered
#     data_folder         string, with a games drive only: <games drive>/emulator_config/joey64
#     data_asked          bool, shared key, with data_folder
#   shared_prefs/data_folder.xml (SharedPreferences XML, Joey64's KeyValueStore on Linux, item 4 section 3)
#     tree                string, with a games drive only: the same folder, which is what Joey64 reads
# setup_done stays unset, so Joey64 still offers its RetroAchievements sign-in, as on Android.
# Nothing answers Continue on Play (savesettings/saves.json), as on Android (CU-JOEY64-LINUX-11).
# Owners and modes: the caller's (the game user's); folders made here 0771 (Joey64's root 0700, as Joey64 makes
# it), files 0660, as Android's hook leaves them.
#
# Test seams (linux/tests/test_joey64_first_run.py): THIMSY_ROOT prefixes /run, /proc and /storage, as the init
# scripts' (docs/init.md); a device sets none.

JOEY64_ROMS=n64

joey64_log() {
	echo "joey64-run: $*" >&2
}

# The card Nano keeps the emulators' files on (CU-CARD-FILES), which the launch names in THIMSY_CARD_FILES as
# <card>/emulator_config/joey64: the boot card's games drive, else the first card that can be written to. A start
# without it (by hand) finds the games drive itself.
joey64_card() {
	local r=${THIMSY_ROOT:-} card
	case ${THIMSY_CARD_FILES:-} in
	/storage/*/emulator_config/joey64)
		card=${THIMSY_CARD_FILES%/emulator_config/joey64}
		case ${card#/storage/} in '' | .* | */*) ;; *)
			if [ -d "$r$card" ] && [ -w "$r$card" ] && [ ! -L "$r$card" ]; then
				echo "$card"
				return 0
			fi ;;
		esac ;;
	esac
	joey64_games_drive
}

# The boot card's games drive (CU-ESDE-STORE-2's rule, as Nano's Volumes takes it): a drive mounted at
# /storage/<id> from a partition of the boot disk (S00base's /run/thimsy/bootdisk), read-write and writable by
# this user; with several, the first by path. Nothing on an eMMC boot. The folders of the data partition that a
# launch has mounts of its own over (thimsy-session's core/LaunchViews.cpp: /storage/ports is one) are not drives.
joey64_games_drive() {
	local r=${THIMSY_ROOT:-} disk= k v dev mnt fs opts rest pat found=
	[ -r "$r/run/thimsy/bootdisk" ] || return 1
	while IFS='=' read -r k v; do
		[ "$k" = BOOT_DISK ] && disk=$v
	done <"$r/run/thimsy/bootdisk"
	case $disk in '' | */* | *[!A-Za-z0-9]*) return 1 ;; esac
	case $disk in
	*[0-9]) pat="/dev/${disk}p" ;;
	*) pat="/dev/${disk}" ;;
	esac
	[ -r "$r/proc/mounts" ] || return 1
	found=$(while read -r dev mnt fs opts rest; do
		case $dev in "$pat"[0-9]*) ;; *) continue ;; esac
		case ${dev#"$pat"} in *[!0-9]*) continue ;; esac
		case $mnt in /storage/*/* | /storage/.* | /storage/emulated | /storage/self | /storage/ports) continue ;; /storage/?*) ;; *) continue ;; esac
		case ",$opts," in *,ro,*) continue ;; esac
		[ -d "$r$mnt" ] && [ -w "$r$mnt" ] && [ ! -L "$r$mnt" ] || continue
		echo "$mnt"
	done <"$r/proc/mounts" | sort | head -n 1)
	[ -n "$found" ] || return 1
	echo "$found"
}

# A folder made by this seed: mode 0771, the caller's own (mkdir -p for the parents first).
joey64_mkdir() {
	[ -d "$1" ] && return 0
	mkdir -p "$1" && chmod 0771 "$1"
}

joey64_linux_first_run() {
	local r=${THIMSY_ROOT:-} home files ds prefs drive roms data f
	home=${JOEY64_HOME:-/storage/.local/share/joey64}
	case $home in /*) ;; *) joey64_log "JOEY64_HOME is not an absolute path; nothing seeded"; return 1 ;; esac
	home=$r$home
	files=$home/files
	ds=$files/datastore/launcher_settings.preferences_pb
	prefs=$home/shared_prefs
	if [ "$(id -u)" = 0 ]; then
		joey64_log "not seeding as root: Joey64 must own its files"
		return 1
	fi
	joey64_seed_guard "$ds" joey64_log "$home" "$files" "$files/controls" "$files/controls/all.json" \
		"$files/controls/hotkeys.json" "$files/controls/toggleface.done" "$files/controls/connecting.json" \
		"$files/datastore" "$prefs" \
		"$prefs/data_folder.xml" || return 0
	joey64_log "answering Joey64's first-run questions"
	# Nano's sharp bilinear rule (mods/hotkeys/linux/joey64.json) may have made files/video before this first
	# start, with the parent's mode: Joey64's root is 0700 and files 0771 either way.
	mkdir -p "$home" && chmod 0700 "$home" || return 1
	joey64_mkdir "$files" && chmod 0771 "$files" && joey64_mkdir "$files/controls" && joey64_mkdir "$files/datastore" || return 1
	joey64_controls "$files/controls" padd || return 1
	for f in all.json hotkeys.json toggleface.done connecting.json; do
		[ ! -f "$files/controls/$f" ] || chmod 0660 "$files/controls/$f"
	done
	drive=$(joey64_card) || drive=
	if [ -n "$drive" ]; then
		roms=$drive/ROMs/$JOEY64_ROMS
		data=$drive/emulator_config/joey64
		mkdir -p "$r$data" || data=
	else
		roms=/storage/emulated/0/ROMs/$JOEY64_ROMS
		data=
	fi
	mkdir -p "$r$roms" || roms=
	{
		[ -n "$roms" ] && joey64_pb_put rom_folders set "$roms"
		joey64_pb_put import_asked bool
		if [ -n "$data" ]; then
			joey64_pb_put data_folder str "$data"
			joey64_pb_put data_asked bool
		fi
	} | joey64_write "$ds.answers" || return 1
	if [ -n "$data" ] && [ ! -e "$prefs/data_folder.xml" ]; then
		joey64_mkdir "$prefs" || return 1
		printf "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n    <string name=\"tree\">%s</string>\n</map>\n" \
			"$data" | joey64_write "$prefs/data_folder.xml" || return 1
	fi
	# Under its own name last: once it is there the profile counts as used and
	# nothing here runs again, so a run cut short leaves the questions to Joey64.
	mv -f "$ds.answers" "$ds"
}
