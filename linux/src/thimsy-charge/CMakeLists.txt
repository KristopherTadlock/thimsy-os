# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# thimsy-charge for the image build (Buildroot's cmake-package). Written, not run here: the host
# has no CMake; the host build and its tests are the Makefile (make check).
#
# libthimsy is found as thimsy-btagent's CMakeLists.txt finds it (only its uevent parser is used);
# libdrm through pkg-config (Buildroot's libdrm, which Mesa also needs).
#
# Installs /usr/bin/thimsy-charge, which thimsy-session's Charge module starts on a boot a charger
# started (linux/docs/session.md, "Charge screen").
cmake_minimum_required(VERSION 3.16)
project(thimsy-charge VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(THIMSY_BUILD_TESTS "Build thimsy-charge's unit tests (CTest)" OFF)
set(THIMSY_LIBTHIMSY_SOURCE_DIR "" CACHE PATH "libthimsy's source tree (empty: the installed package)")

find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(DRM REQUIRED IMPORTED_TARGET libdrm)

if(NOT TARGET thimsy::thimsy)
    if(THIMSY_LIBTHIMSY_SOURCE_DIR)
        add_subdirectory("${THIMSY_LIBTHIMSY_SOURCE_DIR}" libthimsy EXCLUDE_FROM_ALL)
    else()
        find_package(thimsy CONFIG QUIET)
        if(NOT thimsy_FOUND)
            if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../../libthimsy/CMakeLists.txt")
                add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../../libthimsy" libthimsy EXCLUDE_FROM_ALL)
            else()
                message(FATAL_ERROR "thimsy-charge: libthimsy not found: install it (find_package(thimsy)) "
                                    "or set THIMSY_LIBTHIMSY_SOURCE_DIR")
            endif()
        endif()
    endif()
endif()

# The core: the rules, the supplies, the picture and the command line, without libdrm (the tests
# link it alone).
set(_core_sources src/core/Args.cpp src/core/Charge.cpp src/core/Picture.cpp src/core/Supply.cpp)
add_library(thimsy_charge_core STATIC ${_core_sources})
target_include_directories(thimsy_charge_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(thimsy_charge_core PRIVATE -Wall -Wextra -Werror)
target_link_libraries(thimsy_charge_core PUBLIC thimsy::thimsy Threads::Threads)

add_executable(thimsy-charge src/main.cpp src/io/Display.cpp src/io/Keys.cpp src/io/Power.cpp src/io/Uevents.cpp)
target_compile_options(thimsy-charge PRIVATE -Wall -Wextra -Werror)
target_link_libraries(thimsy-charge PRIVATE thimsy_charge_core PkgConfig::DRM)

include(GNUInstallDirs)
install(TARGETS thimsy-charge RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

if(THIMSY_BUILD_TESTS)
    enable_testing()
    set(_sanitize -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
    file(GLOB _test_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/*_test.cpp")
    list(SORT _test_sources)
    foreach(_src IN LISTS _test_sources)
        get_filename_component(_t "${_src}" NAME_WE)
        add_executable(${_t} ${_src} ${_core_sources})
        target_include_directories(${_t} PRIVATE src tests)
        target_compile_definitions(${_t} PRIVATE
            THIMSY_PANEL_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../libthimsy-plane/tests/fixtures/panel_rotation.txt")
        target_compile_options(${_t} PRIVATE -Wall -Wextra -Werror ${_sanitize})
        target_link_options(${_t} PRIVATE ${_sanitize})
        target_link_libraries(${_t} PRIVATE thimsy::gtest_standin thimsy::thimsy Threads::Threads)
        add_test(NAME ${_t} COMMAND ${_t})
    endforeach()
endif()
