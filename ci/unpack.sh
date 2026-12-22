. ci/env.sh
f=/home/runner/$1.tar.zst
[ -f "$f" ] || { echo "no $f: a cold build"; exit 0; }
sudo tar -I zstd -xf "$f" -C "$THIMSY_WORK"; sudo rm "$f"
sudo chown "$(id -u):$(id -g)" "$THIMSY_WORK" "$THIMSY_BUILD_DIR" "$THIMSY_WORK/dl"
sudo du -sh "$THIMSY_WORK" | cat; df -h / | cat
