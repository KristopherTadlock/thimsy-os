// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// thimsy-shaderc's version, which is part of every cache key (4.9): raise it whenever what shaderc
// writes for the same inputs changes, so no cached bundle outlives the code that made it. The
// versions of the glslang and SPIRV-Cross it was built with come from the build (CMakeLists.txt
// passes the Buildroot package versions) and go into the manifest's compiler line and the key.
#ifndef THIMSY_SHADERC_VERSION_H
#define THIMSY_SHADERC_VERSION_H

#define THIMSY_SHADERC_VERSION "1.0.0"

#ifndef THIMSY_GLSLANG_VERSION
#define THIMSY_GLSLANG_VERSION "unknown"
#endif
#ifndef THIMSY_SPIRV_CROSS_VERSION
#define THIMSY_SPIRV_CROSS_VERSION "unknown"
#endif

#endif  // THIMSY_SHADERC_VERSION_H
