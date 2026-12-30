# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# The boot screen's platform tests, included by ../platform.mk: the picture's pack (its writer and its
# reader), thimsy-splash's decisions, and the picture in Nano's first buffer. The menu_shown key and the
# boot status are display_test's.
PLAT_TESTS += bootpack_test splash_test bootpicture_test
PLAT_SRCS_bootpack_test := splash/NanoBootPack.cpp splash/StartScreen.cpp
PLAT_SRCS_splash_test := splash/SplashCore.cpp splash/NanoBootPack.cpp
PLAT_NANO_SRCS_splash_test := NanoJson.cpp
PLAT_SRCS_bootpicture_test := display/BootPicture.cpp display/Display.cpp display/PanelOrientation.cpp Dock.cpp \
                                splash/NanoBootPack.cpp
