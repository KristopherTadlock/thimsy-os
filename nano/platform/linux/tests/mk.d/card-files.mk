# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: MIT
#
# CARD-FILES' platform test (CU-CARD-FILES), included by ../platform.mk: the move of the emulators' saves to
# the card and the links to it, on scratch folders, with a power cut and an error at every step. Every test
# that links Launcher.cpp links CardFiles.cpp too (platform.mk).
PLAT_TESTS += cardfiles_test
PLAT_SRCS_cardfiles_test := CardFiles.cpp
PLAT_NANO_SRCS_cardfiles_test := NanoJson.cpp
