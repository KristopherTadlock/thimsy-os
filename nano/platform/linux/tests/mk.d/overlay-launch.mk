# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# Parity item 4's platform test: Linux OverlayLaunch against a fake stage.sock, a fake GamePause and a
# fake Linux launcher installed as the platform's (NanoPlatform.cpp). OverlayLaunch.cpp reaches the
# launcher through Launcher.cpp's switchFromHandshake, and the start watch's drawn key through
# LaunchWatch.cpp. Launcher.cpp needs what launcher_test links with it (ShellGate.cpp holds the
# __wrap_system, __wrap_popen and __wrap_execve that PLAT_WRAP_LDFLAGS asks of every test; the nano/
# files of launch-nano.mk), and now GamePause.cpp too: its switch's failed start sends the stage
# `close` with gamepause::sendStageVerb.
PLAT_TESTS += overlay_launch_test
PLAT_SRCS_overlay_launch_test := OverlayLaunch.cpp LaunchWatch.cpp Launcher.cpp GamePause.cpp Emulators.cpp \
	ControlKeys.cpp ShellGate.cpp
PLAT_NANO_SRCS_overlay_launch_test := NanoPlatform.cpp NanoLaunchCommit.cpp NanoProvisionFile.cpp NanoEmuDefs.cpp \
	NanoJson.cpp NanoLaunch.cpp NanoPkgList.cpp
# Every other test that links Launcher.cpp (launch-nano.mk) links GamePause.cpp with it;
# linuxplatform_test already does (platform.mk).
PLAT_SRCS_launcher_test += GamePause.cpp
PLAT_SRCS_emulators_test += GamePause.cpp
