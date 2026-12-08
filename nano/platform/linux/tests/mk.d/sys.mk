# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# SEAM-SYS's platform tests (CU-SEAM-SYS), included by ../platform.mk: the settings rows of
# settings.d/sys.inc and the Linux system seams (performance mode, factory reset, radios, clock),
# with the control keys' request sequence and nanoplat::get() (NanoPlatform.cpp; the test gives its
# own SystemActions through SysSeams.h's hooks).
PLAT_TESTS += settings_sys_test
PLAT_SRCS_settings_sys_test := Settings.cpp Capabilities.cpp ControlKeys.cpp \
	SysSeams.cpp PerfMode.cpp FactoryReset.cpp Radios.cpp Clock.cpp
PLAT_NANO_SRCS_settings_sys_test := NanoPlatform.cpp
