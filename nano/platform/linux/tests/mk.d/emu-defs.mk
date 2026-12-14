# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# EMU-DEFS' platform tests (CU-EMU-DEFS), included by ../platform.mk: the Emulators answer from the
# emulator definitions (NanoEmuDefs.cpp, which reads them with NanoJson.cpp), and emulators_test
# also checks the EmulatorPaths seam's BIOS layout (EmulatorPaths.cpp's biosLayoutFor).
PLAT_SRCS_emulators_test += EmulatorPaths.cpp
# EmulatorPaths.cpp's romSeedReady asks the Linux Volumes whether the drives have settled.
PLAT_SRCS_emulators_test += Volumes.cpp
PLAT_NANO_SRCS_emulators_test += NanoEmuDefs.cpp NanoJson.cpp
PLAT_NANO_SRCS_linuxplatform_test += NanoEmuDefs.cpp NanoJson.cpp
