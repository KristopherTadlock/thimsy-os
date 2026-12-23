#!/bin/bash
# In the same container, privileged: SDL's windows on a panel mounted sideways, on vkms with lavapipe.
set -uo pipefail
ls -l /dev/dri /dev/udmabuf 2>&1; ls -l /sys/class/drm/
export LD_LIBRARY_PATH=/opt/s/lib:/opt/t/lib SDL_VIDEODRIVER=kmsdrm SDL_VIDEO_DRIVER=kmsdrm SDL_VIDEO_EGL_DRIVER=libEGL.so.1 XDG_RUNTIME_DIR=/tmp
export VK_DRIVER_FILES=$(ls /opt/t/share/vulkan/icd.d/lvp_icd*.json) LIBGL_DRIVERS_PATH=/opt/t/lib/dri EGL_LOG_LEVEL=warning
export CARD=${CARD:-0} SDL_KMSDRM_DEVICE_INDEX=${CARD:-0} SDL_VIDEO_KMSDRM_DEVICE_INDEX=${CARD:-0} SDL_KMSDRM_REQUIRE_DRM_MASTER=1 LIBSEAT_BACKEND=noop
export LVP_TEST_ANY_CARD=1 THIMSY_RUN_DIR=/tmp/run THIMSY_PERSIST_FILE=/tmp/persist THIMSY_SHADER_CACHE=/tmp/cache THIMSY_COLOUR_FILE=/tmp/colour; mkdir -p /tmp/run
H=/opt/s/libthimsy-plane.so S=/opt/s/panel.so; bad=0; good=0
OK='RESULT vulkan=0 gles=0'
# name, expected line, a line that must not be there (or -), then env and command. The hook and the shim are preloaded.
t() {
  local n=$1 want=$2 not=$3 rc; shift 3
  timeout -k 5 120 env LD_PRELOAD=$H:$S "$@" > /tmp/o 2>&1; rc=$?
  if [ $rc -lt 124 ] && grep -qE "$want" /tmp/o && ! { [ "$not" != - ] && grep -qE "$not" /tmp/o; }; then good=$((good+1)); echo "PASS $n: $(grep -E 'NO |PICTURE|RESULT' /tmp/o | cut -c1-90 | tr '\n' ';' | cut -c1-400)"
  else bad=$((bad+1)); echo "FAIL $n (exit $rc, wanted $want)"; grep -v 'MESA-LOADER\|^extension' /tmp/o | cut -c1-240 | tail -40
    if [ $rc -ge 128 ] && [ $bad -lt 4 ]; then timeout 100 gdb -q -batch -ex "set exec-wrapper env LD_PRELOAD=$H:$S ${*:1:$(($#-2))}" -ex run -ex 'thread apply all bt 25' --args "${@: -2}" 2>&1 | cut -c1-200 | tail -60; fi
  fi
}
turn() { # degrees counter-clockwise: the environment of a launch
  case $1 in 90|270) M=480x640;; *) M=640x480;; esac
  T="THIMSY_PANEL_ROTATION=$1 PROBE_TURN=$(( (360-$1)%360 )) PANEL_MODE=$M"
}
if [ -n "${QUICK:-}" ]; then
  for v in 2 3; do P=/opt/s/probe$v; turn 90
    t "SDL$v 90 plane: SDL_Quit before the swapchain" "$OK" - $T THIMSY_TURN_PATH=plane PROBE_LATE=q PROBE_ORDER=vgvg $P 7
    t "SDL$v 90 the session's hook mode" "$OK" - THIMSY_PLANE_DEBUG=1 $T THIMSY_TURN_COPY=1 THIMSY_SDL_ROTATE=0 PROBE_ORDER=g $P 7
    t "SDL$v 90 the session's hook mode, twice" "$OK" - $T THIMSY_TURN_COPY=1 THIMSY_SDL_ROTATE=0 PROBE_ORDER=gvg $P 7
  done
  exit $bad
