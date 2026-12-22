# SCRATCH: two more notices compiled into yabasanshiro2: base64.h and libchdr's dr_flac.h.
set -eu
W=/home/runner/lic; mkdir -p "$W/s" "$W/c"; HERE=$PWD; cd "$W"
F=yabasanshiro-src-1.20.55.tar.gz; R=5a642352731a5abb1322bf0749b0e1822ebb393a; C=libchdr-$R.tar.gz
curl -sSfL -o $F https://d1t36rsydvwkyk.cloudfront.net/$F
curl -sSfL -o $C https://github.com/devmiyax/libchdr/archive/$R/$C
awk -v f=$F -v c=$C '$3==f||$3==c{print $2"  "$3}' "$HERE/linux/package/yabasanshiro2/extra-downloads.hash" | sha256sum -c
tar -xf $F -C s --strip-components=1; tar -xf $C -C c --strip-components=1
cp -r s o; for p in $(grep -v '^#' "$HERE/tools/yabasanshiro2/patches/series" | awk '{print $1}'); do bash "$HERE/tools/yabasanshiro2/patches/$p" "$W/s" >/dev/null || echo "$p failed"; done
cmp s/yabause/src/base64.h o/yabause/src/base64.h && echo "base64.h: unpatched"
echo "=== base64.h"; tr -d '\r' <s/yabause/src/base64.h | head -40
echo "=== base64 users"; grep -rn 'base64' s/yabause/src --include=*.c --include=*.cpp --include=*.h --include=CMakeLists.txt | grep -v '/retro_arena/\|/vulkan/' | cut -c1-140 | head -20
ls s/yabause/src/base64*; for f in s/yabause/src/base64.c*; do echo "== $f"; tr -d '\r' <"$f" | head -32; done
echo "=== dr_flac head"; tr -d '\r' <c/include/dr_libs/dr_flac.h | head -12
echo "=== dr_flac tail"; tr -d '\r' <c/include/dr_libs/dr_flac.h | tail -50
echo "=== hashes"; (cd s; sha256sum yabause/src/base64.*); (cd c; sha256sum include/dr_libs/dr_flac.h)
