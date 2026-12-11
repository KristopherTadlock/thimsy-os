# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# PADD-ACTIONS' platform test (W40-D5c, CU-W40-D5-10), included by ../platform.mk: thimsy-pad-shell's
# run() over the shell gate, with the gate's --wrap set (platform.mk's PLAT_WRAP_LDFLAGS) and its
# routes replaced by the test.
PLAT_TESTS += padshell_test
PLAT_SRCS_padshell_test := padshell/PadShell.cpp ShellGate.cpp
