# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# ESDE-STORE's platform tests (CU-ESDE-STORE), included by ../platform.mk. The default store (G1) and
# a card's aliases (G2) are tested in volumes_test.cpp, which already links Volumes.cpp; the alias
# rules are header-only (StorePathsCard.h) and read the cards in linux/tests/fixtures/card. The
# seam's Linux file itself (StorePaths.cpp: nanoplat::get() and the store's key) is linked into
# linuxplatform_test, which has NanoPlatform.cpp.
PLAT_SRCS_linuxplatform_test += StorePaths.cpp
