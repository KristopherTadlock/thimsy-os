# One leg of the browser's build: at most LIMIT seconds, the compiler cache carried to the next leg.
. ci/env.sh
export BROWSER=1
LEG=$1 LIMIT=$2
sudo swapoff -a || true
sudo fallocate -l 20G /swap-ci; sudo chmod 600 /swap-ci; sudo mkswap /swap-ci >/dev/null; sudo swapon /swap-ci; free -m
if [ -f /home/runner/ccache.tar.zst ]; then
  sudo tar -I zstd -xf /home/runner/ccache.tar.zst -C "$THIMSY_WORK/build"; sudo rm /home/runner/ccache.tar.zst
fi
( lo=999999; while sleep 60; do
    a=$(awk '/MemAvailable/{print int($2/1024)}' /proc/meminfo); s=$(awk '/SwapTotal/{t=$2}/SwapFree/{f=$2}END{print int((t-f)/1024)}' /proc/meminfo)
    top=$(ps -eo rss,comm --sort=-rss | awk 'NR>1&&/cc1plus|ld|lto/{print int($1/1024)":"$2; if(++n==3)exit}' | tr '\n' ' ')
    echo "MON $(date +%H:%M) avail=${a}M swap=${s}M disk=$(df -m / | awk 'NR==2{print $4}')M top=$top $(sudo tail -c 4000 "$THIMSY_WORK/images/$T/build.log" 2>/dev/null | tr '\r' '\n' | grep -oE '^\[[0-9]+/[0-9]+\]' | tail -1)"
  done ) & MON=$!
( sleep "$LIMIT"; echo "=== leg $LEG: time is up"; docker ps -q | xargs -r docker kill ) & T1=$!
rc=0; bash ci/build.sh browser3 || rc=$?
kill $MON $T1 2>/dev/null || true
exit $rc
