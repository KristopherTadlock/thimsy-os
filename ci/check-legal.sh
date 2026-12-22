. ci/env.sh
T=$1 L="$THIMSY_BUILD_DIR/output-$1/legal-info" bad=0
sudo chmod -R a+rX "$L"; exec > >(tee "$REPORT/legal.txt") 2>&1
cat "$L/manifest.csv"; echo
for p in seedlessds yabasanshiro2 joey64; do
  grep -q "^\"$p\"" "$L/manifest.csv" || { echo "FAIL: $p is not in the manifest"; bad=1; }
  echo "=== $p: sources"; find "$L/sources" -path "*/$p-*" -type f -printf '%s %f\n' | sort -k2
  echo "=== $p: $(find "$L/licenses" -path "*/$p-*" -type f | wc -l) licence files"
  # Each file the recipe names is there and not empty.
  sudo make -s -C "/build/output-$T" printvars VARS="${p^^}_LICENSE_FILES" THIMSY_GIT_SHA="$GITHUB_SHA" THIMSY_SRC_DIR=/dl/thimsy-src | sed 's/^[A-Z0-9_]*=//' | tr ' \t' '\n\n' | grep . >"$REPORT/$p.licences" || true
  n=0; while read -r f; do n=$((n + 1)); [ -s "$(echo "$L"/licenses/$p-*/"$f")" ] || { echo "FAIL: $p: $f is not in legal-info"; bad=1; }; done <"$REPORT/$p.licences"; echo "$n named"; [ "$n" -gt 0 ] || bad=1
done
[ "$(find "$L/sources" -path '*/joey64-*' -type f | wc -l)" -ge 3 ] || { echo "FAIL: Joey64's three source archives"; bad=1; }
if grep -an 'No hash\|wrong hash' "$REPORT/$T"-legal*.log; then bad=1; fi
[ $bad = 0 ] && echo "LEGAL-INFO PASSED"; exit $bad
