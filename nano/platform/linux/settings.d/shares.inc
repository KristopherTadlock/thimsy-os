// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// SHARES' settings (CU-SHARES): rows of Settings.cpp's fragment table (README.md).

// System Settings > Network Shares (N-1): every key of a share slot, persist.gammaos.share.<n>.*
// (name, type, host, port, path, user, pass, domain, tls, insecure, ro, enabled), kept in the
// property store under their own names. NanoShareConfig.cpp reads and writes them; thimsy-session's
// Shares module watches them and mounts the enabled slots. Supported where the image mounts shares
// (Cap::NetworkShares: the marker network-shares, which the rk3566 family's root installs with the
// kernel's SMB and NFS clients).
THIMSY_SETTING_IF(NetworkShares, PropPrefix, "persist.gammaos.share.", "", AsIs)
