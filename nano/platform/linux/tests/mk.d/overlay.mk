# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# OVERLAY-NANO's platform test (CU-OVERLAY-NANO), included by ../platform.mk: nano --overlay's plane
# (display/DisplayOverlayPlane.cpp: overlay.sock's lines, the buffers, the mirrors, the link thread
# against a fake hook on a real socket, with a fake Gpu; Follow Screen over the game's samples,
# display/OverlayRgbFollow.cpp, W40-D12b) and the Linux overlay layer over it
# (OverlayLayer.cpp). No EGL library: the test defines eglSwapBuffers, and the plane's EGL code
# (display/OverlayPlaneEgl.cpp) is not linked; the EGL headers are needed (libegl-dev). The predicted
# size uses Display.cpp's pickOutputMode.
PLAT_TESTS += overlay_plane_test
PLAT_SRCS_overlay_plane_test := display/DisplayOverlayPlane.cpp display/Display.cpp display/PanelOrientation.cpp Dock.cpp \
	display/OverlayRgbFollow.cpp GamePause.cpp OverlayLayer.cpp
PLAT_NANO_SRCS_overlay_plane_test := NanoPlatform.cpp
# GamePause.cpp's live turn (parity item 20) reads launch.json with NanoJson.cpp.
PLAT_NANO_SRCS_overlay_plane_test += NanoJson.cpp
# OVERLAY-SEAM's overlaylayer_test links OverlayLayer.cpp, which now reaches the plane (never enabled
# there, so it still finds no layer).
PLAT_SRCS_overlaylayer_test += display/DisplayOverlayPlane.cpp display/Display.cpp display/PanelOrientation.cpp Dock.cpp \
	display/OverlayRgbFollow.cpp
