set -euo pipefail
W=/tmp/yaba
OPTS=$(make -s -f $W/recipe.mk opts); echo "$OPTS"
cmake -S $W/src/yabause -B $W/b -DCMAKE_C_COMPILER=gcc-14 -DCMAKE_CXX_COMPILER=g++-14 \
  -DCMAKE_INSTALL_PREFIX=/usr $OPTS "-DCMAKE_C_FLAGS=-D_GNU_SOURCE -Wno-error=incompatible-pointer-types" 2>&1 | tee $W/cmake.log
grep -rn -E 'std=|GNU_SOURCE|POSIX_C|C_STANDARD|CMAKE_C_FLAGS|CMAKE_CXX_FLAGS' $W/src/yabause/CMakeLists.txt $W/src/yabause/src/CMakeLists.txt $W/src/yabause/src/android/CMakeLists.txt $W/src/yabause/src/android/app/CMakeLists.txt 2>/dev/null | head -60 || true
cp $W/src/yabause/src/CMakeLists.txt $W/srccmake.log; cp $W/src/yabause/CMakeLists.txt $W/topcmake.log
cmake --build $W/b -j"$(nproc)" -- -k > $W/build.log 2>&1 || { grep -n -E 'error|Error|undefined|\*\*\*' $W/build.log | head -60; tail -30 $W/build.log; exit 1; }
grep -n 'src/thimsy/.*warning' $W/build.log || true
DESTDIR=$W/inst cmake --install $W/b | tail -5
file $W/inst/usr/bin/yabasanshiro2; readelf -d $W/inst/usr/bin/yabasanshiro2 | grep NEEDED
