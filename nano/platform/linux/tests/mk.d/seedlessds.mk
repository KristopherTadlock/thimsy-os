# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# SEEDLESSDS (parity-17, DECISIONS.md CU-SEEDLESS-LINUX), included by ../platform.mk: emulators_test
# runs the DS layout step (NanoDsLayout.cpp's run) on the places EmulatorPaths.cpp's
# dsLayoutPlacesFor gives a SeedlessDS launch, through the shared file Io (NanoDsLayoutIo.cpp).
PLAT_NANO_SRCS_emulators_test += NanoDsLayout.cpp NanoDsLayoutIo.cpp NanoRaConfig.cpp
