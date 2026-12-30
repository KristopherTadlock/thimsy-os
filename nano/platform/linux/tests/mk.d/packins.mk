# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# CU-PACKINS-KEPT and CU-SCUMMVM-SKY's platform test, included by ../platform.mk: the pack-in games a kept
# library lacks and Beneath a Steel Sky in ScummVM's list, on scratch folders, with a power cut at every step.
PLAT_TESTS += packins_test
PLAT_SRCS_packins_test := PackInsFiles.cpp
PLAT_NANO_SRCS_packins_test := NanoJson.cpp NanoProvisionFile.cpp NanoOwnedFiles.cpp NanoScummvmList.cpp
