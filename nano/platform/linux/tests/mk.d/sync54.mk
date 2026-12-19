# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# SYNC54's platform-test link fixes, included by ../platform.mk: nano-144's provision file
# (NanoProvisionFile.cpp, stickClicks) reads the ownership sidecar (NanoOwnedFiles.cpp), and
# NanoLaunch.cpp respells storage paths through the StorageNames seam (Linux's
# StorageNames.cpp). Every test that links either links these too.
PLAT_NANO_SRCS_emulators_test += NanoOwnedFiles.cpp
PLAT_NANO_SRCS_launcher_test += NanoOwnedFiles.cpp
PLAT_NANO_SRCS_linuxplatform_test += NanoOwnedFiles.cpp
PLAT_SRCS_emulators_test += StorageNames.cpp
PLAT_SRCS_launcher_test += StorageNames.cpp
PLAT_SRCS_linuxplatform_test += StorageNames.cpp
# HotkeyPaths.cpp reads the launcher's running list through the platform (slice 3).
PLAT_NANO_SRCS_hotkeypaths_test += NanoPlatform.cpp
