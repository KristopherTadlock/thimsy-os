# Thimsy's Linux frontend for YabaSanshiro 2 (main.cpp beside this file).
# The package copies this folder to yabause/src/thimsy in the patched
# build-8 tree and configures -DYAB_PORTS=thimsy -DUSE_EGL=ON, so the
# core is the Android build's (GLES, async rendering, CRT/custom
# shaders) and SDL2 (Thimsy's: KMSDRM) replaces the Java UI.
project(yabause-thimsy)

yab_port_start()

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED sdl2)

include_directories(${CMAKE_CURRENT_SOURCE_DIR}/.. ${SDL2_INCLUDE_DIRS})

# libchdr, which external_libchdr.cmake builds with its lzma and zstd, by the
# names that revision gives its files: the project's own list for Linux
# (LIBCHDR_LIBRARIES) names libraries it no longer builds. zlib is the system's.
set(CHDR_LIBRARIES
    ${LIBCHDR_LIB_DIR}/libchdr-static.a
    ${LIBCHDR_LIB_DIR}/deps/lzma-24.05/liblzma.a
    ${LIBCHDR_LIB_DIR}/deps/zstd-1.5.6/build/cmake/lib/libzstd.a
    z)

add_executable(yabasanshiro2 main.cpp)
target_link_libraries(yabasanshiro2 yabause ${YABAUSE_LIBRARIES}
                      ${CHDR_LIBRARIES} ${SDL2_LIBRARIES})
target_compile_options(yabasanshiro2 PRIVATE ${SDL2_CFLAGS_OTHER})

yab_port_success(yabasanshiro2)
# yab_port_success names every port's program yabasanshiro.
set_target_properties(yabasanshiro2 PROPERTIES OUTPUT_NAME yabasanshiro2)
install(TARGETS yabasanshiro2 DESTINATION "bin")
