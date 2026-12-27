# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# libthimsy-audioroute for the image build (Buildroot's cmake-package). Written, not run here: the
# host has no CMake; the host build and its tests are the Makefile (make check).
#
# Installs alsa-lib's plugin libasound_module_pcm_thimsy_route.so into <libdir>/alsa-lib, the
# directory alsa-lib looks in for "type thimsy_route" (its ALSA_PLUGIN_DIR; Buildroot's alsa-plugins
# installs there too). C11, no libstdc++: the plugin is loaded into every program that plays sound.
cmake_minimum_required(VERSION 3.16)
project(libthimsy-audioroute VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(THIMSY_BUILD_TESTS "Build libthimsy-audioroute's tests (CTest)" OFF)

find_package(PkgConfig REQUIRED)
pkg_check_modules(ALSA REQUIRED IMPORTED_TARGET alsa)

add_library(asound_module_pcm_thimsy_route MODULE src/route_core.c src/pcm_thimsy_route.c)
set_target_properties(asound_module_pcm_thimsy_route PROPERTIES
    PREFIX "lib"
    OUTPUT_NAME "asound_module_pcm_thimsy_route"
    C_VISIBILITY_PRESET hidden)
target_include_directories(asound_module_pcm_thimsy_route PRIVATE src)
# PIC, as libtool defines it for alsa-plugins: alsa-lib's global.h then makes
# SND_PCM_PLUGIN_SYMBOL export the version symbol snd_dlsym_verify looks for. Without it the
# static-build branch writes snd_dlsym_start, which only a static libasound has (-fPIC defines
# __PIC__, not PIC).
target_compile_definitions(asound_module_pcm_thimsy_route PRIVATE PIC)
target_compile_options(asound_module_pcm_thimsy_route PRIVATE -Wall -Wextra -Werror -Wshadow)
target_link_libraries(asound_module_pcm_thimsy_route PRIVATE PkgConfig::ALSA)
target_link_options(asound_module_pcm_thimsy_route PRIVATE -Wl,-z,defs)

# thimsy-btaudio (AUDIO-BT): the Bluetooth output's forwarder, from the loopback card to bluez-alsa.
# Installed into /usr/bin; tools/bt_pack.py moves it into the Bluetooth pack (EXTRA), which only
# devices with Bluetooth get, and D35bluetooth starts it after bluealsa.
add_executable(thimsy-btaudio src/btaudio_core.c src/thimsy_btaudio.c)
target_include_directories(thimsy-btaudio PRIVATE src)
target_compile_options(thimsy-btaudio PRIVATE -Wall -Wextra -Werror -Wshadow)
target_link_libraries(thimsy-btaudio PRIVATE PkgConfig::ALSA)

include(GNUInstallDirs)
install(TARGETS asound_module_pcm_thimsy_route LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}/alsa-lib)
install(TARGETS thimsy-btaudio RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

if(THIMSY_BUILD_TESTS)
    enable_testing()
    set(_sanitize -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
    add_executable(core_test tests/core_test.c src/route_core.c)
    target_include_directories(core_test PRIVATE src)
    target_compile_options(core_test PRIVATE -Wall -Wextra -Werror ${_sanitize})
    target_link_options(core_test PRIVATE ${_sanitize})
    add_test(NAME core_test COMMAND core_test)

    add_executable(btaudio_test tests/btaudio_test.c src/btaudio_core.c)
    target_include_directories(btaudio_test PRIVATE src)
    target_compile_options(btaudio_test PRIVATE -Wall -Wextra -Werror ${_sanitize})
    target_link_options(btaudio_test PRIVATE ${_sanitize})
    add_test(NAME btaudio_test COMMAND btaudio_test)
    set_tests_properties(btaudio_test PROPERTIES ENVIRONMENT "THIMSY_BTAUDIO=$<TARGET_FILE:thimsy-btaudio>")

    add_library(asound_module_pcm_thimsy_test_sleeper MODULE tests/sleeper_pcm.c)
    target_compile_definitions(asound_module_pcm_thimsy_test_sleeper PRIVATE PIC)
    target_compile_options(asound_module_pcm_thimsy_test_sleeper PRIVATE -Wall -Wextra -Werror)
    target_link_libraries(asound_module_pcm_thimsy_test_sleeper PRIVATE PkgConfig::ALSA)

    add_executable(ioplug_test tests/ioplug_test.c)
    target_compile_options(ioplug_test PRIVATE -Wall -Wextra -Werror)
    target_link_libraries(ioplug_test PRIVATE PkgConfig::ALSA)
    add_test(NAME ioplug_test COMMAND ioplug_test)
    set_tests_properties(ioplug_test PROPERTIES
        ENVIRONMENT "THIMSY_ROUTE_PLUGIN=$<TARGET_FILE:asound_module_pcm_thimsy_route>;THIMSY_SLEEPER_PLUGIN=$<TARGET_FILE:asound_module_pcm_thimsy_test_sleeper>")
endif()
