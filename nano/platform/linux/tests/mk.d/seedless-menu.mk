# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# Parity item 21's platform test, included by ../platform.mk: the Linux GameMenu seam over the input
# policy's tap connection (the lease given back, then "action menu", in that order).
PLAT_TESTS += gamemenu_test
PLAT_SRCS_gamemenu_test := GameMenu.cpp InputPolicy.cpp MenuFeed.cpp
