# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# PADD-XFORM's platform test (CU-PADD-XFORM), included by ../platform.mk: the pad settings padd
# applies (libthimsy's padd_settings.d/xform.inc) are supported and round-trip (settings_xform_test.cpp).
PLAT_TESTS += settings_xform_test
PLAT_SRCS_settings_xform_test := Settings.cpp Capabilities.cpp PadAxes.cpp
