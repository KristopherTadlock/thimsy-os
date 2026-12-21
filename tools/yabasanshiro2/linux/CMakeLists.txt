# Thimsy's Linux frontend for YabaSanshiro 2 (main.cpp beside this file).
# The package copies this folder to yabause/src/thimsy in the patched
# build-7 tree and configures -DYAB_PORTS=thimsy -DUSE_EGL=ON, so the
# core is the Android build's (GLES, async rendering, CRT/custom
# shaders) and SDL2 (Thimsy's: KMSDRM) replaces the Java UI.
project(yabause-thimsy)

yab_port_start()

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED sdl2)

include_directories(${CMAKE_CURRENT_SOURCE_DIR}/.. ${SDL2_INCLUDE_DIRS})

add_executable(yabasanshiro2 main.cpp)
target_link_libraries(yabasanshiro2 yabause ${YABAUSE_LIBRARIES}
                      ${LIBCHDR_LIBRARIES} ${SDL2_LIBRARIES})
target_compile_options(yabasanshiro2 PRIVATE ${SDL2_CFLAGS_OTHER})

yab_port_success(yabasanshiro2)
install(TARGETS yabasanshiro2 DESTINATION "bin")
