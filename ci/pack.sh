# pack.sh tree|ccache
. ci/env.sh
docker ps -q | xargs -r docker kill || true
cd "$THIMSY_WORK"
case $1 in
ccache)
  sudo rm -rf dl/thimsy-src dl/*/git dl/pack-ins
  sudo du -sh build/ccache dl | cat
  sudo tar -I 'zstd -T0 -1' -cf /home/runner/ccache.tar.zst build/ccache dl ;;
tree)
  # The build folders are not needed again: the stamps and the per-package folders are.
  sudo find build/output-*/build -mindepth 2 -maxdepth 2 ! -name '.stamp_*' ! -name '.files-list*' ! -name '.applied*' -exec rm -rf {} + || true
  sudo du -sh build/output-* build/buildroot-* | cat
  sudo tar -I 'zstd -T0 -3' -cf /home/runner/tree.tar.zst build/buildroot-* build/output-* build/ccache dl ;;
esac
sudo chown "$(id -u)" /home/runner/$1.tar.zst; ls -l /home/runner/$1.tar.zst; df -h / | cat
