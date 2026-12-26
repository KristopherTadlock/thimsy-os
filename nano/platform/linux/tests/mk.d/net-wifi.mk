# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# NET-WIFI's platform tests (CU-NET-WIFI), included by ../platform.mk: network_test (platform.mk's)
# gains the wizard's settings (the file, the id_str, the action script's APPLY) and the Internet
# Connection Test's probe against a loopback HTTP server; the WifiConfig seam's Linux file is linked
# in so it is compiled with them (no test calls it: it works on the device's paths).
PLAT_SRCS_network_test += WifiConfig.cpp
# The WiredNet seam: Internet Connection Settings offers Wired Connection (CU-FIRST-BOOT-11).
PLAT_SRCS_network_test += WiredNet.cpp
# W40-D14b: LinuxPlatform.cpp hands Network sysseams::asker() (wifi:apply, bt:on|off).
PLAT_SRCS_network_test += SysSeams.cpp ControlKeys.cpp
PLAT_SRCS_linuxplatform_test += SysSeams.cpp
