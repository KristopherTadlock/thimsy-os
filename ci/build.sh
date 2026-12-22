# build.sh TARGET SET...: linux/build.sh once per line of ci/sets/SET.
. ci/env.sh
T=$1; shift
[ -d work/nano-base ] || python3 tools/nano-tree/nano_tree.py fetch
[ -f "$THIMSY_BUILD_DIR/ccache/ccache.conf" ] || printf 'max_size = 3G\ncompression = true\ncompression_level = 5\n' | sudo tee "$THIMSY_BUILD_DIR/ccache/ccache.conf" >/dev/null
L="$THIMSY_WORK/images/$T/build.log"
stage() {
  local s=$SECONDS rc=0 try n; n=$(printf '%s' "$1" | tr -c 'a-z0-9-' _)
  # A -source stage is a download: a slow server is asked again.
  for try in 1 2 3 4 5 6 7 8; do
    rc=0
    echo "::group::make $*"
    ( while sleep 300; do echo "$(date +%T) $(grep -a '>>>' "$L" 2>/dev/null | tail -1) $(df -h / | awk 'NR==2{print $4}') free"; done ) & w=$!
    linux/build.sh "$T" "$@" || rc=$?
    pkill -P $w || true; kill $w 2>/dev/null || true
    echo "::endgroup::"
    case "$1" in *-source) [ $rc = 0 ] && break; sleep 60 ;; *) break ;; esac
  done
  cp "$L" "$REPORT/$T-$n.log" 2>/dev/null || true
  echo "RESULT $T: make $*: exit $rc, $((SECONDS - s)) s; $(df -h / | awk 'NR==2{print $4}') free"
  [ $rc = 0 ] || { grep -anE 'error:|Error [0-9]|ERROR|undefined reference|No rule|No hash' "$L" | head -60 || true; tail -150 "$L"; }
  return $rc
}
bad=0
for set in "$@"; do
  while read -r line; do
    [ -n "$line" ] || continue
    # shellcheck disable=SC2086
    if ! stage $line </dev/null; then
      bad=1
      # The programs do not need each other; everything before them does.
      [ "$set" = programs ] || exit 1
    fi
  done <"ci/sets/$set"
done
cp "$THIMSY_BUILD_DIR/output-$T/.config" "$REPORT/config-$T.txt" || true
exit $bad
