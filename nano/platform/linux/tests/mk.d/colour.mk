# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# DISPLAY-2's platform tests (CU-DISPLAY-2), included by ../platform.mk: settings.d/colour.inc's rows.
# The colour, the DC dim and the refresh lock themselves are display_test (display/Display.cpp over
# a recording Kms and a fake ioctl) and power_test (the backlight level Power publishes), which
# platform.mk registers.
PLAT_TESTS += settings_colour_test
PLAT_SRCS_settings_colour_test := Settings.cpp Capabilities.cpp
