# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# DUAL-1b2's platform test (CU-DUAL-9), included by ../platform.mk: Dual Screen's second screen at the
# home (display/SecondScreen.h) over libthimsy's fake card: its plan, its matrices and its flips. The
# seam's GPU side (SecondScreenSeam.cpp: buffers, the copy, the EGL surface) needs EGL and GLES and is
# not built here (G10 checks it).
PLAT_TESTS += secondscreen_test
PLAT_SRCS_secondscreen_test := display/SecondScreen.cpp display/Display.cpp display/PanelOrientation.cpp Dock.cpp
