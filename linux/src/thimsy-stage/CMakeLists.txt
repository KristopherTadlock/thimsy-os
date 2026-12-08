# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# thimsy-stage for the image build (Buildroot's cmake-package). Written, not run here: the host has
# no CMake; the host build and its tests are the Makefile (make check).
#
# libthimsy comes from, in order: a thimsy::thimsy target a parent project defines; the source tree
# at THIMSY_LIBTHIMSY_SOURCE_DIR when it is set; the installed package (find_package(thimsy)); the
# repository's ../../../libthimsy when this is a checkout.
#
# RetroArch's pause rule is Nano's MIT header NanoRetroArchCmd.h (docs/linux/overlay.md section 6),
# used by include path only (I5): THIMSY_NANO_DIR, by default the repository's ../../../nano;
# Buildroot's recipe unpacks that one header from the nano tarball and points THIMSY_NANO_DIR there.
#
# Installs the binary as /usr/bin/thimsy-stage, the path thimsy-session starts.
cmake_minimum_required(VERSION 3.16)
project(thimsy-stage VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(THIMSY_BUILD_TESTS "Build thimsy-stage's unit tests (CTest)" OFF)
set(THIMSY_LIBTHIMSY_SOURCE_DIR "" CACHE PATH "libthimsy's source tree (empty: the installed package)")
set(THIMSY_NANO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../nano" CACHE PATH
    "the folder holding Nano's NanoRetroArchCmd.h (MIT)")
if(NOT EXISTS "${THIMSY_NANO_DIR}/NanoRetroArchCmd.h")
    message(FATAL_ERROR "thimsy-stage: ${THIMSY_NANO_DIR}/NanoRetroArchCmd.h not found: set THIMSY_NANO_DIR")
endif()

find_package(Threads REQUIRED)

if(NOT TARGET thimsy::thimsy)
    if(THIMSY_LIBTHIMSY_SOURCE_DIR)
        add_subdirectory("${THIMSY_LIBTHIMSY_SOURCE_DIR}" libthimsy EXCLUDE_FROM_ALL)
    else()
        find_package(thimsy CONFIG QUIET)
        if(NOT thimsy_FOUND)
            if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../../libthimsy/CMakeLists.txt")
                add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../../libthimsy" libthimsy EXCLUDE_FROM_ALL)
            else()
                message(FATAL_ERROR "thimsy-stage: libthimsy not found: install it (find_package(thimsy)) "
                                    "or set THIMSY_LIBTHIMSY_SOURCE_DIR")
            endif()
        endif()
    endif()
endif()
set(_thimsy_lib thimsy::thimsy)

set(_core_sources
    src/core/Protocol.cpp
    src/core/Ladder.cpp
    src/core/Respawn.cpp
    src/core/RunState.cpp
    src/core/LaunchInfo.cpp
    src/core/MissRecord.cpp
    src/core/Output.cpp
    src/core/StageCore.cpp
    src/io/Cgroup.cpp
    src/io/Seqpacket.cpp
    src/io/Proc.cpp
)

add_library(thimsy_stage_core STATIC ${_core_sources})
target_include_directories(thimsy_stage_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src ${THIMSY_NANO_DIR})
target_compile_options(thimsy_stage_core PRIVATE -Wall -Wextra -Werror)
target_link_libraries(thimsy_stage_core PUBLIC ${_thimsy_lib} Threads::Threads)

add_executable(thimsy-stage src/main.cpp src/Stage.cpp)
target_compile_options(thimsy-stage PRIVATE -Wall -Wextra -Werror)
target_link_libraries(thimsy-stage PRIVATE thimsy_stage_core)

include(GNUInstallDirs)
install(TARGETS thimsy-stage RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

if(THIMSY_BUILD_TESTS)
    enable_testing()
    # The tests use libthimsy's GoogleTest stand-in (the Makefile's -I libthimsy/testing). Every
    # tests/<name>_test.cpp is a test program, as in the Makefile.
    set(_sanitize -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
    file(GLOB _test_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/*_test.cpp")
    list(SORT _test_sources)
    foreach(_src IN LISTS _test_sources)
        get_filename_component(_t "${_src}" NAME_WE)
        add_executable(${_t} ${_src} ${_core_sources})
        target_include_directories(${_t} PRIVATE src tests ${THIMSY_NANO_DIR})
        target_compile_options(${_t} PRIVATE -Wall -Wextra -Werror ${_sanitize})
        target_link_options(${_t} PRIVATE ${_sanitize})
        target_link_libraries(${_t} PRIVATE thimsy::gtest_standin ${_thimsy_lib} Threads::Threads)
        add_test(NAME ${_t} COMMAND ${_t})
    endforeach()
endif()
