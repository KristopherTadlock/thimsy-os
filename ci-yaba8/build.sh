set -euo pipefail
W=/tmp/yaba
OPTS=$(make -s -f $W/recipe.mk opts); echo "$OPTS"
# As the image: no desktop OpenGL to find.
sudo mv /usr/include/GL /usr/include/GL.hidden
for f in /usr/lib/aarch64-linux-gnu/lib{GL,OpenGL,GLX}.so; do [ -e $f ] && sudo mv $f $f.hidden || true; done
cat > $W/tc.cmake <<'TC'
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_C_COMPILER /usr/bin/gcc-14)
set(CMAKE_CXX_COMPILER /usr/bin/g++-14)
TC
# Buildroot's own arguments come first, the recipe's after them.
eval cmake -S $W/src/yabause -B $W/b -DCMAKE_TOOLCHAIN_FILE=$W/tc.cmake -DCMAKE_INSTALL_PREFIX=/usr \
  -DBUILD_DOC=OFF -DBUILD_TESTING=OFF -DBUILD_SHARED_LIBS=ON "$OPTS" 2>&1 | tee $W/cmake.log
cmake --build $W/b -j"$(nproc)" -- -k > $W/build.log 2>&1 || { grep -n -E 'error|undefined|\*\*\*' $W/build.log | head -80; tail -30 $W/build.log; exit 1; }
grep -n 'src/thimsy/.*warning' $W/build.log || true
cat $(find $W/b -path "*libchdr-build*" -name CMakeCCompiler.cmake) | grep "set(CMAKE_C_COMPILER "
DESTDIR=$W/inst cmake --install $W/b
file $W/inst/usr/bin/yabasanshiro2; readelf -d $W/inst/usr/bin/yabasanshiro2 | grep NEEDED
find $W/inst -type f | head -30
