# SCRATCH: licence texts inside the YabaSanshiro 2 tarball's compiled sources.
set -euo pipefail
W=/home/runner/lic; mkdir -p "$W/s"; HERE=$PWD; cd "$W"
F=yabasanshiro-src-1.20.55.tar.gz
curl -sSfL -o $F https://d1t36rsydvwkyk.cloudfront.net/$F
awk -v f=$F '$3==f{print $2"  "$3}' "$HERE/linux/package/yabasanshiro2/extra-downloads.hash" | sha256sum -c
tar -xf $F -C s --strip-components=1; cd s/yabause/src
show() { echo "=== $1"; tr -d '\r' <"$1" | sed -n "$2" | cut -c1-200; }
show profile.c 1,45p; show profile.h 1,40p; show sh2d.c 1,30p; show sh2iasm.c 1,30p; show base64.h 1,40p; show about.h 1,15p; show state_save.cpp 1,20p
show crt/README.md 1,120p
echo "=== crt_shaders.h"; tr -d '\r' <crt/crt_shaders.h | grep -n -i -B3 -A28 'copyright\|public domain\|licen' | cut -c1-150 | head -260
ls -R crt/shaders; grep -rn -i 'copyright\|public domain\|licen' crt/shaders | cut -c1-200 | head -30
show shaders/FXAA_DefaultES.h 1,60p; ls shaders; grep -rln -i 'copyright' shaders
show nanovg/Roboto-Regular.h 1,3p; grep -c . nanovg/Roboto-Regular.h
echo "=== includes"; grep -rn '#include' nanovg/*.c nanovg/*.h ygles.c yglshaderes.c vidogl.c crt/*.c osdcore.c | grep -i 'nanovg\|stb\|font\|roboto\|fxaa\|shader\|json\|base64\|glext' | cut -c1-160
grep -rn 'base64.h\|glext.h\|profile.h\|glew' --include=*.c --include=*.cpp --include=*.h . | grep include | grep -v '^./\(vulkan\|retro_arena\|webinterface\|gllibs\)' | cut -c1-140 | head -40
grep -n 'STB_IMAGE_IMPL\|STB_TRUETYPE_IMPL\|FONTSTASH_IMPL\|NVG_NO_STB' -r nanovg nanovg/../*.c | head
grep -rn -i "strings\|fxaa" CMakeLists.txt | head
echo "=== tails"; tail -50 nanovg/stb_truetype.h | cut -c1-120
