. ci/env.sh
docker ps -q | xargs -r docker kill || true
sudo rm -rf "$THIMSY_WORK/dl/thimsy-src" "$THIMSY_WORK"/dl/*/git "$THIMSY_WORK/dl/pack-ins"
sudo chown -R "$(id -u):$(id -g)" "$THIMSY_WORK/dl" "$THIMSY_BUILD_DIR/ccache" || true
mkdir -p "$THIMSY_BUILD_DIR/ccache"
du -sh "$THIMSY_WORK/dl" "$THIMSY_BUILD_DIR/ccache"; df -h / | cat
