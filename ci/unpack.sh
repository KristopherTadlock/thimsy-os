. ci/env.sh
sudo tar -I zstd -xf /home/runner/tree-$1.tar.zst -C "$THIMSY_WORK"
sudo rm /home/runner/tree-$1.tar.zst
sudo chown "$(id -u):$(id -g)" "$THIMSY_WORK" "$THIMSY_WORK/build" "$THIMSY_WORK/dl"
sudo du -sh "$THIMSY_WORK" | cat; df -h / | cat
