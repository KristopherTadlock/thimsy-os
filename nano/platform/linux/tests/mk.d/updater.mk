# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# UPDATER's platform test (CU-UPDATER), included by ../platform.mk: Linux's Updater on a scratch
# folder (updater_test.cpp): the browser's folders, the update file's manifest, the confirm's
# manifest.json, the stage's keys and the reasons.
PLAT_TESTS += updater_test
PLAT_SRCS_updater_test := Updater.cpp
PLAT_NANO_SRCS_updater_test := NanoI18n.cpp NanoJson.cpp
