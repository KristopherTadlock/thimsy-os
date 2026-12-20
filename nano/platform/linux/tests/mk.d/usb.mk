# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# Parity-14's platform test, included by ../platform.mk: the debugging rows of
# settings.d/usb.inc (settings_usb_test.cpp).
PLAT_TESTS += settings_usb_test
PLAT_SRCS_settings_usb_test := Settings.cpp Capabilities.cpp
