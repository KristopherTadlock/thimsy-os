# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# thimsy-eq for the image build (Buildroot's cmake-package). Written, not run here: the host has no
# CMake; the host build and its tests are the Makefile (make check).
#
# Installs alsa-lib's plugin libasound_module_pcm_thimsyeq.so into <libdir>/alsa-lib, where alsa-lib
# looks for "type thimsyeq" (its ALSA_PLUGIN_DIR; libthimsy-audioroute and alsa-plugins install
# there too). The marker /usr/share/thimsy/features/speaker-eq, which shows the EQ rows
# (Cap::SpeakerEq), is the recipe's (linux/package/thimsy-eq).
#
# nano/GammaEqDsp.h comes from THIMSY_NANO_DIR (the recipe unpacks it from the nano tarball into
# nano-shared/), else the repository's ../../../nano when this is a checkout. libthimsy as in
# thimsy-session's CMakeLists.txt: a parent's thimsy::thimsy, THIMSY_LIBTHIMSY_SOURCE_DIR, the
# installed package (Buildroot's staging), or the repository's ../../../libthimsy.
cmake_minimum_required(VERSION 3.16)
project(thimsy-eq VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(THIMSY_BUILD_TESTS "Build thimsy-eq's tests (CTest)" OFF)
set(THIMSY_LIBTHIMSY_SOURCE_DIR "" CACHE PATH "libthimsy's source tree (empty: the installed package)")
set(THIMSY_NANO_DIR "" CACHE PATH "The folder holding nano/GammaEqDsp.h (empty: the repository's nano/)")

find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(ALSA REQUIRED IMPORTED_TARGET alsa)

if(NOT TARGET thimsy::thimsy)
    if(THIMSY_LIBTHIMSY_SOURCE_DIR)
        add_subdirectory("${THIMSY_LIBTHIMSY_SOURCE_DIR}" libthimsy EXCLUDE_FROM_ALL)
    else()
        find_package(thimsy CONFIG QUIET)
        if(NOT thimsy_FOUND)
            if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../../libthimsy/CMakeLists.txt")
                add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../../libthimsy" libthimsy EXCLUDE_FROM_ALL)
            else()
                message(FATAL_ERROR "thimsy-eq: libthimsy not found: install it (find_package(thimsy)) "
                                    "or set THIMSY_LIBTHIMSY_SOURCE_DIR")
            endif()
        endif()
    endif()
endif()

if(THIMSY_NANO_DIR)
    set(_nano_dir "${THIMSY_NANO_DIR}")
else()
    set(_nano_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../../nano")
endif()
if(NOT EXISTS "${_nano_dir}/GammaEqDsp.h")
    message(FATAL_ERROR "thimsy-eq: GammaEqDsp.h not found in ${_nano_dir} (set THIMSY_NANO_DIR)")
endif()

# The cores, also linked into the tests. Position independent: they go into a shared plugin.
# -ffp-contract=off: no fused multiply-adds, so the samples match the golden vectors
# (tests/gen_golden.py). PIC: alsa-lib's plugin symbol macros want it (alsa/global.h).
add_library(thimsy_eq_core STATIC
    src/EqProps.cpp
    src/EqGate.cpp
    src/EqChain.cpp
    src/EqWatch.cpp
)
target_include_directories(thimsy_eq_core PUBLIC src compat "${_nano_dir}")
target_compile_options(thimsy_eq_core PUBLIC -ffp-contract=off PRIVATE -Wall -Wextra -Werror)
target_compile_definitions(thimsy_eq_core PUBLIC PIC)
target_link_libraries(thimsy_eq_core PUBLIC thimsy::thimsy Threads::Threads)
set_target_properties(thimsy_eq_core PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_VISIBILITY_PRESET hidden)

add_library(asound_module_pcm_thimsyeq MODULE src/pcm_thimsyeq.cpp)
set_target_properties(asound_module_pcm_thimsyeq PROPERTIES
    PREFIX "lib"
    OUTPUT_NAME "asound_module_pcm_thimsyeq"
    CXX_VISIBILITY_PRESET hidden)
target_compile_options(asound_module_pcm_thimsyeq PRIVATE -Wall -Wextra -Werror)
target_link_libraries(asound_module_pcm_thimsyeq PRIVATE thimsy_eq_core PkgConfig::ALSA)
# -z nodelete: alsa-lib may unload a plugin once its last PCM closes (src/EqWatch.h).
# --exclude-libs: libthimsy's static library keeps its symbols to itself, so a program that links
# its own libthimsy (Nano) never interposes on the plugin's copy.
target_link_options(asound_module_pcm_thimsyeq PRIVATE -Wl,-z,defs -Wl,-z,nodelete -Wl,--exclude-libs,ALL)

include(GNUInstallDirs)
install(TARGETS asound_module_pcm_thimsyeq LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}/alsa-lib)

if(THIMSY_BUILD_TESTS)
    enable_testing()
    add_executable(eq_test tests/eq_test.cpp)
    target_compile_definitions(eq_test PRIVATE
        THIMSY_EQ_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/gammaeq-48k.txt")
    target_compile_options(eq_test PRIVATE -Wall -Wextra -Werror)
    target_link_libraries(eq_test PRIVATE thimsy_eq_core thimsy::gtest_standin)
    add_test(NAME eq_test COMMAND eq_test)

    add_executable(extplug_test tests/extplug_test.cpp)
    target_compile_options(extplug_test PRIVATE -Wall -Wextra -Werror)
    target_link_libraries(extplug_test PRIVATE thimsy_eq_core thimsy::gtest_standin PkgConfig::ALSA)
    add_test(NAME extplug_test COMMAND extplug_test)
    set_tests_properties(extplug_test PROPERTIES
        ENVIRONMENT "THIMSY_EQ_PLUGIN=$<TARGET_FILE:asound_module_pcm_thimsyeq>")
endif()
