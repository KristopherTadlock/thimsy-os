# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# CU-W40-C3's platform test, included by ../platform.mk: the Linux LaunchWatch seam and the shared
# launch guard reading it.
PLAT_TESTS += launchwatch_test
PLAT_SRCS_launchwatch_test := LaunchWatch.cpp
