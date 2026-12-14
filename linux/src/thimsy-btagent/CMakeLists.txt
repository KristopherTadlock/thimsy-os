# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# thimsy-btagent for the image build (Buildroot's cmake-package). Written, not run here: the host
# has no CMake; the host build and its tests are the Makefile (make check).
#
# libthimsy is found as thimsy-session's CMakeLists.txt finds it; libdbus-1 through pkg-config
# (Buildroot's dbus package, which the Bluetooth pack carries: OA-15, tools/bt_pack.py).
#
# Installs /usr/bin/thimsy-btagent, which D35bluetooth starts.
cmake_minimum_required(VERSION 3.16)
project(thimsy-btagent VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(THIMSY_BUILD_TESTS "Build thimsy-btagent's unit tests (CTest)" OFF)
set(THIMSY_LIBTHIMSY_SOURCE_DIR "" CACHE PATH "libthimsy's source tree (empty: the installed package)")

find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(DBUS REQUIRED IMPORTED_TARGET dbus-1)

if(NOT TARGET thimsy::thimsy)
    if(THIMSY_LIBTHIMSY_SOURCE_DIR)
        add_subdirectory("${THIMSY_LIBTHIMSY_SOURCE_DIR}" libthimsy EXCLUDE_FROM_ALL)
    else()
        find_package(thimsy CONFIG QUIET)
        if(NOT thimsy_FOUND)
            if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../../libthimsy/CMakeLists.txt")
                add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../../libthimsy" libthimsy EXCLUDE_FROM_ALL)
            else()
                message(FATAL_ERROR "thimsy-btagent: libthimsy not found: install it (find_package(thimsy)) "
                                    "or set THIMSY_LIBTHIMSY_SOURCE_DIR")
            endif()
        endif()
    endif()
endif()

# The core: the agent's decisions, the media bridge and the key formats, without libdbus (the tests link it alone).
add_library(thimsy_btagent_core STATIC src/core/Protocol.cpp src/core/Agent.cpp src/core/MediaBridge.cpp)
target_include_directories(thimsy_btagent_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(thimsy_btagent_core PRIVATE -Wall -Wextra -Werror)
target_link_libraries(thimsy_btagent_core PUBLIC thimsy::thimsy Threads::Threads)

add_executable(thimsy-btagent src/main.cpp src/io/DbusBus.cpp)
target_compile_options(thimsy-btagent PRIVATE -Wall -Wextra -Werror)
target_link_libraries(thimsy-btagent PRIVATE thimsy_btagent_core PkgConfig::DBUS)

include(GNUInstallDirs)
install(TARGETS thimsy-btagent RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

if(THIMSY_BUILD_TESTS)
    enable_testing()
    set(_sanitize -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
    file(GLOB _test_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/*_test.cpp")
    list(SORT _test_sources)
    foreach(_src IN LISTS _test_sources)
        get_filename_component(_t "${_src}" NAME_WE)
        add_executable(${_t} ${_src} src/core/Protocol.cpp src/core/Agent.cpp src/core/MediaBridge.cpp)
        target_include_directories(${_t} PRIVATE src tests)
        target_compile_options(${_t} PRIVATE -Wall -Wextra -Werror ${_sanitize})
        target_link_options(${_t} PRIVATE ${_sanitize})
        target_link_libraries(${_t} PRIVATE thimsy::gtest_standin thimsy::thimsy Threads::Threads)
        add_test(NAME ${_t} COMMAND ${_t})
    endforeach()
endif()
