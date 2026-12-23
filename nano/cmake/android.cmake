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

# Nano for the Android app (docs/android-launcher/02-android-build.md): the shared core as a native
# library, built with Android's NDK and without AOSP. CMakeLists.txt includes this file when the NDK's
# toolchain file is used, after it has read the source lists and Android.bp's flags.
#
#   cmake -S nano/cmake/android-deps -B build/deps -DANDROID_NDK=<ndk> -DOUT=<deps>   (the libraries)
#   cmake -S nano -B build/android -G Ninja -DCMAKE_TOOLCHAIN_FILE=<ndk>/build/cmake/android.toolchain.cmake
#         -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-30 -DNANO_ANDROID_DEPS=<deps>
#
# Targets:
#   nano_compat            static  the shims the NDK has nothing for (compat/src, less the log and the
#                                  image decoder, which are the NDK's) and compat/ndk
#   nano_core              static  [core], less [android-drop] and the files of the features the app lacks
#                                  (cmake/features.gen.cmake, from nano/features.json)
#   nano_platform_android  static  [android]
#   nano_app               shared  libnano_app.so: all of the above, whole, with the generated stubs for
#                                  [android-drop]. Nothing may be left undefined; an off feature's files
#                                  get no stubs.
#
# Headers: the NDK's own come first, always. compat/include and compat/stubs/include are searched after
# the whole sysroot (-idirafter), so they serve only names the NDK lacks. Linux's order is unchanged.

if(NOT ANDROID_ABI STREQUAL "arm64-v8a")
    message(FATAL_ERROR "nano: the app is built for arm64-v8a only, not '${ANDROID_ABI}'")
endif()
if(NOT ANDROID_PLATFORM STREQUAL "android-30")
    message(FATAL_ERROR "nano: the app's lowest version is Android 11: pass -DANDROID_PLATFORM=android-30, "
                        "not '${ANDROID_PLATFORM}'")
endif()
if(NANO_WITH_MEDIA OR NANO_WITH_PDF OR NANO_WITH_ARCHIVE OR NANO_WITH_AC3)
    message(FATAL_ERROR "nano: the app has no build of NANO_WITH_MEDIA, _PDF, _ARCHIVE or _AC3 yet")
endif()

include(features.gen)

set(NANO_ANDROID_DEPS "" CACHE PATH "Where cmake/android-deps put the libraries (its OUT)")
if(NOT EXISTS "${NANO_ANDROID_DEPS}/include/curl/curl.h")
    message(FATAL_ERROR "nano: NANO_ANDROID_DEPS='${NANO_ANDROID_DEPS}' has no libraries; build nano/cmake/android-deps first")
endif()
list(PREPEND CMAKE_PREFIX_PATH "${NANO_ANDROID_DEPS}")
list(PREPEND CMAKE_FIND_ROOT_PATH "${NANO_ANDROID_DEPS}")
set(OPENSSL_ROOT_DIR "${NANO_ANDROID_DEPS}")
set(OPENSSL_USE_STATIC_LIBS TRUE)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

find_package(Python3 3.8 COMPONENTS Interpreter REQUIRED)
add_subdirectory("${NANO_DIR}/../libthimsy" "${CMAKE_CURRENT_BINARY_DIR}/libthimsy" EXCLUDE_FROM_ALL)

# The include order above, and nanondk/prefix.h before anything else.
add_library(nano_android_headers INTERFACE)
target_compile_options(nano_android_headers INTERFACE
    "SHELL:-include ${NANO_DIR}/compat/ndk/include/nanondk/prefix.h"
    "SHELL:-idirafter ${CMAKE_SYSROOT}/usr/include/drm"
    "SHELL:-idirafter ${NANO_DIR}/compat/include"
    "SHELL:-idirafter ${NANO_DIR}/compat/stubs/include")
# A stand-in Surface passes to eglCreateWindowSurface, as in the other builds (stubs.mk).
target_compile_definitions(nano_android_headers INTERFACE EGL_NO_PLATFORM_SPECIFIC_TYPES)

# --- nano_compat -----------------------------------------------------------------------------------
file(GLOB NANO_ANDROID_COMPAT CONFIGURE_DEPENDS "${NANO_DIR}/compat/src/*.cpp" "${NANO_DIR}/compat/ndk/src/*.cpp")
# The NDK has these: the log, the image decoder, the media functions.
list(FILTER NANO_ANDROID_COMPAT EXCLUDE REGEX "/compat/src/(log|imagedecoder|ndk_media_[a-z]+|imagereader_[a-z]+)[.]cpp$")
add_library(nano_compat STATIC ${NANO_ANDROID_COMPAT} "${NANO_DIR}/compat/stubs/src/stub_log.cpp")
target_link_libraries(nano_compat PUBLIC nano_android_headers thimsy::thimsy)
target_compile_options(nano_compat PRIVATE ${NANO_COMPAT_WARN})

