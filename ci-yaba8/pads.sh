set -uo pipefail
W=/tmp/yaba; H=$PWD/ci-yaba8
sudo modprobe uinput || { sudo apt-get install -y -q linux-modules-extra-$(uname -r); sudo modprobe uinput; }
ls -l /dev/uinput || { echo "NO UINPUT: pads not tried"; exit 0; }
# The same frontend with the core's key calls printed.
python3 - <<'PY'
p="/tmp/yaba/src/yabause/src/thimsy/main.cpp"
s=open(p).read()
a="/* The core lists the frontend must provide"
assert s.count(a)==1
s=s.replace(a,'#define PerKeyDown(k) (fprintf(stderr,"DOWN %x\\n",(unsigned)(k)),PerKeyDown(k))\n#define PerKeyUp(k) (fprintf(stderr,"UP %x\\n",(unsigned)(k)),PerKeyUp(k))\n'+a)
open(p,"w").write(s)
PY
cmake --build $W/b -j4 > $W/build2.log 2>&1 || { tail -30 $W/build2.log; exit 1; }
gcc -Wall -o $W/pad $H/pad.c
python3 $H/disc.py $W/blank.iso; sudo apt-get install -y -q gdb xdotool >/dev/null 2>&1
sudo python3 $H/drive.py; r=$?; tail -c 9000 $W/run.log; exit $r
