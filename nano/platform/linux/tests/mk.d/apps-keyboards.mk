# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# CU-W40-C1's platform test, included by ../platform.mk: the Linux Apps and Keyboards seams.
PLAT_TESTS += apps_keyboards_test
# forceStop closes the launch in front through the stage (GamePause.cpp, which reads NanoJson).
PLAT_SRCS_apps_keyboards_test := Apps.cpp Keyboards.cpp LaunchWatch.cpp GamePause.cpp
PLAT_NANO_SRCS_apps_keyboards_test := NanoJson.cpp
