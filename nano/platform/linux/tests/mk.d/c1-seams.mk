# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# CU-W40-C1-6's platform test, included by ../platform.mk: Linux's StorageNames seam.
PLAT_TESTS += storage_names_test
PLAT_SRCS_storage_names_test := StorageNames.cpp
# NanoLaunch.cpp respells through nanoseam::storage::names() (CU-W40-C1-6), so every platform
# target that links it (launch-nano.mk) also links the seam's Linux definition.
PLAT_SRCS_launcher_test += StorageNames.cpp
PLAT_SRCS_emulators_test += StorageNames.cpp
PLAT_SRCS_linuxplatform_test += StorageNames.cpp
