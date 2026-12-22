# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# SHADER-CUSTOM's platform test (W40-D6c, CU-W40-D6-3), included by ../platform.mk: the session's
# spawner (ShaderCompile.cpp, ShaderCompileIo.h), the files and keys (nano/shade/ShadeFileIo.h) and the
# shared driver over them. ShaderCompile.cpp's seam functions name nanoplat::get() (NanoPlatform.cpp)
# and controlkeys::sessionRequest (ControlKeys.cpp); the test injects the request and the clock.
PLAT_TESTS += shader_compile_test
PLAT_SRCS_shader_compile_test := ShaderCompile.cpp ControlKeys.cpp
PLAT_NANO_SRCS_shader_compile_test := NanoPlatform.cpp
