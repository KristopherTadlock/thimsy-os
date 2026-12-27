# SPDX-License-Identifier: Apache-2.0 OR MIT
# Copyright (C) 2026 The Thimsy OS Project
#
# thimsy-shaderc (docs/linux/slang-global-shaders.md 4.1): the Linux build, through Buildroot's
# thimsy-shaderc package (linux/package/thimsy-shaderc), and the host build of its tests. Android's
# is an AOSP cc_binary in phase SA1, from the same files. Written, not configured (OA-36).
#
# Targets:
#   shaderc_front    static   the front end: presets, the text pass, the target, the semantics and the
#                             legacy .glsl path; no glslang (the pure tests link only this)
#   shaderc_core     static   glslang and SPIRV-Cross, the LUTs, the cache and the compile
#   thimsy-shaderc   exe      main.cpp, installed as /usr/bin/thimsy-shaderc
#   tests (THIMSY_SHADERC_BUILD_TESTS): shaderc_front_tests (12.1, 12.6, the semantics),
#     shade_bundle_tests (12.3 and 12.7, with ShadeBundle.h compiled as C11 too), shaderc_tool_tests (the tool
#     end to end, needs glslang), shaderc_corpus_tests (12.2, needs THIMSY_SHADERC_CORPUS at run time),
#     and with THIMSY_SHADERC_FUZZ and Clang, shade_bundle_fuzzer (12.3)
#
# Options:
#   THIMSY_SHADERC_BUILD_TOOL    the tool and shaderc_core (ON; needs glslang and SPIRV-Cross)
#   THIMSY_SHADERC_BUILD_TESTS   the tests and CTest (OFF)
#   THIMSY_SHADERC_FUZZ          the libFuzzer target (OFF; Clang)
#   THIMSY_GLSLANG_VERSION, THIMSY_SPIRV_CROSS_VERSION   the pinned versions, for the manifest's
#                                compiler line and the cache key (the Buildroot recipe passes them)
#   THIMSY_SHADERC_GTEST_DIR     a folder with gtest/gtest.h when GoogleTest is not installed
#                                (default: libthimsy's stand-in beside nano/)
cmake_minimum_required(VERSION 3.16)
project(thimsy-shaderc LANGUAGES C CXX)

option(THIMSY_SHADERC_BUILD_TOOL "Build thimsy-shaderc (needs glslang and SPIRV-Cross)" ON)
option(THIMSY_SHADERC_BUILD_TESTS "Build the tests and register them with CTest" OFF)
option(THIMSY_SHADERC_FUZZ "Build the libFuzzer target (Clang)" OFF)
set(THIMSY_GLSLANG_VERSION "unknown" CACHE STRING "glslang's pinned version")
set(THIMSY_SPIRV_CROSS_VERSION "unknown" CACHE STRING "SPIRV-Cross's pinned version")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(SHADERC_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
get_filename_component(NANO_DIR "${SHADERC_DIR}/.." ABSOLUTE)
set(SHADERC_TEST_DIR "${NANO_DIR}/test/unit/shaderc")
set(SHADERC_WARN -Wall -Wextra -Wshadow)

# ---- the front end (no glslang) ------------------------------------------------------------------
add_library(shaderc_front STATIC
    SourceFs.cpp Preset.cpp Preprocess.cpp Frontend.cpp Semantics.cpp Legacy.cpp)
# Includes are nano-relative ("shade/ShadeBundle.h", "shaderc/Frontend.h"), as Nano's own are.
target_include_directories(shaderc_front PUBLIC "${SHADERC_DIR}" "${NANO_DIR}")
target_compile_options(shaderc_front PRIVATE ${SHADERC_WARN})
# realpath, st_mtim, mkdtemp: POSIX 2008, which g++ and clang++ expose by default (_GNU_SOURCE on
# glibc; bionic always).

# ---- the tool -----------------------------------------------------------------------------------
if(THIMSY_SHADERC_BUILD_TOOL)
    # glslang (12 and later) and SPIRV-Cross install CMake package files; the Buildroot recipes
    # build both static, with exceptions (linux/package/glslang, linux/package/spirv-cross).
    find_package(glslang CONFIG REQUIRED)
    find_package(spirv_cross_core CONFIG REQUIRED)
    find_package(spirv_cross_glsl CONFIG REQUIRED)

    add_library(shaderc_core STATIC BackendSlang.cpp Image.cpp Cache.cpp Compiler.cpp)
    # Image.cpp includes nano/stb_image.h (through shaderc_front's ${NANO_DIR}).
    target_compile_options(shaderc_core PRIVATE ${SHADERC_WARN})
    target_compile_definitions(shaderc_core PRIVATE
        "THIMSY_GLSLANG_VERSION=\"${THIMSY_GLSLANG_VERSION}\""
        "THIMSY_SPIRV_CROSS_VERSION=\"${THIMSY_SPIRV_CROSS_VERSION}\"")
    target_link_libraries(shaderc_core PUBLIC
        shaderc_front
        glslang::glslang glslang::SPIRV glslang::glslang-default-resource-limits
        spirv-cross-glsl spirv-cross-core)

    # PlatformLinux.cpp: what differs from Android (Platform.h); Android compiles PlatformAndroid.cpp.
    add_executable(thimsy-shaderc main.cpp PlatformLinux.cpp)
    target_compile_options(thimsy-shaderc PRIVATE ${SHADERC_WARN})
    target_compile_definitions(thimsy-shaderc PRIVATE
        "THIMSY_GLSLANG_VERSION=\"${THIMSY_GLSLANG_VERSION}\""
        "THIMSY_SPIRV_CROSS_VERSION=\"${THIMSY_SPIRV_CROSS_VERSION}\"")
    target_link_libraries(thimsy-shaderc PRIVATE shaderc_core)
    install(TARGETS thimsy-shaderc RUNTIME DESTINATION bin)

    # The compiler line as a file, <prefix>/share/thimsy/shaderc/compiler: what `thimsy-shaderc
    # --version` prints and a manifest's `compiler` item holds (Compiler.cpp's compilerLine(), from
    # the same three values). Nano's launch policy cannot run the compiler to ask, and reads this to
    # tell a cached bundle an earlier shaderc, glslang or SPIRV-Cross made (nano/shade/ShadeCompile.h's
    # lookup; nano/platform/linux/ShaderCompile.cpp reads the file).
    file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/Version.h" SHADERC_VERSION_LINE
        REGEX "^#define THIMSY_SHADERC_VERSION \"[^\"]+\"$")
    string(REGEX REPLACE "^#define THIMSY_SHADERC_VERSION \"([^\"]+)\"$" "\\1" SHADERC_VERSION "${SHADERC_VERSION_LINE}")
    if(SHADERC_VERSION STREQUAL "" OR SHADERC_VERSION MATCHES "[ ;]")
        message(FATAL_ERROR "thimsy-shaderc: Version.h's THIMSY_SHADERC_VERSION line was not found")
    endif()
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/compiler"
        "thimsy-shaderc ${SHADERC_VERSION} glslang=${THIMSY_GLSLANG_VERSION} spirv-cross=${THIMSY_SPIRV_CROSS_VERSION}\n")
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/compiler" DESTINATION share/thimsy/shaderc)
endif()

