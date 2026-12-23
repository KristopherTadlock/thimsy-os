# Copyright (C) 2026 The Thimsy OS Project
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#      http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

# The libraries Nano needs in the Android app that the NDK does not have, built for arm64 from pinned
# sources with checked hashes and installed as static libraries into OUT (AL-02). The licences are in the
# repository's NOTICE: update it with any change here.
#
#   cmake -S nano/cmake/android-deps -B build/deps -DANDROID_NDK=<ndk> -DOUT=<folder>
#   cmake --build build/deps
#
# zlib is the NDK's. HarfBuzz is not here: no Nano file uses it.
cmake_minimum_required(VERSION 3.16)
project(nano-android-deps LANGUAGES NONE)
include(ExternalProject)

set(ANDROID_NDK "$ENV{ANDROID_NDK_HOME}" CACHE PATH "The NDK")
set(OUT "${CMAKE_BINARY_DIR}/out" CACHE PATH "Where the headers and libraries go")
set(API 30)
if(NOT EXISTS "${ANDROID_NDK}/build/cmake/android.toolchain.cmake")
    message(FATAL_ERROR "nano-android-deps: no NDK at '${ANDROID_NDK}' (pass -DANDROID_NDK)")
endif()
include(ProcessorCount)
ProcessorCount(JOBS)
if(JOBS EQUAL 0)
    set(JOBS 2)
endif()

set(COMMON
    -DCMAKE_TOOLCHAIN_FILE=${ANDROID_NDK}/build/cmake/android.toolchain.cmake
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-${API}
    -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON
    -DCMAKE_INSTALL_PREFIX=${OUT} -DCMAKE_INSTALL_LIBDIR=lib
    -DCMAKE_PREFIX_PATH=${OUT} -DCMAKE_FIND_ROOT_PATH=${OUT})

ExternalProject_Add(tinyxml2
    URL https://github.com/leethomason/tinyxml2/archive/refs/tags/11.0.0.tar.gz
    URL_HASH SHA256=5556deb5081fb246ee92afae73efd943c889cef0cafea92b0b82422d6a18f289
    CMAKE_ARGS ${COMMON} -Dtinyxml2_BUILD_TESTING=OFF -DBUILD_TESTING=OFF)

ExternalProject_Add(libpng
    URL https://download.sourceforge.net/libpng/libpng-1.6.59.tar.xz
    URL_HASH SHA256=d80dd2a38a37f803cb9b6ac7b14bd6e74ddc3b654780a8380bdf93523fdb4389
    CMAKE_ARGS ${COMMON} -DPNG_SHARED=OFF -DPNG_STATIC=ON -DPNG_TESTS=OFF -DPNG_TOOLS=OFF)

# PNG for the colour glyphs, as Android's own build of FreeType has it.
ExternalProject_Add(freetype
    DEPENDS libpng
    URL https://download.savannah.gnu.org/releases/freetype/freetype-2.15.0.tar.xz
        https://download.sourceforge.net/freetype/freetype-2.15.0.tar.xz
    URL_HASH SHA256=93cd47eb719c325107f2d3cf087d06299e944c3b48a40b55537302304dea1dd5
    CMAKE_ARGS ${COMMON} -DFT_DISABLE_HARFBUZZ=ON -DFT_DISABLE_BROTLI=ON -DFT_DISABLE_BZIP2=ON
               -DFT_REQUIRE_ZLIB=ON -DFT_REQUIRE_PNG=ON)

# OpenSSL has its own build system; the NDK's compilers come from PATH.
ExternalProject_Add(openssl
    URL https://github.com/openssl/openssl/releases/download/openssl-3.5.10/openssl-3.5.10.tar.gz
    URL_HASH SHA256=809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03
    BUILD_IN_SOURCE TRUE
    CONFIGURE_COMMAND ${CMAKE_COMMAND} -E env ANDROID_NDK_ROOT=${ANDROID_NDK}
        PATH=${ANDROID_NDK}/toolchains/llvm/prebuilt/linux-x86_64/bin:$ENV{PATH}
        perl ./Configure android-arm64 -D__ANDROID_API__=${API} no-shared no-tests no-apps no-docs no-module
        no-legacy no-engine no-comp no-ssl3 no-weak-ssl-ciphers -fPIC --prefix=${OUT} --libdir=lib
        --openssldir=/nonexistent/thimsy-ssl
    BUILD_COMMAND ${CMAKE_COMMAND} -E env ANDROID_NDK_ROOT=${ANDROID_NDK}
        PATH=${ANDROID_NDK}/toolchains/llvm/prebuilt/linux-x86_64/bin:$ENV{PATH} make -j${JOBS} build_libs
    INSTALL_COMMAND ${CMAKE_COMMAND} -E env ANDROID_NDK_ROOT=${ANDROID_NDK}
        PATH=${ANDROID_NDK}/toolchains/llvm/prebuilt/linux-x86_64/bin:$ENV{PATH} make install_dev)

# HTTP and HTTPS only. No certificate folder is built in: until the app names one, every HTTPS
# request fails its check, and none is ever made without it.
ExternalProject_Add(curl
    DEPENDS openssl
    URL https://github.com/curl/curl/releases/download/curl-8_24_0/curl-8.24.0.tar.xz
    URL_HASH SHA256=fc2186817a3966cc99567da5d7284bcd5ed0538d654a634f666ebeeeebe4b174
    CMAKE_ARGS ${COMMON} -DBUILD_CURL_EXE=OFF -DBUILD_STATIC_LIBS=ON -DBUILD_TESTING=OFF -DBUILD_LIBCURL_DOCS=OFF
               -DBUILD_MISC_DOCS=OFF -DENABLE_CURL_MANUAL=OFF -DHTTP_ONLY=ON -DCURL_USE_OPENSSL=ON
               -DOPENSSL_ROOT_DIR=${OUT} -DOPENSSL_USE_STATIC_LIBS=TRUE -DCURL_CA_BUNDLE=none -DCURL_CA_PATH=none
               -DCURL_USE_LIBPSL=OFF -DUSE_LIBIDN2=OFF -DUSE_NGHTTP2=OFF -DCURL_BROTLI=OFF -DCURL_ZSTD=OFF
               -DCURL_USE_LIBSSH2=OFF -DENABLE_UNIX_SOCKETS=OFF)
