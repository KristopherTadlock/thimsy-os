. ci/env.sh
L="$THIMSY_BUILD_DIR/output-$1/legal-info"
bad=0
cat "$L/manifest.csv"; echo
for p in ${2:-seedlessds yabasanshiro2}; do
  echo "=== $p"
  find "$L" -path "*$p*" -type f | sed "s|$L/||" | sort | xargs -I{} ls -l "$L/{}" | awk '{print $5, $9}' | sed "s|$L/||"
  grep -q "^\"$p\"" "$L/manifest.csv" || { echo "FAIL: $p is not in the manifest"; bad=1; }
done
for f in yabause/src/musashi/readme.txt yabause/src/nanovg/nanovg.h yabause/src/nanovg/fontstash.h yabause/src/nanovg/stb_image.h yabause/src/nanovg/stb_truetype.h thimsy-tools/linux/Roboto-LICENSE.txt yabause/src/json/json-forwards.h yabause/src/crt/README.md yabause/src/shaders/FXAA_DefaultES.h yabause/src/profile.h yabause/src/base64.h libchdr-src/include/dr_libs/dr_flac.h; do
  [ -s "$(echo "$L"/licenses/yabasanshiro2-*/$f)" ] || { echo "FAIL: $f is not in legal-info"; bad=1; }
done
grep -n 'No hash\|wrong hash' "$REPORT"/stage-*.log && bad=1
cat "$L/README" | tail -30 || true
exit $bad
