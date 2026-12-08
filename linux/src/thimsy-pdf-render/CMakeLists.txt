# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# thimsy-pdf-render for the image build (Buildroot's cmake-package). Written, not run here: the host
# build and its tests are the Makefile (make check).
#
# Links Poppler's C++ frontend (poppler-cpp, through pkg-config: Buildroot's poppler package builds
# it, upstream's ENABLE_CPP being on by default). This tree's sources are MIT; the installed binary
# is a GPL combined work (NOTICE; OA-43). Installs /usr/libexec/thimsy/thimsy-pdf-render, which Nano
# starts per open PDF manual (nano/platform/linux/Pdf.cpp).
cmake_minimum_required(VERSION 3.16)
project(thimsy-pdf-render VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(THIMSY_BUILD_TESTS "Build thimsy-pdf-render's unit tests (CTest)" OFF)

find_package(PkgConfig REQUIRED)
pkg_check_modules(POPPLER_CPP REQUIRED IMPORTED_TARGET poppler-cpp)

# The core: the protocol and the pixel copy, with no Poppler (protocol_test links it alone).
add_library(thimsy_pdf_render_core STATIC src/core/Protocol.cpp)
target_include_directories(thimsy_pdf_render_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(thimsy_pdf_render_core PRIVATE -Wall -Wextra -Werror)

add_library(thimsy_pdf_render_poppler STATIC src/io/PopplerDoc.cpp)
target_compile_options(thimsy_pdf_render_poppler PRIVATE -Wall -Wextra -Werror)
target_link_libraries(thimsy_pdf_render_poppler PUBLIC thimsy_pdf_render_core PkgConfig::POPPLER_CPP)

add_executable(thimsy-pdf-render src/main.cpp)
target_compile_options(thimsy-pdf-render PRIVATE -Wall -Wextra -Werror)
target_link_libraries(thimsy-pdf-render PRIVATE thimsy_pdf_render_poppler)

include(GNUInstallDirs)
install(TARGETS thimsy-pdf-render RUNTIME DESTINATION ${CMAKE_INSTALL_LIBEXECDIR}/thimsy)

if(THIMSY_BUILD_TESTS)
    enable_testing()
    # The tests use libthimsy's header-only GoogleTest stand-in, from this repository.
    set(_gtest "${CMAKE_CURRENT_SOURCE_DIR}/../../../libthimsy/testing")
    set(_sanitize -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
    add_executable(protocol_test tests/protocol_test.cpp src/core/Protocol.cpp)
    add_executable(render_test tests/render_test.cpp src/core/Protocol.cpp src/io/PopplerDoc.cpp)
    target_link_libraries(render_test PRIVATE PkgConfig::POPPLER_CPP)
    target_compile_definitions(render_test PRIVATE THIMSY_PDF_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
    foreach(_t protocol_test render_test)
        target_include_directories(${_t} PRIVATE src tests "${_gtest}")
        target_compile_options(${_t} PRIVATE -Wall -Wextra -Werror ${_sanitize})
        target_link_options(${_t} PRIVATE ${_sanitize})
        add_test(NAME ${_t} COMMAND ${_t})
    endforeach()
endif()
