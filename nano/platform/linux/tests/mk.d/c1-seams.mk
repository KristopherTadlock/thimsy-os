# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# CU-W40-C1-6's platform test, included by ../platform.mk: Linux's StorageNames seam.
PLAT_TESTS += storage_names_test
PLAT_SRCS_storage_names_test := StorageNames.cpp
# The targets that link NanoLaunch.cpp or NanoRomSeed.cpp get StorageNames.cpp from ../platform.mk,
# which derives them after every fragment (PLAT_STORAGE_NAMES_USERS).
