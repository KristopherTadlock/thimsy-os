# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# SHARES' platform tests (CU-SHARES), included by ../platform.mk: the share secrets seam's Linux
# form, the shared share storage (nano/NanoShareConfig.cpp) on a scratch store, and the settings row
# of settings.d/shares.inc.
PLAT_TESTS += shares_test
PLAT_SRCS_shares_test := ShareSecrets.cpp Settings.cpp Capabilities.cpp
PLAT_NANO_SRCS_shares_test := NanoShareConfig.cpp
