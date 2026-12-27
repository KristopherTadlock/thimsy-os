# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# thimsy-sharefs for the image build (Buildroot's cmake-package). Written, not run here (OA-36): the
# host build and its tests are the Makefile (make check).
#
# Installs /usr/libexec/thimsy/thimsy-sharefs, which thimsy-session's Shares module starts as nano
# for a WebDAV or FTP share (README.md). Links libcurl and libfuse3 (pkg-config libcurl and fuse3).
# The feature marker network-shares-fuse (Cap::NetworkSharesFuse) is the recipe's
# (linux/package/thimsy-sharefs). No libthimsy: the program reads nothing from the config store; the
# session passes it everything. Apache-2.0, a program of its own: the MIT daemons take none of it (I5).
cmake_minimum_required(VERSION 3.16)
project(thimsy-sharefs VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(THIMSY_BUILD_TESTS "Build thimsy-sharefs's unit tests (CTest)" OFF)
set(THIMSY_LIBTHIMSY_SOURCE_DIR "" CACHE PATH "libthimsy's source tree, for the tests' GoogleTest stand-in")

find_package(PkgConfig REQUIRED)
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
pkg_check_modules(FUSE3 REQUIRED IMPORTED_TARGET fuse3)

# The cores: no libcurl, no libfuse (the tests link them alone).
set(_core_sources
    src/ShareTypes.cpp
    src/Options.cpp
    src/Url.cpp
    src/DavXml.cpp
    src/FtpList.cpp
    src/FtpLinks.cpp
    src/AttrCache.cpp
    src/StoreBeside.cpp
    src/FsCore.cpp
)
add_library(thimsy_sharefs_core STATIC ${_core_sources})
target_include_directories(thimsy_sharefs_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(thimsy_sharefs_core PRIVATE -Wall -Wextra -Werror)

add_executable(thimsy-sharefs
    src/main.cpp
    src/Curl.cpp
    src/DavBackend.cpp
    src/FtpBackend.cpp
    src/FuseGlue.cpp
)
target_compile_options(thimsy-sharefs PRIVATE -Wall -Wextra -Werror)
target_link_libraries(thimsy-sharefs PRIVATE thimsy_sharefs_core PkgConfig::CURL PkgConfig::FUSE3)

include(GNUInstallDirs)
install(TARGETS thimsy-sharefs RUNTIME DESTINATION ${CMAKE_INSTALL_LIBEXECDIR}/thimsy)

if(THIMSY_BUILD_TESTS)
    enable_testing()
    if(THIMSY_LIBTHIMSY_SOURCE_DIR)
        set(_testing "${THIMSY_LIBTHIMSY_SOURCE_DIR}/testing")
    else()
        set(_testing "${CMAKE_CURRENT_SOURCE_DIR}/../../../libthimsy/testing")
    endif()
    set(_sanitize -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
    file(GLOB _test_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/*_test.cpp")
    list(SORT _test_sources)
    foreach(_src IN LISTS _test_sources)
        get_filename_component(_t "${_src}" NAME_WE)
        add_executable(${_t} ${_src} ${_core_sources})
        target_include_directories(${_t} PRIVATE src "${_testing}")
        target_compile_options(${_t} PRIVATE -Wall -Wextra -Werror ${_sanitize})
        target_link_options(${_t} PRIVATE ${_sanitize})
        add_test(NAME ${_t} COMMAND ${_t})
    endforeach()
endif()
