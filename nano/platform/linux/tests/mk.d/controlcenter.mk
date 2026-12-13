# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# DUAL-PANEL-b2's platform test (CU-DUAL-PANEL-6), included by ../platform.mk: the Control Center
# seam (ControlCenter.cpp) over the property store, its volume request through ControlKeys.cpp's
# sessionRequest.
PLAT_TESTS += controlcenter_test
PLAT_SRCS_controlcenter_test := ControlCenter.cpp ControlKeys.cpp
