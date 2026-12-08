# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# SESSION-SYS's platform tests (CU-SESSION-SYS), included by ../platform.mk: the settings fragment
# settings.d/session-sys.inc (Fan Speed, Virtual Memory, the safe-mode key) behind its capabilities.
PLAT_TESTS += settings_session_sys_test
PLAT_SRCS_settings_session_sys_test := Settings.cpp Capabilities.cpp
