set -euo pipefail
W=/tmp/yaba
OPTS=$(make -s -f $W/recipe.mk opts); echo "$OPTS"
cmake -S $W/src/yabause -B $W/b -DCMAKE_C_COMPILER=gcc-14 -DCMAKE_CXX_COMPILER=g++-14 \
  -DCMAKE_INSTALL_PREFIX=/usr $OPTS 2>&1 | tee $W/cmake.log
cmake --build $W/b -j"$(nproc)" > $W/build.log 2>&1 || { grep -n -E 'error|Error|undefined|\*\*\*' $W/build.log | head -60; tail -30 $W/build.log; exit 1; }
grep -n 'src/thimsy/.*warning' $W/build.log || true
DESTDIR=$W/inst cmake --install $W/b | tail -5
file $W/inst/usr/bin/yabasanshiro2; readelf -d $W/inst/usr/bin/yabasanshiro2 | grep NEEDED