fi
for v in 2 3; do P=/opt/s/probe$v
  for d in 0 90 180 270; do turn $d
    for path in plane copy; do
      [ $d = 0 ] && [ $path = copy ] && continue
      t "SDL$v $d $path: Vulkan, GLES, Vulkan" "$OK" - $T THIMSY_TURN_PATH=$path PROBE_ORDER=vgv $P 20
      t "SDL$v $d $path: GLES, Vulkan, GLES" "$OK" - $T THIMSY_TURN_PATH=$path PROBE_ORDER=gvg $P 9
      t "SDL$v $d $path: one instance, windows abgab" "$OK" - $T THIMSY_TURN_PATH=$path PROBE_ONE=abgab $P 7
      t "SDL$v $d $path: second surface, second window" "$OK" - $T THIMSY_TURN_PATH=$path PROBE_TWICE=1 $P 7
      t "SDL$v $d $path: window before its swapchain" "$OK" - $T THIMSY_TURN_PATH=$path PROBE_LATE=w PROBE_ORDER=vgvg $P 7
      t "SDL$v $d $path: SDL_Quit before the swapchain" "$OK" - $T THIMSY_TURN_PATH=$path PROBE_LATE=q PROBE_ORDER=vgvg $P 7
    done
    t "SDL$v $d the session's auto" "$OK" - $T THIMSY_TURN_COPY=auto PROBE_ORDER=gvgv $P 7
    t "SDL$v $d the session's hook mode" "$OK" - $T THIMSY_TURN_COPY=1 THIMSY_SDL_ROTATE=0 PROBE_ORDER=gvgv $P 7
  done
  turn 90
  t "SDL$v 90 the program turns its own picture: not turned again" "PICTURE vulkan: .* at 0 degrees" WRONG THIMSY_PANEL_ROTATION=90 PANEL_MODE=480x640 PROBE_SIZE=480x640 THIMSY_SDL_ROTATE=0 PROBE_ORDER=vg $P 7
  t "SDL$v 90 window size without a mode" 'VULKAN SURFACE, window 640x480' WRONG $T PROBE_SIZE=333x222 PROBE_ORDER=v $P 7
  # Without the hook: refused before a window, and the GLES window after it shows its picture.
  t "SDL$v 90 without the hook" 'NO VULKAN WINDOW: Thimsy: no Vulkan surface on a panel turned by 270 degrees: the plane hook' WRONG LD_PRELOAD=$S $T PROBE_ORDER=vg $P 7
  t "SDL$v 0 without the hook" "$OK" - LD_PRELOAD=$S PANEL_MODE=640x480 PROBE_TURN=0 PROBE_ORDER=vgv $P 7
  t "SDL$v 90 the hook off" 'NO VULKAN WINDOW: Thimsy: no Vulkan surface on a panel turned by' 'WRONG|SURFACE,' THIMSY_HOOK=none $T PROBE_ORDER=vg $P 7
done
vg() { # name, SDL version, then env
  local n=$1 v=$2 rc; shift 2
  env LD_PRELOAD=$H:$S LP_NATIVE_VECTOR_WIDTH=128 "$@" timeout 600 valgrind --error-exitcode=77 --num-callers=30 --error-limit=no --undef-value-errors=no /opt/s/probe$v 3 > /tmp/o 2>&1; rc=$?
  echo "valgrind SDL$v $n: exit $rc, $(grep 'ERROR SUMMARY' /tmp/o) $(grep -c '^PICTURE' /tmp/o) pictures right"; [ $rc = 0 ] || { bad=$((bad+1)); grep -v MESA-LOADER /tmp/o | grep -A45 -m3 'Invalid \|Process terminating\|WRONG\|FAIL' | cut -c1-200 | head -100; }
}
many() { # name, SDL version, then env
  local n=$1 v=$2 c=0 h=0 o=0 i rc; shift 2
  for i in $(seq 1 25); do env LD_PRELOAD=$H:$S PROBE_NOPIC=1 "$@" timeout -k 2 40 /opt/s/probe$v 7 > /tmp/o 2>&1; rc=$?; if [ $rc = 124 ]; then h=$((h+1)); elif [ $rc -ge 128 ]; then c=$((c+1)); elif [ $rc != 0 ]; then o=$((o+1)); fi; done 2>/dev/null
  echo "runs SDL$v $n: 25, crashed $c, hung $h, failed $o"; [ $((c+h+o)) = 0 ] || bad=$((bad+1))
}
turn 90
for v in 2 3; do for path in plane copy; do
  vg "$path gvgv" $v $T THIMSY_TURN_PATH=$path PROBE_ORDER=gvgv
  vg "$path late window" $v $T THIMSY_TURN_PATH=$path PROBE_LATE=w PROBE_ORDER=vgvg
  vg "$path one instance" $v $T THIMSY_TURN_PATH=$path PROBE_ONE=abga
  many "$path GLES and Vulkan in turn" $v $T THIMSY_TURN_PATH=$path PROBE_ORDER=gvgvgvgvgvg
  many "$path late quit" $v $T THIMSY_TURN_PATH=$path PROBE_LATE=q PROBE_ORDER=vgvg
done; done
echo "$good cases passed, $bad failed"; [ $bad = 0 ]
