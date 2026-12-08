# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# SYNCTHING's platform test (CU-SYNCTHING), included by ../platform.mk: Linux's folder rules
# (SyncthingPathsRules.h, header-only) and the seam's Linux file (SyncthingPaths.cpp), whose default
# folder root asks nanoplat::get()'s Volumes (Volumes.cpp, which sends its requests through
# ControlKeys.cpp; NanoPlatform.cpp has install() and get()).
PLAT_TESTS += syncthing_paths_test
PLAT_SRCS_syncthing_paths_test := SyncthingPaths.cpp Volumes.cpp ControlKeys.cpp
PLAT_NANO_SRCS_syncthing_paths_test := NanoPlatform.cpp
