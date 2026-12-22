. ci/env.sh
SET=$1
cp "$THIMSY_WORK/images/$T/build.log" "$REPORT/build.log" || true
cp "$O/.config" "$REPORT/config.txt" || true
for p in $(sed -n "s/^$SET|//p" ci/sets); do
  d=$(ls "$O/build" 2>/dev/null | grep -E "^$p(-([0-9]|v[0-9]|vulkan-|[0-9a-f]{40}).*)?$" | head -1) || true; d="$O/build/$d"
  if [ -n "$d" ] && [ -e "$d/.stamp_installed" -o -e "$d/.stamp_target_installed" ]; then echo "BUILT  $p"; else echo "FAILED $p (${d##*/})"; fi
done | tee "$REPORT/result.txt"
for f in "$O"/per-package/*/target/usr/lib/libretro/*.so; do
  [ -f "$f" ] || continue
  n=${f#"$O"/per-package/}; case "$(basename "$f")" in *) ;; esac
  echo "$n $(stat -c %s "$f") $(readelf -h "$f" | sed -n 's/ *Machine: *//p') needs: $(readelf -d "$f" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' | tr '\n' ' ') retro_: $(readelf --dyn-syms -W "$f" | grep -c ' retro_')$(readelf -d "$f" | grep -E 'RPATH|RUNPATH' || true)"
done | tee "$REPORT/cores.txt"
sudo chmod -R a+rX "$O/build" "$THIMSY_WORK/dl" 2>/dev/null || true
python3 linux/tools/pin_hashes.py --check --dl "$THIMSY_WORK/dl" --build "$O/build" >"$REPORT/pin.txt" 2>&1 || true
tail -5 "$REPORT/pin.txt"
git diff linux/package linux/gpl >"$REPORT/hashes.diff" || true
wc -l "$REPORT/hashes.diff"
(cd "$THIMSY_WORK/dl" && find . -maxdepth 2 -type f ! -name '.*' ! -path './thimsy-src/*' -exec sha256sum {} + | sort -k2) >"$REPORT/dl.sha256" || true
python3 ci/needs.py "$O" $(sed -n "s/^$SET|//p" ci/sets) >"$REPORT/needs.txt" 2>&1 || true
cat "$REPORT/needs.txt"
