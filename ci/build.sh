. ci/env.sh
SET=$1
PK=$(sed -n "s/^$SET|//p" ci/sets)
[ -n "$PK" ]
[ -d work/nano-base ] || python3 tools/nano-tree/nano_tree.py fetch
python3 ci/prepare.py
git diff linux/build.sh | cat
s=$SECONDS rc=0
linux/build.sh "$T" -k $PK || rc=$?
echo "make -k $PK: exit $rc, $((SECONDS - s)) s"; df -h / | cat
if [ "$rc" != 0 ]; then
  echo "=== recipe failures"; grep -nE '\*\*\* |^make.*Error' "$THIMSY_WORK/images/$T/build.log" | head -80
fi
exit $rc
