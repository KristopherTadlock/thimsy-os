# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# DUAL-PANEL's platform test (CU-DUAL-PANEL-2), included by ../platform.mk: the built-in panels seam
# (Panels.cpp) over the property store, as thimsy-prop writes device.json's panels.count.
PLAT_TESTS += panels_test
PLAT_SRCS_panels_test := Panels.cpp
