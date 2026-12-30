# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# PROGRAMS' platform test (CU-PROGRAMS, linux/docs/programs.md 7), included by ../platform.mk: the list of the
# programs on the games drive and the session's look at it (Programs.cpp), and Settings > Programs' seam
# (ProgramsMenu.cpp), which reads the emulator definitions (Emulators.cpp, with what launch-nano.mk names) and an
# update file's manifest (Updater.cpp).
PLAT_TESTS += programs_test
PLAT_SRCS_programs_test := ProgramsMenu.cpp Programs.cpp Updater.cpp Emulators.cpp Launcher.cpp ControlKeys.cpp \
    ShellGate.cpp GamePause.cpp SysSeams.cpp
PLAT_NANO_SRCS_programs_test := NanoPlatform.cpp NanoLaunchCommit.cpp NanoProvisionFile.cpp NanoOwnedFiles.cpp NanoEmuDefs.cpp \
    NanoJson.cpp NanoLaunch.cpp NanoPkgList.cpp NanoI18n.cpp
