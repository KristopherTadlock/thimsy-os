# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# RGB-LED's platform tests (CU-RGB-LED), included by ../platform.mk: the RGB rows of
# settings.d/rgb.inc (settings_rgb_test.cpp).
PLAT_TESTS += settings_rgb_test
PLAT_SRCS_settings_rgb_test := Settings.cpp Capabilities.cpp
