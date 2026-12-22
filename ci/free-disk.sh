df -h / /mnt | cat
sudo rm -rf /usr/share/dotnet /usr/local/lib/android /opt/ghc /usr/local/.ghcup /opt/hostedtoolcache \
  /usr/share/swift /usr/local/share/powershell /usr/local/share/chromium /usr/local/julia* /usr/share/miniconda
sudo docker image prune -af >/dev/null || true
df -h / /mnt | cat; nproc; free -g
