# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# DISP-OUT's platform tests (CU-DISP-OUT), included by ../platform.mk: settings.d/display.inc's row.
# The display itself is display_test, which platform.mk registers.
PLAT_TESTS += settings_display_test
PLAT_SRCS_settings_display_test := Settings.cpp Capabilities.cpp
