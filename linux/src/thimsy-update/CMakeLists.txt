# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# thimsy-update for the image build (Buildroot's cmake-package). The host
# build and its tests are the Makefile (make check). libthimsy is found as thimsy-session's
# CMakeLists.txt finds it.
#
# Installs /usr/libexec/thimsy/thimsy-update, which the session's Update module starts; the
# Buildroot recipe (linux/package/thimsy-update) adds the /usr/bin link and the feature marker, and puts
# thimsy-start (not installed: it is /init of the start system, which each device's boot image carries)
# into the images folder.
cmake_minimum_required(VERSION 3.16)
project(thimsy-update VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(THIMSY_BUILD_TESTS "Build thimsy-update's unit tests (CTest)" OFF)
set(THIMSY_LIBTHIMSY_SOURCE_DIR "" CACHE PATH "libthimsy's source tree (empty: the installed package)")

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
                message(FATAL_ERROR "thimsy-update: libthimsy not found: install it (find_package(thimsy)) "
                                    "or set THIMSY_LIBTHIMSY_SOURCE_DIR")
            endif()
        endif()
    endif()
endif()

set(_core_sources
    src/BlockMap.cpp
    src/Card.cpp
    src/Disk.cpp
    src/Folder.cpp
    src/Gpt.cpp
    src/Hash.cpp
    src/Power.cpp
    src/Programs.cpp
    src/Record.cpp
    src/Starter.cpp
    src/Text.cpp
    src/UpdateFile.cpp
    src/Updater.cpp
)
add_library(thimsy_update_core STATIC ${_core_sources})
target_include_directories(thimsy_update_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(thimsy_update_core PRIVATE -Wall -Wextra -Werror)
target_link_libraries(thimsy_update_core PUBLIC thimsy::thimsy Threads::Threads)

add_executable(thimsy-update src/main.cpp)
target_compile_options(thimsy-update PRIVATE -Wall -Wextra -Werror)
target_link_libraries(thimsy-update PRIVATE thimsy_update_core)

# thimsy-start draws with Nano's boot screen code (Apache-2.0), which needs no library.
set(THIMSY_NANO_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../nano" CACHE PATH "Nano's source tree")
add_executable(thimsy-start src/start_main.cpp
    ${THIMSY_NANO_SOURCE_DIR}/platform/linux/splash/NanoBootPack.cpp
    ${THIMSY_NANO_SOURCE_DIR}/platform/linux/splash/StartScreen.cpp)
target_include_directories(thimsy-start PRIVATE ${THIMSY_NANO_SOURCE_DIR} ${THIMSY_NANO_SOURCE_DIR}/platform/linux)
target_link_libraries(thimsy-start PRIVATE thimsy_update_core)
target_link_options(thimsy-start PRIVATE -static)

include(GNUInstallDirs)
install(TARGETS thimsy-update RUNTIME DESTINATION ${CMAKE_INSTALL_LIBEXECDIR}/thimsy)

if(THIMSY_BUILD_TESTS)
    enable_testing()
    set(_sanitize -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
    file(GLOB _test_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/*_test.cpp")
    list(SORT _test_sources)
    foreach(_src IN LISTS _test_sources)
        get_filename_component(_t "${_src}" NAME_WE)
        add_executable(${_t} ${_src} ${_core_sources})
        target_include_directories(${_t} PRIVATE src tests)
        target_compile_options(${_t} PRIVATE -Wall -Wextra -Werror ${_sanitize})
        target_link_options(${_t} PRIVATE ${_sanitize})
        target_link_libraries(${_t} PRIVATE thimsy::gtest_standin thimsy::thimsy Threads::Threads)
        add_test(NAME ${_t} COMMAND ${_t})
        set_tests_properties(${_t} PROPERTIES ENVIRONMENT "THIMSY_UPDATE_SRC=${CMAKE_CURRENT_SOURCE_DIR}")
    endforeach()
endif()
