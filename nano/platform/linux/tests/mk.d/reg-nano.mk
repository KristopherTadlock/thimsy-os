# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# REG-NANO's platform tests (CU-REG-NANO), included by ../platform.mk: the settings fragments
# (settings_reg_nano_test.cpp) and the capabilities' detection rules (capabilities_test.cpp).
PLAT_TESTS += settings_reg_nano_test capabilities_test
PLAT_SRCS_settings_reg_nano_test := Settings.cpp Capabilities.cpp
PLAT_SRCS_capabilities_test := Capabilities.cpp Settings.cpp
