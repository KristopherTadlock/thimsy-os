# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# Parity item 4's platform test: Linux OverlayLaunch against a fake stage.sock, a fake GamePause and a
# fake Linux launcher installed as the platform's (NanoPlatform.cpp). OverlayLaunch.cpp reaches the
# launcher through Launcher.cpp's switchFromHandshake, and the start watch's drawn key through
# LaunchWatch.cpp. Launcher.cpp needs what launcher_test links with it (ShellGate.cpp holds the
# __wrap_system, __wrap_popen and __wrap_execve that PLAT_WRAP_LDFLAGS asks of every test; the nano/
# files of launch-nano.mk), GamePause.cpp (the switch's `close keep` and `status` go through
# gamepause::requestStageVerb, a failed start's `close` through sendStageVerb) and SysSeams.cpp (the
# switch's "next" waits for the session's answer with sysseams::requestAndWait).
PLAT_TESTS += overlay_launch_test
PLAT_SRCS_overlay_launch_test := OverlayLaunch.cpp LaunchWatch.cpp Launcher.cpp GamePause.cpp Emulators.cpp \
	ControlKeys.cpp ShellGate.cpp SysSeams.cpp
PLAT_NANO_SRCS_overlay_launch_test := NanoPlatform.cpp NanoLaunchCommit.cpp NanoProvisionFile.cpp NanoEmuDefs.cpp \
	NanoJson.cpp NanoLaunch.cpp NanoPkgList.cpp
# Every other test that links Launcher.cpp (launch-nano.mk) links GamePause.cpp and SysSeams.cpp
# with it; linuxplatform_test already does (platform.mk, net-wifi.mk).
PLAT_SRCS_launcher_test += GamePause.cpp SysSeams.cpp
PLAT_SRCS_emulators_test += GamePause.cpp SysSeams.cpp
