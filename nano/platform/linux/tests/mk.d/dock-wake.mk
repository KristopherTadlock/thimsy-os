# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# DOCK-WAKE's platform test (W40-D7d, CU-W40-D7-4), included by ../platform.mk: the Linux Dock seam,
# which reads the session's docked doze from sys.thimsy.dock.idle (Dock.cpp).
PLAT_TESTS += dock_test
PLAT_SRCS_dock_test := Dock.cpp
