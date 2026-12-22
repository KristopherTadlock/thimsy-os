. ci/env.sh
L="$THIMSY_BUILD_DIR/output-$1/legal-info"
bad=0
cat "$L/manifest.csv"; echo
for p in seedlessds yabasanshiro2; do
  echo "=== $p"
  find "$L" -path "*$p*" -type f | sed "s|$L/||" | sort | xargs -I{} ls -l "$L/{}" | awk '{print $5, $9}' | sed "s|$L/||"
  grep -q "^\"$p\"" "$L/manifest.csv" || { echo "FAIL: $p is not in the manifest"; bad=1; }
done
cat "$L/README" | tail -30 || true
exit $bad
