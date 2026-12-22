# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# parity-01's platform test, included by ../platform.mk: Linux's SetupInstall.
PLAT_TESTS += setup_install_test
PLAT_SRCS_setup_install_test := SetupInstall.cpp ShellGate.cpp
