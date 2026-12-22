# The SeedlessDS source alone, through linux/build.sh --fetch and Buildroot's own download step.
. ci/env.sh
sed -i 's/ source \$extract >/ seedlessds-extract >/' linux/build.sh
grep -q ' seedlessds-extract >' linux/build.sh
# The slow asset steps are not needed for a source download.
linux/build.sh --fetch thimsy_v8_0_release || { tail -200 "$THIMSY_WORK/images/thimsy_v8_0_release/fetch.log"; exit 1; }
git diff linux/package/seedlessds
find "$THIMSY_WORK/dl/seedlessds" -maxdepth 1 -type f -exec sha256sum {} +
D=$(echo "$THIMSY_BUILD_DIR"/output-thimsy_v8_0_release-fetch/build/seedlessds-*)
ls "$D" "$D/core" "$D/core/third_party/lua" "$D/app/src/main/cpp/rcheevos" | head -120
tar -tvf "$THIMSY_WORK"/dl/seedlessds/seedlessds-*-git4.tar.gz | head -5
