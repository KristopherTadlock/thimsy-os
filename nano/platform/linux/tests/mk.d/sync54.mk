# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# SYNC54's platform-test link fixes, included by ../platform.mk: nano-144's provision file
# (NanoProvisionFile.cpp, stickClicks) reads the ownership sidecar (NanoOwnedFiles.cpp), so every
# test that links it links that too. NanoLaunch.cpp's StorageNames seam (Linux's StorageNames.cpp)
# is added by ../platform.mk for every target that needs it (PLAT_STORAGE_NAMES_USERS).
PLAT_NANO_SRCS_emulators_test += NanoOwnedFiles.cpp
PLAT_NANO_SRCS_launcher_test += NanoOwnedFiles.cpp
PLAT_NANO_SRCS_linuxplatform_test += NanoOwnedFiles.cpp
# Parity item 4's overlay_launch_test links Launcher.cpp's set (overlay-launch.mk), so this too.
PLAT_NANO_SRCS_overlay_launch_test += NanoOwnedFiles.cpp
# HotkeyPaths.cpp reads the launcher's running list through the platform (slice 3).
PLAT_NANO_SRCS_hotkeypaths_test += NanoPlatform.cpp
