# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# RESCUE's platform test (CU-W40-D13-1), included by ../platform.mk: thimsy-rescue's Linux side
# (rescue/RescueLinux.cpp: launch.json, the properties, the stage's and the session's verbs;
# rescue/RescueSocket.cpp: rescue.sock against a fake hook with memfd buffers) and the shared core
# (NanoRescueCore.cpp, NanoCpuRaster.cpp) run over it, its keys read through the real input policy
# (InputPolicy.cpp) from a stand-in for padd's tap. rescue/rescue_main.cpp, the program's loop, is
# built by CMake's thimsy-rescue target only.
PLAT_TESTS += rescue_test
PLAT_SRCS_rescue_test := rescue/RescueLinux.cpp rescue/RescueSocket.cpp GamePause.cpp ControlKeys.cpp InputPolicy.cpp
PLAT_NANO_SRCS_rescue_test := NanoRescueCore.cpp NanoCpuRaster.cpp NanoTextWrap.cpp NanoJson.cpp
