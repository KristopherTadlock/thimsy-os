. ci/env.sh
O="$THIMSY_BUILD_DIR/output-$1"
P="$O/per-package/seedlessds/target" f="$O/per-package/seedlessds/target/usr/bin/seedlessds"
bad=0
fail() { echo "FAIL: $*"; bad=1; }
echo "=== seedlessds ($(stat -c %s "$f") bytes)"
readelf -h "$f" | grep -E 'Class|Type|Machine'
readelf -h "$f" | grep -q AArch64 || fail "not aarch64"
readelf -d "$f" | grep -E 'NEEDED|RPATH|RUNPATH' || true
readelf -d "$f" | grep -qE 'RPATH|RUNPATH' && fail "seedlessds has a run path"
# Everything it needs, and what those need, inside this package's own target folder.
seen=" " queue=$(readelf -d "$f" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p')
while [ -n "$queue" ]; do
  set -- $queue; so=$1; shift; queue="$*"
  case "$seen" in *" $so "*) continue ;; esac
  seen="$seen$so "; p=""
  for d in lib usr/lib usr/lib/thimsy; do [ -e "$P/$d/$so" ] && { p="$P/$d/$so"; break; }; done
  if [ -z "$p" ]; then fail "$so is not in the target folder"; continue; fi
  r=$(readelf -d "$p" | sed -n 's/.*(\(RPATH\|RUNPATH\)).*\[\(.*\)\]/\2/p')
  case "$r" in ""|/usr/lib/thimsy) ;; *) fail "$so has the run path $r" ;; esac
  echo "  $so -> ${p#"$P"} ($(readelf -h "$p" | sed -n 's/ *Machine: *//p'))${r:+ runpath $r}"
  queue="$queue $(readelf -d "$p" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' | tr '\n' ' ')"
done
for so in libcurl.so.4 libSDL2-2.0.so.0 libGLESv2.so.2 libssl.so.3; do case "$seen" in *" $so "*) ;; *) fail "$so is not among them" ;; esac; done
echo "build folder names in the program: $(strings "$f" | grep -c '/build/' || true)"
strings "$f" | grep -E '^/usr/share/(fonts|seedlessds)' | sort -u
strings "$f" | grep -qx /usr/share/fonts/thimsy/NotoSansCJK-Regular.ttc || fail "the CJK font's name"
S="$P/usr/share/seedlessds"
echo '--- installed files'
(cd "$S" && find . -type f -printf '%s %p\n' | sort -k2)
[ "$(cat "$S/prefs-version")" = 111 ] || fail prefs-version
B=$(echo "$O"/build/seedlessds-*)
# The fork's own list of what is installed, both ways; the shaders are the assets' folder.
cat "$B"/linux/tests/installed.d/* | grep '^\./usr' | grep -v '/shaders/' | sort -u >"$REPORT/wanted.txt"
(cd "$P" && find ./usr/share/seedlessds ./usr/bin/seedlessds -type f | grep -v '/shaders/' | sort -u) >"$REPORT/got.txt"
diff "$REPORT/wanted.txt" "$REPORT/got.txt" || fail "other files than linux/tests/installed.d names"
(cd "$P" && find ./usr/share/seedlessds ./usr/bin/seedlessds -type f -size 0) | grep . && fail "an empty file"
diff -r "$B/app/src/main/assets/shaders" "$S/shaders" || fail "the shaders differ"
echo '--- fonts'
python3 -I ci/fonts.py "$S/fonts" || fail "the fonts"
# thimsy-fonts waits for noto-emoji's hash, so its CJK archive is taken here, by the recipe's own hash.
F=linux/package/thimsy-fonts/thimsy-fonts; v=$(sed -n 's/^THIMSY_FONTS_NOTO_CJK_VERSION = //p' $F.mk)
curl -sSfL -o /tmp/cjk.zip "https://github.com/notofonts/noto-cjk/releases/download/Sans$v/03_NotoSansCJK-OTC.zip"
echo "$(sed -n 's/^sha256  \(.*\)  03_NotoSansCJK-OTC.zip$/\1/p' $F.hash)  /tmp/cjk.zip" | sha256sum -c || fail "the CJK archive's hash"
mkdir -p /tmp/cjk && unzip -qo /tmp/cjk.zip -d /tmp/cjk && python3 -I ci/fonts.py "$(find /tmp/cjk -name NotoSansCJK-Regular.ttc | head -1)" || fail "the CJK font"
echo '--- TLS'
grep -E 'BR2_PACKAGE_(LIBCURL|LIBCURL_OPENSSL|CA_CERTIFICATES|THIMSY_FONTS|SEEDLESSDS)=' "$O/.config"
[ "$(grep -cE 'BR2_PACKAGE_(LIBCURL|LIBCURL_OPENSSL|CA_CERTIFICATES|THIMSY_FONTS|SEEDLESSDS)=y' "$O/.config")" = 5 ] || fail "the configuration"
strings "$P"/usr/lib/libcurl.so.4 | grep -E '^/etc/ssl' || fail "libcurl has no folder of certificates"
C="$O/per-package/ca-certificates/target"; ls "$C/etc/ssl/certs" | wc -l; [ -s "$C/etc/ssl/certs/ca-certificates.crt" ] || fail "no certificates"
echo '--- under qemu: the program loads with the target folder'"'"'s own libraries and starts'
sudo apt-get update -q >/dev/null; sudo apt-get install -y -q qemu-user-static >/dev/null
qemu-aarch64-static -cpu cortex-a53 -L "$P" "$P"/lib/ld-linux-aarch64.so.1 --library-path "$P/lib:$P/usr/lib:$P/usr/lib/thimsy" --list "$f" || fail "does not load"
run() { echo "\$ seedlessds $*"; rc=0; HOME=/tmp/h SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy timeout 60 qemu-aarch64-static -cpu cortex-a53 -L "$P" \
  -E LD_LIBRARY_PATH="$P/usr/lib/thimsy" "$f" "$@" >/tmp/out.txt 2>&1 || rc=$?; head -20 /tmp/out.txt; echo "exit $rc"; [ $rc -lt 126 ] || fail "it ended by a signal or was not there"; }
run
head -c 4096 /dev/zero >/tmp/none.nds; run /tmp/none.nds
find /tmp/h -type f 2>/dev/null | head -40 || true
exit $bad
