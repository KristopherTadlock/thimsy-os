set -euo pipefail
W=/tmp/yaba; mkdir -p $W/dl $W/src
R=$PWD; P=$R/linux/package/yabasanshiro2
SHA=$(git rev-parse HEAD)
cd $W/dl
curl -fsSL --retry 3 -O https://d1t36rsydvwkyk.cloudfront.net/yabasanshiro-src-1.20.55.tar.gz
L=5a642352731a5abb1322bf0749b0e1822ebb393a
curl -fsSL --retry 3 -o libchdr-$L.tar.gz https://github.com/devmiyax/libchdr/archive/$L/libchdr-$L.tar.gz
grep -E 'tar\.gz$' $P/extra-downloads.hash | awk '{print $2"  "$3}' | sha256sum -c
git -C $R archive --format=tar --prefix=yabasanshiro2-$SHA/ HEAD:tools/yabasanshiro2 | gzip -n > yabasanshiro2-$SHA.tar.gz
tar -xzf yabasanshiro-src-1.20.55.tar.gz -C $W/src --strip-components=1
cat > $W/recipe.mk <<MK
SED := /bin/sed -i -e
cmake-package :=
TARGET_CFLAGS := -O2 -g0
TARGET_CXXFLAGS := -O2 -g0
THIMSY_GIT_SHA := $SHA
DL_DIR := $W/dl
include $P/yabasanshiro2.mk
YABASANSHIRO2_DL_DIR := $W/dl
$W/src/.stamp_patched:
	\$(YABASANSHIRO2_APPLY_THIMSY_FORK)
opts:
	@echo '\$(YABASANSHIRO2_CONF_OPTS)'
MK
make -s -f $W/recipe.mk $W/src/.stamp_patched 2>&1 | tee $W/apply.log
grep -c 'Thimsy (0012)' $W/src/yabause/src/android/app/src/main/java/org/uoyabause/android/Yabause.kt
ls $W/src/yabause/src/thimsy
awk '$3 !~ /tar\.gz$/ && $1=="sha256" {print $2"  "$3}' $P/extra-downloads.hash | (cd $W/src && sha256sum -c)
