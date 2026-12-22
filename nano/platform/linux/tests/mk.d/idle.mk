# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# parity-13's platform tests, included by ../platform.mk: the Developer Options rows of
# settings.d/idle.inc (settings_idle_test.cpp).
PLAT_TESTS += settings_idle_test
PLAT_SRCS_settings_idle_test := Settings.cpp Capabilities.cpp
