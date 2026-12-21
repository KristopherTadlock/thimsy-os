# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# Parity-14's platform tests, included by ../platform.mk: the debugging rows of
# settings.d/usb.inc (settings_usb_test.cpp).
PLAT_TESTS += settings_usb_test
PLAT_SRCS_settings_usb_test := Settings.cpp Capabilities.cpp
# The Debug seam (debug_seam_test.cpp): the session's credential key, and the password handed to
# the session in a file of Nano's own folder.
PLAT_TESTS += debug_seam_test
PLAT_SRCS_debug_seam_test := Debug.cpp SysSeams.cpp ControlKeys.cpp
PLAT_NANO_SRCS_debug_seam_test := NanoPlatform.cpp
