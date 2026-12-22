cd /tmp/yaba/src/yabause/src
cp ../CMake/Packages/external_libchdr.cmake /tmp/yaba/ext-chdr.log
grep -rn -A25 "yab_port_start\|yab_port_success" ../CMake ../CMakeLists.txt CMakeLists.txt > /tmp/yaba/portmacro.log
find .. -name "config.h*" > /tmp/yaba/confighs.log
cp ../../libchdr-src/CMakeLists.txt /tmp/yaba/chdr-cmake.log
find ../../libchdr-src -maxdepth 2 >> /tmp/yaba/confighs.log
cat ../../yabause/CMakeLists.txt > /tmp/yaba/top.log
for p in glfw sdl gtk; do cp $p/CMakeLists.txt /tmp/yaba/port-$p.log 2>/dev/null; done
grep -n "^extern\|^void\|^int\|^#define\|^s32\|^u32\|^char" yui.h yabause.h vdp2.h peripheral.h cs2.h crt/crt_gl.h osdcore.h scsp.h sndsdl.h > /tmp/yaba/decls.log
grep -rn "Yui[A-Za-z]*(" yui.h >> /tmp/yaba/decls.log
true
