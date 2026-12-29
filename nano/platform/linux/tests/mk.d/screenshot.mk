# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# Parity-09's platform test, included by ../platform.mk: the Screenshot tile's writer
# (Screenshot.cpp, libpng through compat.mk's link line where png.h is present).
PLAT_TESTS += screenshot_test
PLAT_SRCS_screenshot_test := Screenshot.cpp
# Where the card is (nanoplat's get).
PLAT_NANO_SRCS_screenshot_test := NanoPlatform.cpp
# The overlay plane links the writer for its default shot sink; the Control Center seam reaches
# the plane's requestShot, which its test stands in for.
PLAT_SRCS_overlay_plane_test += Screenshot.cpp
PLAT_SRCS_overlaylayer_test += Screenshot.cpp
