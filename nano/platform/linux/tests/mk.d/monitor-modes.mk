# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# MONITOR-MODES' platform test (CU-W40-D7-2), included by ../platform.mk: Linux's monitor modes over
# a fake Env (monitormodes_test.cpp), on the shared Holder and rules. The seam's functions
# (MonitorModesSeam.cpp) re-splash through the display and are display_test's side (the live
# retarget, W40-D7c).
PLAT_TESTS += monitormodes_test
PLAT_SRCS_monitormodes_test := MonitorModes.cpp
PLAT_NANO_SRCS_monitormodes_test := NanoMonitorPolicy.cpp NanoMonitorHolder.cpp
