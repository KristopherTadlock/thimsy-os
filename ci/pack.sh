. ci/env.sh
docker ps -q | xargs -r docker kill || true
cd "$THIMSY_WORK"
# Build folders are not needed again: the stamps and the per-package folders are.
sudo find build/output-$T/build -mindepth 2 -maxdepth 2 ! -name '.stamp_*' ! -name '.files-list*' ! -name '.applied*' -exec rm -rf {} + || true
sudo du -sh build/output-$T build/buildroot-* dl | cat
sudo tar -I 'zstd -T0 -3' -cf /home/runner/tree-$1.tar.zst build/buildroot-* build/output-$T dl/buildroot-*
sudo chown "$(id -u)" /home/runner/tree-$1.tar.zst; ls -l /home/runner/tree-$1.tar.zst
