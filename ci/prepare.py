# SCRATCH changes to linux/build.sh: pack-in games may be missing, and downloads whose hashes still
# wait (tools/pin_hashes.py --placeholders) are taken, as --fetch takes them.
p = "linux/build.sh"
t = open(p).read()
def sub(a, b):
    global t
    assert t.count(a) == 1, (a, t.count(a))
    t = t.replace(a, b)
sub('die 1 "the pack-in games could not be built (scripts/bundled_roms.py)"',
    '{ say "SCRATCH: no pack-in games"; tar -cf "$packins/out.tar" -T /dev/null; }')
sub('''  if [ "$FETCH" = 1 ]; then
    # This run only (BUILD-4)''', '''  if true; then
    # This run only (BUILD-4)''')
sub('''  grep -qx "BR2_DOWNLOAD_FORCE_CHECK_HASHES=y" "$O/.config" ||
    {''', '''  nocheck="$(python3 /thimsy/tools/pin_hashes.py --placeholders --config "$O/.config" | awk "\\$2 == \\"download\\" { printf \\" %s\\", \\$3 }")"
  true ||
    {''')
sub('''  make -C "$B" O="$O" THIMSY_GIT_SHA="$THIMSY_GIT_SHA" THIMSY_SRC_DIR=/dl/thimsy-src \\
    ${SS''', '''  make -C "$B" O="$O" THIMSY_GIT_SHA="$THIMSY_GIT_SHA" THIMSY_SRC_DIR=/dl/thimsy-src \\
    THIMSY_FETCH_NO_CHECK_HASH_FOR="$nocheck" \\
    ${SS''')
import os
if os.environ.get("BROWSER"):
    # The runner died under WebKit: the container is held to less than the runner has, with swap.
    sub('docker run --rm --platform "$PLATFORM" ', 'docker run --rm --memory=13g --memory-swap=33g --platform "$PLATFORM" ')
    k = 'THIMSY_FETCH_NO_CHECK_HASH_FOR="$nocheck" \\\n    ${SS'
    sub(k, 'BR2_JLEVEL=4 ' + k)
open(p, "w").write(t)
