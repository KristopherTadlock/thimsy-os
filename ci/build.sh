. ci/env.sh
T=$1
mkdir -p "$THIMSY_BUILD_DIR/ccache"
[ -f "$THIMSY_BUILD_DIR/ccache/ccache.conf" ] || printf 'max_size = 2.5G\ncompression = true\ncompression_level = 5\n' >"$THIMSY_BUILD_DIR/ccache/ccache.conf"
L="$THIMSY_WORK/images/$T/build.log"
n=0
stage() {
  n=$((n + 1)); local s=$SECONDS rc=0
  echo "::group::make $*"
  linux/build.sh "$T" "$@" || rc=$?
  echo "::endgroup::"
  cp "$L" "$REPORT/stage-$n.log" 2>/dev/null || true
  echo "make $*: exit $rc, $((SECONDS - s)) s; $(df -h / | awk 'NR==2{print $4}') free"
  if [ $rc != 0 ]; then
    grep -nE 'error:|Error [0-9]|ERROR|undefined reference|No rule' "$L" | head -60 || true
    tail -150 "$L"
    return $rc
  fi
}
IFS='|' read -ra all <ci/stages
bad=0
for s in "${all[@]}"; do
  # shellcheck disable=SC2086
  stage $s && continue
  bad=1
  # The two programs do not need each other: one's failure still lets the other build.
  case $s in *seedlessds*|*thimsy-session*) ;; *) break ;; esac
done
echo "Kconfig loops reported: $(cat "$REPORT"/stage-*.log | grep -c 'recursive dependency detected' || true)"
cp "$THIMSY_BUILD_DIR/output-$T/.config" "$REPORT/config.txt"
if [ -x "$THIMSY_BUILD_DIR/output-$T/per-package/yabasanshiro2/target/usr/bin/yabasanshiro2" ]; then
  bash ci/check.sh "$T" || bad=1
  stage legal-info-clean legal-info-prepare seedlessds-legal-info yabasanshiro2-legal-info
  bash ci/check-legal.sh "$T" || bad=1
fi
grep -q "yabasanshiro2-legal-info" ci/stages && { bash ci/check-legal.sh "$T" yabasanshiro2 || bad=1; }
exit $bad
