cd /tmp/yaba/src/yabause/src
for f in m68kcpu:musashi/m68kcpu.h scsp:scsp.cpp vidogl:vidogl.c ygles:ygles.c yglshaderes:yglshaderes.c sndsdl:sndsdl.c cmake:CMakeLists.txt peripheral:peripheral.c yabause:yabause.c osdcore:osdcore.c vdp2:vdp2.c; do cp ${f#*:} /tmp/yaba/src-${f%%:*}.log; done
grep -rn "Vdp1MaskSpritePixel\|Vdp1GetSpritePixelInfo" *.c *.h | head -20
