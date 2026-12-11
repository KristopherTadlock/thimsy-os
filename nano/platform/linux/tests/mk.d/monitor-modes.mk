# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# MONITOR-MODES' platform test (CU-W40-D7-2), included by ../platform.mk: Linux's monitor modes over
# a fake Env (monitormodes_test.cpp), on the shared Holder and rules. MonitorModes.cpp's seam
# functions reach nanoplat::get() for the re-splash, so NanoPlatform.cpp is linked (the test never
# calls them).
PLAT_TESTS += monitormodes_test
PLAT_SRCS_monitormodes_test := MonitorModes.cpp
PLAT_NANO_SRCS_monitormodes_test := NanoPlatform.cpp NanoMonitorPolicy.cpp NanoMonitorHolder.cpp
