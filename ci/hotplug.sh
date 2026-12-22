# SCRATCH: SDL 2.32.10 and 3.4.22 with libudev-zero 1.0.5, as the image pairs them, and a uinput pad that joins late.
set -euo pipefail
W=/home/runner/hotplug; mkdir -p "$W"; HERE=$PWD/ci; cd "$W"
sudo modprobe uinput 2>/dev/null || { sudo apt-get update -q >/dev/null; sudo apt-get install -y -q "linux-modules-extra-$(uname -r)" >/dev/null || true; sudo modprobe uinput; }
ls -l /dev/uinput /dev/input || true
get() { curl -sSfL -o "$1" "$2"; echo "$3  $1" | sha256sum -c; mkdir -p "$4"; tar -xf "$1" -C "$4" --strip-components=1; }
curl -sSfL -o lz.tgz https://github.com/illiliti/libudev-zero/archive/refs/tags/1.0.5.tar.gz; mkdir lz; tar -xf lz.tgz -C lz --strip-components=1
make -C lz >/dev/null; make -C lz PREFIX="$W/u" install >/dev/null
sha() { awk -v f="$2" '$3==f{print $2}' "$HERE/../linux/package/$1"; }
V=2.32.10; get sdl2.tgz https://github.com/libsdl-org/SDL/releases/download/release-$V/SDL2-$V.tar.gz "$(sha thimsy-sdl2/$V/thimsy-sdl2.hash SDL2-$V.tar.gz)" sdl2
V=3.4.22; get sdl3.tgz https://github.com/libsdl-org/SDL/releases/download/release-$V/SDL3-$V.tar.gz "$(sha thimsy-sdl3/thimsy-sdl3.hash SDL3-$V.tar.gz)" sdl3
export PKG_CONFIG_PATH=$W/u/lib/pkgconfig CMAKE_PREFIX_PATH=$W/u C_INCLUDE_PATH=$W/u/include LIBRARY_PATH=$W/u/lib
for s in 2 3; do
  cmake -S sdl$s -B b$s -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$W/s$s" -DSDL_UNIX_CONSOLE_BUILD=ON \
    -DSDL_X11=OFF -DSDL_WAYLAND=OFF -DSDL_HIDAPI=OFF -DSDL_DBUS=OFF -DSDL_IBUS=OFF -DSDL_TESTS=OFF -DSDL_TEST=OFF \
    -DSDL_LIBUDEV=ON >b$s.log
  grep -iE 'udev|inotify' b$s.log b$s/include*/SDL_config*/SDL_config.h b$s/include*/build_config/SDL_build_config.h 2>/dev/null || true
  cmake --build b$s -j"$(nproc)" >/dev/null 2>&1; cmake --install b$s >/dev/null
done
gcc -O1 -Wall "$HERE/hotplug.c" -o t2 -I s2/include/SDL2 -L s2/lib -lSDL2 -Wl,-rpath,"$W/s2/lib"
gcc -O1 -Wall "$HERE/hotplug.c" -include SDL3/SDL.h -DSDL_h_ -o t3 -I s3/include -I s3/include/SDL3 -L s3/lib -lSDL3 -Wl,-rpath,"$W/s3/lib"
run() { echo "== SDL$1 $2 $3"; sudo env LD_LIBRARY_PATH="$W/u/lib" SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy $2 "./t$1" $3; }
bad=0
for s in 2 3; do
  sudo env LD_LIBRARY_PATH="$W/u/lib" LD_DEBUG=libs SDL_VIDEODRIVER=dummy ./t$s 2>&1 | grep -E 'init:.*udev' | sort -u || true
  for how in "" unlink; do
    run $s SDL_JOYSTICK_HIDAPI=0 "$how" && { echo "UNEXPECTED: heard without the setting"; bad=1; } || true
    run $s "SDL_JOYSTICK_HIDAPI=0 SDL_JOYSTICK_DISABLE_UDEV=1" "$how" || bad=1
  done
done
exit $bad
