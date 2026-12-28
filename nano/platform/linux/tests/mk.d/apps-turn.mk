# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# The turn programs are given on a sideways panel (CU-APPS-TURN-1), included by ../platform.mk:
#   panelturn_test  PanelTurn.h on the plane hook's fixture (panel_rotation.txt), all four corners through
#                   each way a program turns by THIMSY_PANEL_ROTATION, and the ARC-D's touchscreen
PLAT_TESTS += panelturn_test
PLAT_SRCS_panelturn_test :=
$(PLAT_O)/test/panelturn_test: PLAT_CPPFLAGS += \
	-DPANELTURN_FIXTURE='"$(PLAT_NANO_DIR)/../linux/src/libthimsy-plane/tests/fixtures/panel_rotation.txt"'
# launcher_test reads the image's own ScummVM definition (CU-APPS-TURN-5).
$(PLAT_O)/test/launcher_test: PLAT_CPPFLAGS += -DTHIMSY_EMULATORS_DIR='"$(PLAT_NANO_DIR)/../mods/emulators"'
