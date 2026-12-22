cd /tmp/yaba/src/yabause/src
grep -rn "SIGUSR\|pthread_kill" --include=*.c --include=*.cpp --include=*.h . | cut -c1-200 > /tmp/yaba/sig.log
for f in $(grep -rl "pthread_kill" --include=*.c --include=*.cpp . ); do echo "== $f"; cat $f; done > /tmp/yaba/thr.log
grep -n "thr-\|threads" CMakeLists.txt >> /tmp/yaba/sig.log
cp scsp.cpp /tmp/yaba/src-scsp.log
true
