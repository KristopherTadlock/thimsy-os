# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# W40-D2's platform test (CU-W40-D2-2), included by ../platform.mk: the HotkeyPaths seam's Linux
# folders (HotkeyPaths.cpp; the safe-mode rule from NanoEmuDefs.cpp, which reads JSON with
# NanoJson.cpp).
PLAT_TESTS += hotkeypaths_test
PLAT_SRCS_hotkeypaths_test := HotkeyPaths.cpp
PLAT_NANO_SRCS_hotkeypaths_test := NanoEmuDefs.cpp NanoJson.cpp
