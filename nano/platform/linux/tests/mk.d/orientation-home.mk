# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# ORIENT's home rows (W40-D4b), included by ../platform.mk: settings.d/orientation-home.inc's
# Screen Orientation row and the restart a new turn asks for. The turn itself is display_test's.
PLAT_TESTS += settings_orientation_home_test
PLAT_SRCS_settings_orientation_home_test := Settings.cpp Capabilities.cpp
