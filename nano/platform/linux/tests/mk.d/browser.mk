# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# BROWSER's platform tests (parity item 18, CU-BROWSER), included by ../platform.mk:
# settings.d/browser.inc's Default Browser row.
PLAT_TESTS += settings_browser_test
PLAT_SRCS_settings_browser_test := Settings.cpp Capabilities.cpp
