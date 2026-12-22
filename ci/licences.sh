# SCRATCH: what the YabaSanshiro 2 tarball says about the third-party code its Linux build compiles.
set -euo pipefail
W=/home/runner/lic; mkdir -p "$W/s"; HERE=$PWD; cd "$W"
F=yabasanshiro-src-1.20.55.tar.gz
curl -sSfL -o $F https://d1t36rsydvwkyk.cloudfront.net/$F
awk -v f=$F '$3==f{print $2"  "$3}' "$HERE/linux/package/yabasanshiro2/extra-downloads.hash" | sha256sum -c
tar -xf $F -C s --strip-components=1; cd s
ls; find . -iname '*licen*' -o -iname '*copying*' -o -iname 'NOTICE*' | grep -v '/android/' | head -80
cd yabause/src
find musashi nanovg crt titan sound_hq sh2_dynarec_devmiyax -maxdepth 2 | sort | head -150
echo "=== files whose first 60 lines have no Yabause GPL notice"
for f in $(find . -maxdepth 3 \( -name '*.c' -o -name '*.cpp' -o -name '*.h' -o -name '*.s' -o -name '*.inc' -o -name '*.hpp' \) | grep -vE '^./(android|glfw|nx|qt|gtk|cocoa|dreamcast|psp|wii|windows|retro_arena|libretro|vulkan|xcode|ios|carbon|sdl|java|yui|tools|test)' | sort); do
  h=$(head -60 "$f" | tr -d '\r')
  grep -q "under the terms of the GNU General Public License" <<<"$h" || echo "$f: $(grep -m2 -iE 'copyright|licen|public domain' "$f" | tr -d '\r' | tr '\n' ' ' | cut -c1-160)"
done
for f in musashi/m68k.h musashi/m68kcpu.h musashi/readme.txt nanovg/nanovg.c nanovg/fontstash.h nanovg/nanovg_osdcore.c jsoncpp.cpp crt/crt_gl.c; do
  echo "=== $f"; sed -n 1,75p "$f" 2>/dev/null | cut -c1-160 || true; done
for f in nanovg/stb_truetype.h nanovg/stb_image.h; do echo "=== $f"; head -12 $f; grep -n -i -A22 'public domain\|LICENSE' $f | tail -60 | cut -c1-140; done
echo "=== hashes"; sha256sum musashi/* nanovg/* jsoncpp.cpp crt/* 2>/dev/null
