# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# thimsy-padd for the image build (Buildroot's cmake-package). Written, not run here: the host
# machine has no CMake; the host tests run through the Makefile (make check).
#
# libthimsy comes from, in order: a thimsy::thimsy target a parent project defines; the source tree
# at THIMSY_LIBTHIMSY_SOURCE_DIR when it is set; the installed package (find_package(thimsy):
# Buildroot's staging directory, where libthimsy's recipe installs it); the repository's
# ../../../libthimsy when this is a checkout (Buildroot copies only this directory, and finds the
# staged package first).
#
# Nano's shared rule headers (NanoHotkeyCombo.h, NanoDeviceKeysRules.h, NanoPadStandard.h and the
# NanoButtonMap.h it includes, Merge Controllers' NanoPadMerge.h and NanoRumbleRoute.h, and the
# player LEDs' NanoPadLights.h: header only, OA-73) come from THIMSY_NANO_DIR, by default the repository's
# ../../../nano; Buildroot's recipe unpacks those from the nano tarball and points THIMSY_NANO_DIR at
# them. The pad settings' NanoPadTransform.h and NanoPadRemap.h and the triggers' NanoTriggerGate.h and Keep Running's
# NanoKeepRule.h come the same way.
cmake_minimum_required(VERSION 3.16)
project(thimsy-padd VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(THIMSY_BUILD_TESTS "Build thimsy-padd's unit tests (CTest)" OFF)
option(THIMSY_PADD_INSTALL_REPLAY "Install padd-replay (a debugging tool) too" OFF)
set(THIMSY_LIBTHIMSY_SOURCE_DIR "" CACHE PATH "libthimsy's source tree (empty: the installed package)")
set(THIMSY_NANO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../nano" CACHE PATH
    "Where Nano's shared rule headers are (NanoHotkeyCombo.h and the others)")
foreach(_h NanoHotkeyCombo.h NanoDpadAxis.h NanoBrowserPad.h NanoDeviceKeysRules.h NanoPadStandard.h NanoButtonMap.h NanoPadMerge.h
           NanoRumbleRoute.h NanoPadLights.h NanoPadTransform.h NanoPadRemap.h NanoBackHold.h
           NanoTwoFingerTap.h NanoPadActions.h NanoDockWake.h NanoLowMem.h NanoSlots.h
           NanoTriggerGate.h NanoKeepRule.h NanoChordAxes.h)
    if(NOT EXISTS "${THIMSY_NANO_DIR}/${_h}")
        message(FATAL_ERROR "thimsy-padd: ${THIMSY_NANO_DIR}/${_h} not found: set THIMSY_NANO_DIR")
    endif()
endforeach()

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
                message(FATAL_ERROR "thimsy-padd: libthimsy not found: install it (find_package(thimsy)) "
                                    "or set THIMSY_LIBTHIMSY_SOURCE_DIR")
            endif()
        endif()
    endif()
endif()

set(_warn -Wall -Wextra -Werror)

# Found by glob (CU-REG-BUILD), as the Makefile's wildcards: a package adds src/core/<Name>.cpp,
# src/io/<Name>.cpp or tests/<name>_test.cpp and edits no list here. CONFIGURE_DEPENDS re-runs the
# glob when a file is added.
file(GLOB _padd_core_sources CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/src/core/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/src/io/*.cpp")
list(SORT _padd_core_sources)
add_library(padd_core STATIC ${_padd_core_sources})
target_include_directories(padd_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src ${THIMSY_NANO_DIR})
target_compile_options(padd_core PRIVATE ${_warn})
target_link_libraries(padd_core PUBLIC thimsy::thimsy Threads::Threads)

add_executable(thimsy-padd src/main.cpp)
target_compile_options(thimsy-padd PRIVATE ${_warn})
target_link_libraries(thimsy-padd PRIVATE padd_core)

add_executable(padd-replay tools/padd-replay.cpp)
target_compile_options(padd-replay PRIVATE ${_warn})
target_link_libraries(padd-replay PRIVATE padd_core)

include(GNUInstallDirs)
# /usr/bin/thimsy-padd: S01padd starts it (lib.sh's PADD).
install(TARGETS thimsy-padd RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(THIMSY_PADD_INSTALL_REPLAY)
    install(TARGETS padd-replay RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

if(THIMSY_BUILD_TESTS)
    enable_testing()
    set(_sanitize -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
    file(GLOB _test_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/*_test.cpp")
    list(SORT _test_sources)
    set(_tests "")
    foreach(_src ${_test_sources})
        get_filename_component(_name "${_src}" NAME_WE)
        list(APPEND _tests ${_name})
    endforeach()
    foreach(_t ${_tests})
        add_executable(${_t} tests/${_t}.cpp)
        target_include_directories(${_t} PRIVATE tests)
        target_compile_options(${_t} PRIVATE ${_warn} ${_sanitize})
        target_link_options(${_t} PRIVATE ${_sanitize})
        # libthimsy's GoogleTest stand-in (the Makefile's -I libthimsy/testing).
        target_link_libraries(${_t} PRIVATE padd_core thimsy::gtest_standin)
        add_test(NAME ${_t} COMMAND ${_t})
        set_tests_properties(${_t} PROPERTIES ENVIRONMENT
            "THIMSY_PADD_TRACES=${CMAKE_CURRENT_SOURCE_DIR}/tests/traces;THIMSY_NANO_FIXTURES=${THIMSY_NANO_DIR}/test/fixtures")
    endforeach()
endif()
