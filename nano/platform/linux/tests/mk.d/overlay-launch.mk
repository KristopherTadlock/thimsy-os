# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# Parity item 4's platform test: Linux OverlayLaunch against a fake stage.sock. It links Launcher.cpp
# (switchFromHandshake) and GamePause.cpp (stagePath/sendStageVerb).
PLAT_TESTS += overlay_launch_test
PLAT_SRCS_overlay_launch_test := OverlayLaunch.cpp Launcher.cpp GamePause.cpp Emulators.cpp ControlKeys.cpp
PLAT_NANO_SRCS_overlay_launch_test += NanoEmuDefs.cpp NanoJson.cpp NanoLaunch.cpp NanoPkgList.cpp
