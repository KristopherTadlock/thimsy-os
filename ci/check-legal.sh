. ci/env.sh
L="$THIMSY_BUILD_DIR/output-$1/legal-info"
bad=0
cat "$L/manifest.csv"; echo
grep -q '^"seedlessds"' "$L/manifest.csv" || { echo "FAIL: seedlessds is not in the manifest"; bad=1; }
D=$(echo "$L"/licenses/seedlessds-*)
(cd "$D" && find . -type f -printf '%s %p\n' | sort -k2)
# Every licence file of the recipe, byte for byte what its hash says, and nothing besides.
grep '^sha256  .*  .*' linux/package/seedlessds/seedlessds.hash | grep -v 'tar\.' | sed 's/^sha256  //' >"$REPORT/licences.sha256"
(cd "$D" && sha256sum -c "$REPORT/licences.sha256") || bad=1
[ "$(find "$D" -type f | wc -l)" = "$(wc -l <"$REPORT/licences.sha256")" ] || { echo "FAIL: another number of licence files"; bad=1; }
find "$L/sources" -path '*seedlessds*' -type f -exec sha256sum {} +
for m in core/src core/third_party/lua/lua.h linux/third_party/imgui/imgui.cpp app/src/main/cpp/rcheevos/src/rc_client.c; do
  tar -tf "$L"/sources/seedlessds-*/seedlessds-*-git4.tar.gz >"$REPORT/tar.txt"; grep -q "/$m" "$REPORT/tar.txt" || { echo "FAIL: the source has no $m"; bad=1; }
done
grep -n 'No hash\|wrong hash' "$REPORT"/stage-*.log && bad=1
exit $bad
