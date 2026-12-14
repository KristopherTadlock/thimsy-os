# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# RGB-FOLLOW's platform test (W40-D12, CU-W40-D12), included by ../platform.mk: Follow Screen's
# sampler at the home (NanoMenuRgbFollow.cpp with the shared NanoRgbFollow.h) and the Linux seam,
# over a stand-in for Nano's presented ring.
PLAT_TESTS += rgb_follow_test
PLAT_SRCS_rgb_follow_test := RgbFollow.cpp
PLAT_NANO_SRCS_rgb_follow_test := NanoMenuRgbFollow.cpp
# <android/hardware_buffer.h> (NanoMenuDrm.h's and the sampler's) from the layer-2 stubs, as the image
# build gives it; target-specific, so only this test's objects see them.
$(PLAT_O)/test/rgb_follow_test: PLAT_CPPFLAGS += -I$(PLAT_NANO_DIR)/compat/stubs/include
