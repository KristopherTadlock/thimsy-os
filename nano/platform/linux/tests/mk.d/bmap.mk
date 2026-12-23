# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# BMAP's platform test (CU-BMAP), included by ../platform.mk: the button map's Linux places
# (ButtonMapPaths.cpp; the seam's function needs nanoplat::get, from NanoPlatform.cpp, and the
# emulator definitions, from Emulators.cpp and what it links: Launcher.cpp and so GamePause.cpp and SysSeams.cpp, and
# NanoProvisionFile.cpp's NanoOwnedFiles.cpp; ../platform.mk adds StorageNames.cpp).
PLAT_TESTS += buttonmappaths_test
PLAT_SRCS_buttonmappaths_test := ButtonMapPaths.cpp Emulators.cpp Launcher.cpp ControlKeys.cpp ShellGate.cpp \
	GamePause.cpp SysSeams.cpp
PLAT_NANO_SRCS_buttonmappaths_test := NanoPlatform.cpp NanoLaunchCommit.cpp NanoProvisionFile.cpp \
	NanoOwnedFiles.cpp NanoEmuDefs.cpp NanoJson.cpp NanoLaunch.cpp NanoPkgList.cpp
