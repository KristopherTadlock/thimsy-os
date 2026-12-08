# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# BT-AGENT's platform tests (CU-BT-AGENT), included by ../platform.mk: network_test.cpp's pairing
# agent cases need nothing new, and the Linux BtPairing seam (BtPairing.cpp, which reaches the
# platform's Network through nanoplat::get()) is built and linked with them so it compiles.
PLAT_SRCS_network_test += BtPairing.cpp
PLAT_NANO_SRCS_network_test += NanoPlatform.cpp
