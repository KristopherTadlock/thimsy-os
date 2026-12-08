# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# EQ's platform test (CU-EQ-8), included by ../platform.mk: the EQ keys' settings rows
# (settings.d/eq.inc), gated by Cap::SpeakerEq.
PLAT_TESTS += settings_eq_test
PLAT_SRCS_settings_eq_test := Settings.cpp Capabilities.cpp