# --- nanosvg, as CMakeLists.txt builds it for the other platforms --------------------------------------
nano_bp_list("${NANO_DIR}/Android.bp" libnanosvg_nano srcs NANO_ANDROID_NANOSVG_SRCS)
nano_bp_list("${NANO_DIR}/Android.bp" libnanosvg_nano cflags NANO_ANDROID_NANOSVG_CFLAGS)
list(TRANSFORM NANO_ANDROID_NANOSVG_SRCS PREPEND "${NANO_DIR}/")
add_library(nano_nanosvg STATIC ${NANO_ANDROID_NANOSVG_SRCS})
target_include_directories(nano_nanosvg PUBLIC "${NANO_DIR}/nanosvg")
target_compile_options(nano_nanosvg PRIVATE ${NANO_ANDROID_NANOSVG_CFLAGS} -w)

# --- nano_core ---------------------------------------------------------------------------------------
nano_dep_standard(zlib REQUIRED)
nano_dep_standard(crypto REQUIRED)
nano_dep_standard(ssl REQUIRED)
nano_dep_standard(tinyxml2 REQUIRED)
nano_dep_standard(freetype REQUIRED)
nano_dep_standard(png REQUIRED)
nano_dep_standard(curl REQUIRED)

set(NANO_ANDROID_CORE ${NANO_CORE_SOURCES})
list(REMOVE_ITEM NANO_ANDROID_CORE ${NANO_SRC_android_drop} ${NANO_OFF_SOURCES_android})
list(TRANSFORM NANO_ANDROID_CORE PREPEND "${NANO_DIR}/")
add_library(nano_core STATIC ${NANO_ANDROID_CORE})
# It has its own KEY_* names, so nanondk/prefix.h must not bring the kernel's.
set_source_files_properties("${NANO_DIR}/NanoButtonMap.cpp" PROPERTIES COMPILE_DEFINITIONS NANONDK_OWN_KEY_NAMES)
target_include_directories(nano_core PUBLIC "${NANO_DIR}")
foreach(_d IN LISTS NANO_BP_LOCAL_INCLUDE_DIRS)
    target_include_directories(nano_core PUBLIC "${NANO_DIR}/${_d}")
endforeach()
target_link_libraries(nano_core
    PUBLIC nano_compat nano_nanosvg nano::zlib nano::crypto nano::tinyxml2 nano::freetype nano::png nano::curl nano::ssl
           nano::crypto EGL GLESv2 GLESv3 android jnigraphics mediandk nativewindow binder_ndk log
    PRIVATE nano_flags)

# --- nano_platform_android ---------------------------------------------------------------------------
set(NANO_ANDROID_PLATFORM ${NANO_SRC_android})
list(TRANSFORM NANO_ANDROID_PLATFORM PREPEND "${NANO_DIR}/")
add_library(nano_platform_android STATIC ${NANO_ANDROID_PLATFORM})
target_link_libraries(nano_platform_android PUBLIC nano_core)
target_compile_options(nano_platform_android PRIVATE ${NANO_COMPAT_WARN})

# --- libnano_app.so ----------------------------------------------------------------------------------
nano_dropped_stubs(_android_stubs android
    ARCHIVES nano_platform_android nano_core nano_compat
    FROM ${NANO_SRC_android_drop})
add_library(nano_app SHARED "${_android_stubs}")
target_link_libraries(nano_app PRIVATE nano_core nano_platform_android nano_flags)
# Every object goes in, so an undefined function anywhere is an error here and not a crash on a device.
# Nothing is exported (nano_app.map): other libraries in the app's process never see Nano's or its
# libraries' names. Unused sections stay too: the linker does not check the ones it drops.
target_link_options(nano_app PRIVATE
    "LINKER:--whole-archive" "$<TARGET_FILE:nano_core>" "$<TARGET_FILE:nano_platform_android>"
    "$<TARGET_FILE:nano_compat>" "LINKER:--no-whole-archive"
    "LINKER:--version-script=${NANO_DIR}/cmake/nano_app.map" "LINKER:--no-gc-sections" "LINKER:--no-undefined" "LINKER:--error-limit=0" "LINKER:--build-id=sha1"
    "LINKER:--trace-symbol=__system_property_get"
    "LINKER:-z,max-page-size=16384")
add_dependencies(nano_app nano_core nano_platform_android nano_compat)
set_target_properties(nano_app PROPERTIES LINK_DEPENDS "${NANO_DIR}/cmake/nano_app.map")

list(LENGTH NANO_ANDROID_CORE _n_core)
list(LENGTH NANO_ANDROID_PLATFORM _n_plat)
list(LENGTH NANO_SRC_android_drop _n_drop)
list(LENGTH NANO_OFF_SOURCES_android _n_left)
message(STATUS "nano: NANO_PLATFORM=android; ${_n_core} core and ${_n_plat} platform files, ${_n_drop} dropped, "
               "${_n_left} left out with their features")
