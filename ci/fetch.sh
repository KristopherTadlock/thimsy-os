. ci/env.sh
T=thimsy_v8_0
echo '--- pack-in downloads this runner cannot take'
grep -ohE 'https?://[^ |"]+' mods/bundled-roms.txt mods/pack-in-media.txt | sort -u | while read -r u; do
  c=$(curl -sSL -o /dev/null -r 0-99 -w '%{http_code}' --max-time 60 "$u" 2>/dev/null || true)
  case "$c" in 2*) ;; *) echo "$c $u" ;; esac
done | tee "$REPORT/packins-refused.txt" | head -60
rc=0
linux/build.sh --fetch $T 2>&1 | tee "$REPORT/build.sh.txt" || rc=$?
cp "$THIMSY_WORK/images/$T/fetch.log" "$REPORT/fetch-1.log" || true
echo "unmodified linux/build.sh --fetch $T: exit $rc"
if [ $rc != 0 ]; then
  echo '--- again, going on past each failure'
  sed -i 's/^    make -C "\$B" O="\$O" THIMSY_GIT_SHA/    make -k -C "$B" O="$O" THIMSY_GIT_SHA/; s/{ tail -40 "\/images\/$LOG_NAME" >&2; exit 1; }$/true/' linux/build.sh
  git diff linux/build.sh
  linux/build.sh --fetch $T || true
  cp "$THIMSY_WORK/images/$T/fetch.log" "$REPORT/fetch-2.log" || true
  grep -nE '\*\*\*|ERROR|No hash found' "$REPORT/fetch-2.log" | head -100 || true
fi
python3 linux/tools/pin_hashes.py --check --dl "$THIMSY_WORK/dl" --build "$THIMSY_BUILD_DIR/output-$T-fetch/build" || true
git diff linux/package linux/gpl | tee "$REPORT/hashes.diff"
echo '--- still waiting'
python3 linux/tools/pin_hashes.py --placeholders --config "$THIMSY_BUILD_DIR/output-$T-fetch/.config" | tee "$REPORT/waiting.txt"
echo '--- downloads'
(cd "$THIMSY_WORK/dl" && find . -maxdepth 2 -type f ! -name '.*' ! -path './thimsy-src/*' -exec sha256sum {} + | sort -k2) | tee "$REPORT/dl.sha256"
du -sh "$THIMSY_WORK/dl"; df -h / | cat
exit $rc
