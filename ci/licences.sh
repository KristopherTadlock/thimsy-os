# SCRATCH: licence texts inside the YabaSanshiro 2 tarball's compiled sources.
set -eu
W=/home/runner/lic; mkdir -p "$W/s"; HERE=$PWD; cd "$W"
F=yabasanshiro-src-1.20.55.tar.gz
curl -sSfL -o $F https://d1t36rsydvwkyk.cloudfront.net/$F
awk -v f=$F '$3==f{print $2"  "$3}' "$HERE/linux/package/yabasanshiro2/extra-downloads.hash" | sha256sum -c
tar -xf $F -C s --strip-components=1
cp -r s o; for p in $(grep -v '^#' "$HERE/tools/yabasanshiro2/patches/series" | awk '{print $1}'); do bash "$HERE/tools/yabasanshiro2/patches/$p" "$W/s" >/dev/null || echo "$p failed"; done
cd s/yabause/src
show() { echo "=== $1"; tr -d '\r' <"$1" | sed -n "$2" | cut -c1-200; }
echo "=== newpixie"; tr -d '\r' <crt/crt_shaders.h | grep -n -i 'gustavsson\|lottes\|public domain' | cut -c1-150 | sort -u -k2 | head -40
ls -R crt/shaders
show shaders/FXAA_DefaultES.h 1,70p; ls shaders; grep -rln -i 'copyright' shaders
show nanovg/Roboto-Regular.h 1,3p
python3 - <<'P'
import re,struct
for f in ("Regular","Bold"):
    t=open("nanovg/Roboto-%s.h"%f,encoding="latin-1").read()
    b=bytes(int(x,16) for x in re.findall(r"0x([0-9a-fA-F]{1,2})\b",t))
    print(f,len(b),b[:4])
    n=struct.unpack(">H",b[4:6])[0]
    for i in range(n):
        tag,_,o,l=struct.unpack(">4sIII",b[12+16*i:28+16*i])
        if tag==b"name":
            _,c,so=struct.unpack(">HHH",b[o:o+6])
            for k in range(c):
                p,e,la,ni,ln,of=struct.unpack(">6H",b[o+6+12*k:o+18+12*k])
                s=b[o+so+of:o+so+of+ln]
                if ni in (0,3,5,7,13,14): print("  ",p,ni,s.decode("utf-16-be" if p==3 else "latin-1","replace")[:150])
P
echo "=== includes"; grep -rnE '#include' nanovg/*.c nanovg/*.h ygles.c yglshaderes.c vidogl.c crt/*.c osdcore.c ygl.h | grep -i 'nanovg\|stb\|font\|roboto\|fxaa\|shader\|json\|base64\|glext' | cut -c1-160
grep -rnE 'include.*(base64\.h|glext\.h|profile\.h|glew|json/|about\.h|picojson)' --include=*.c --include=*.cpp --include=*.h . | grep -v '^./\(vulkan\|retro_arena\|webinterface\|gllibs\)' | cut -c1-140 | head -40
echo "=== json"; sed -n 1,75p json/json-forwards.h; wc -c json/*.h jsoncpp.cpp nanovg/*.h musashi/* shaders/FXAA* crt/README.md
echo "=== tails"; tail -45 nanovg/stb_truetype.h | cut -c1-120; grep -n -i -A8 '^ *LICENSE\|^// LICENSE' nanovg/stb_image.h nanovg/stb_truetype.h
echo "=== hashes"; for f in musashi/readme.txt musashi/m68k.h musashi/m68kcpu.h nanovg/*.h json/*.h jsoncpp.cpp crt/README.md shaders/FXAA_DefaultES.h profile.h profile.c; do sha256sum "$f"; cmp "$f" "$W/o/yabause/src/$f"; done
true
