# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# NET-WIFI's platform tests (CU-NET-WIFI), included by ../platform.mk: network_test (platform.mk's)
# gains the wizard's settings (the file, the id_str, the action script's APPLY) and the Internet
# Connection Test's probe against a loopback HTTP server; the WifiConfig seam's Linux file is linked
# in so it is compiled with them (no test calls it: it works on the device's paths).
PLAT_SRCS_network_test += WifiConfig.cpp
