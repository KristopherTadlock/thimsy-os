# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# LAUNCH-NANO's platform tests (CU-LAUNCH-NANO), included by ../platform.mk: the launcher builds each
# launch from the emulator definitions (NanoEmuDefs.cpp with NanoJson.cpp, the process's set from
# Emulators.cpp), reads a ScummVM game's ID with NanoLaunch.cpp's readLaunchFileId and writes
# launch.json with NanoJson.cpp, and reads Dual-Stack Display's list with NanoPkgList.cpp. Every test
# that links Launcher.cpp links them too, and GamePause.cpp and SysSeams.cpp (parity item 4's switch
# sends the stage `close` and waits for the session's answer; overlay-launch.mk adds both to
# launcher_test and emulators_test).
PLAT_SRCS_launcher_test += Emulators.cpp
PLAT_NANO_SRCS_launcher_test += NanoEmuDefs.cpp NanoJson.cpp NanoLaunch.cpp NanoPkgList.cpp
PLAT_NANO_SRCS_emulators_test += NanoLaunch.cpp NanoPkgList.cpp
PLAT_NANO_SRCS_linuxplatform_test += NanoLaunch.cpp NanoPkgList.cpp