# ---- the tests (slang-global-shaders.md 12.1 to 12.3, 12.6 and 12.7) ------------------------------
if(THIMSY_SHADERC_BUILD_TESTS)
    enable_testing()
    find_package(GTest QUIET)
    set(SHADERC_GTEST "")
    if(TARGET GTest::gtest_main)
        set(SHADERC_GTEST GTest::gtest_main)
    else()
        set(THIMSY_SHADERC_GTEST_DIR "${NANO_DIR}/../libthimsy/testing" CACHE PATH "gtest/gtest.h's folder")
        add_library(shaderc_gtest INTERFACE)
        target_include_directories(shaderc_gtest SYSTEM INTERFACE "${THIMSY_SHADERC_GTEST_DIR}")
        set(SHADERC_GTEST shaderc_gtest)
    endif()
    set(SHADERC_TEST_FLAGS -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer
        -fno-sanitize-recover=undefined)
    set(SHADERC_TEST_ENV
        "THIMSY_SHADE_BUILTIN=${NANO_DIR}/../linux/src/thimsy-shaders/builtin"
        "ASAN_OPTIONS=detect_leaks=1" "UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1")

    function(shaderc_test name)
        cmake_parse_arguments(T "" "" "SOURCES;LIBS" ${ARGN})
        add_executable(${name} ${T_SOURCES})
        target_include_directories(${name} PRIVATE "${SHADERC_TEST_DIR}" "${NANO_DIR}" "${SHADERC_DIR}")
        target_compile_options(${name} PRIVATE ${SHADERC_TEST_FLAGS})
        target_link_options(${name} PRIVATE -fsanitize=address,undefined)
        target_compile_definitions(${name} PRIVATE "THIMSY_SHADERC_TEST_DIR=\"${SHADERC_TEST_DIR}\"")
        target_link_libraries(${name} PRIVATE ${T_LIBS} ${SHADERC_GTEST})
        add_test(NAME ${name} COMMAND ${name})
        set_tests_properties(${name} PROPERTIES ENVIRONMENT "${SHADERC_TEST_ENV}")
    endfunction()

    add_library(shade_bundle_c11 STATIC "${SHADERC_TEST_DIR}/ShadeBundle_c11.c")
    target_include_directories(shade_bundle_c11 PRIVATE "${NANO_DIR}")
    target_compile_options(shade_bundle_c11 PRIVATE -Wall -Wextra -Werror -Wshadow -Wstrict-prototypes)
    shaderc_test(shade_bundle_tests
        SOURCES "${SHADERC_TEST_DIR}/ShadeBundle_test.cpp" "${SHADERC_TEST_DIR}/ShaderOverride_test.cpp"
                "${SHADERC_TEST_DIR}/ShaderCache_test.cpp" Cache.cpp
                "${SHADERC_TEST_DIR}/shade_bundle_fuzzer.cpp"
        LIBS shade_bundle_c11)
    shaderc_test(shaderc_front_tests
        SOURCES "${SHADERC_TEST_DIR}/ShadercPragma_test.cpp" "${SHADERC_TEST_DIR}/ShadercTarget_test.cpp"
                "${SHADERC_TEST_DIR}/ShadercSemantics_test.cpp"
        LIBS shaderc_front)
    if(THIMSY_SHADERC_BUILD_TOOL)
        shaderc_test(shaderc_tool_tests SOURCES "${SHADERC_TEST_DIR}/ShadercTool_test.cpp" LIBS shaderc_core)
        shaderc_test(shaderc_corpus_tests SOURCES "${SHADERC_TEST_DIR}/ShadercCorpus_test.cpp" LIBS shaderc_core)
    endif()
    if(THIMSY_SHADERC_FUZZ)
        add_executable(shade_bundle_fuzzer "${SHADERC_TEST_DIR}/shade_bundle_fuzzer.cpp")
        target_include_directories(shade_bundle_fuzzer PRIVATE "${NANO_DIR}")
        target_compile_options(shade_bundle_fuzzer PRIVATE -fsanitize=fuzzer,address,undefined)
        target_link_options(shade_bundle_fuzzer PRIVATE -fsanitize=fuzzer,address,undefined)
    endif()
endif()
