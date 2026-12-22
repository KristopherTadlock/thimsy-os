# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# OVERLAY-SEAM's platform test (CU-OVERLAY-SEAM), included by ../platform.mk: the Linux overlay layer
# before OVERLAY-NANO (overlaylayer_test.cpp). It links the game pause (the gate's hand-over) and
# nano/NanoPlatform.cpp (nanoplat's get); the test defines its own eglSwapBuffers, so libEGL is not
# linked (its headers are needed: libegl-dev, nano/test/host/DEPS.md).
PLAT_TESTS += overlaylayer_test
PLAT_SRCS_overlaylayer_test := OverlayLayer.cpp GamePause.cpp
PLAT_NANO_SRCS_overlaylayer_test := NanoPlatform.cpp
# GamePause.cpp's live turn (parity item 20) reads launch.json with NanoJson.cpp.
PLAT_NANO_SRCS_overlaylayer_test += NanoJson.cpp
