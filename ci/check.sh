. ci/env.sh
O="$THIMSY_BUILD_DIR/output-$1"
bad=0
fail() { echo "FAIL: $*"; bad=1; }
check_elf() { # PACKAGE FILE
  P="$O/per-package/$1/target" f="$P/$2"
  echo "=== $1: $2 ($(stat -c %s "$f") bytes)"
  readelf -h "$f" | grep -E 'Class|Type|Machine'
  readelf -h "$f" | grep -q AArch64 || fail "$2 is not aarch64"
  readelf -d "$f" | grep -E 'NEEDED|RPATH|RUNPATH' || true
  ! readelf -d "$f" | grep -E 'RPATH|RUNPATH' | grep -q '/build' || fail "$2 has an RPATH to the build folder"
  # Everything it needs, and what those need, inside this package's own target folder.
  seen=" " queue=$(readelf -d "$f" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p')
  while [ -n "$queue" ]; do
    set -- $queue; so=$1; shift; queue="$*"
    case "$seen" in *" $so "*) continue ;; esac
    seen="$seen$so "
    p=""
    for d in lib usr/lib usr/lib/thimsy; do [ -e "$P/$d/$so" ] && { p="$P/$d/$so"; break; }; done
    if [ -z "$p" ]; then fail "$so is not in the target folder"; continue; fi
    r=$(readelf -d "$p" | sed -n 's/.*(\(RPATH\|RUNPATH\)).*\[\(.*\)\]/\2/p')
    echo "  $so -> ${p#"$P"} ($(readelf -h "$p" | sed -n 's/ *Machine: *//p'))${r:+ runpath $r}"
    queue="$queue $(readelf -d "$p" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' | tr '\n' ' ')"
  done
  echo "  build folder names in the file: $(strings "$f" | grep -c '/build/' || true)"
}
check_elf seedlessds usr/bin/seedlessds
check_elf yabasanshiro2 usr/bin/yabasanshiro2
for so in "$O"/per-package/thimsy-sdl2/target/usr/lib/libSDL2-2.0.so.0; do
  readelf -d "$so" | grep -E 'RUNPATH|RPATH'
  [ "$(readelf -d "$so" | sed -n 's/.*(\(RPATH\|RUNPATH\)).*\[\(.*\)\]/\2/p')" = /usr/lib/thimsy ] || fail "SDL2's run path is not the hook's folder"
done
S="$O/per-package/seedlessds/target/usr/share/seedlessds"
(cd "$S" && find . -type f -printf '%s %p\n' | sort -k2)
[ "$(cat "$S/prefs-version")" = 111 ] || fail prefs-version
for f in game_database.xml config/LC_default.dat system/nds_bios_arm7_replacement.bin system/nds_bios_arm9_replacement.bin; do
  [ -s "$S/$f" ] || fail "$f is missing"
done
cmp <(cd "$S/shaders" && find . -type f | sort) \
  <(cd "$O"/build/seedlessds-*/app/src/main/assets/shaders && find . -type f | sort) || fail "the shaders differ"
echo '--- what each package installed'
grep -hE '^(seedlessds|yabasanshiro2),' "$O"/build/packages-file-list.txt "$O"/build/{seedlessds,yabasanshiro2}-*/.files-list*.txt 2>/dev/null | sort -u | head -100 || true
echo '--- under qemu: the programs load with the target folder'"'"'s own libraries'
sudo apt-get update -q >/dev/null; sudo apt-get install -y -q qemu-user-static >/dev/null
for p in seedlessds yabasanshiro2; do
  P="$O/per-package/$p/target"
  qemu-aarch64-static -cpu cortex-a53 -L "$P" "$P"/lib/ld-linux-aarch64.so.1 --library-path "$P/lib:$P/usr/lib:$P/usr/lib/thimsy" --list "$P/usr/bin/$p" || fail "$p does not load"
  HOME=/tmp/h-$p SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy timeout 60 qemu-aarch64-static -cpu cortex-a53 -L "$P" \
    -E LD_LIBRARY_PATH="$P/usr/lib/thimsy" "$P/usr/bin/$p" 2>&1 | head -20 || true
done
echo '--- thimsy-session has the pads'"'"' variable'
T=$O/per-package/thimsy-session/target/usr/libexec/thimsy/session; file "$T"
grep -aoq SDL_JOYSTICK_DISABLE_UDEV "$T" && echo "SDL_JOYSTICK_DISABLE_UDEV is in it" || { fail "thimsy-session does not name SDL_JOYSTICK_DISABLE_UDEV"; grep -ac SDL_JOYSTICK_HIDAPI "$T" || true; }
grep -h 'SDL_USE_LIBUDEV\|SDL_UDEV_DYNAMIC\|HAVE_INOTIFY' "$O"/build/thimsy-sdl2-*/buildroot-build/include*/SDL2/SDL_config.h "$O"/build/thimsy-sdl2-*/buildroot-build/include*/SDL_config.h 2>/dev/null | sort -u || true
echo '--- the project files each yabasanshiro2 object was made from, without the GPL notice'
set +e +o pipefail
Y=$(echo "$O"/build/yabasanshiro2-*); find "$Y" -name '*.o.d' | wc -l
find "$Y/yabause/src" -name '*.o.d' | head -1; D=$(find "$Y/yabause/src" -name 'nanovg.c.o.d'); head -5 "$D" || true
# A dependency file's paths are absolute (in the container) or relative to the CMake folder.
find "$Y/yabause/src" -name '*.o.d' -exec cat {} + | tr ' \\' '\n\n' | grep -E '\.(c|cpp|h|hpp|inc|s)$' | grep -v '^/build/.*/sysroot\|^/usr\|/host/' | sort -u >"$REPORT/yaba-sources.txt" || true; wc -l <"$REPORT/yaba-sources.txt"
sed 's|.*/yabause/||; s|^\.\./||' "$REPORT/yaba-sources.txt" | sort -u | while read -r f; do p=$Y/yabause/$f; [ -f "$p" ] || p=$Y/yabause/src/$f; [ -f "$p" ] || { echo "? $f"; continue; }
  head -60 "$p" | grep -q 'terms of the GNU General Public License' || echo "$f: $(grep -a -m1 -iE 'copyright|public domain|licen' "$p" | tr -d '\r' | cut -c1-110)"; done || true
echo '--- abort traps (brk) in seedlessds:'
OD=$(ls "$O"/per-package/seedlessds/host/bin/aarch64-*-objdump | head -1)
"$OD" -d "$O/per-package/seedlessds/target/usr/bin/seedlessds" | grep -E "\sbrk\s" | sort | awk '{print $3,$4}' | sort | uniq -c || true
exit $bad
