#!/bin/bash
# In the same container, privileged: the probe's cases on vkms with lavapipe.
set -uo pipefail
ls -l /dev/dri /dev/udmabuf 2>&1; grep -H . /sys/class/drm/card*/device/driver/module/drivers 2>/dev/null; ls -l /sys/class/drm/
export LD_LIBRARY_PATH=/opt/t/lib SDL_VIDEODRIVER=kmsdrm SDL_VIDEO_DRIVER=kmsdrm SDL_VIDEO_EGL_DRIVER=libEGL.so.1 XDG_RUNTIME_DIR=/tmp
export VK_DRIVER_FILES=$(ls /opt/t/share/vulkan/icd.d/lvp_icd*.json) LIBGL_DRIVERS_PATH=/opt/t/lib/dri EGL_LOG_LEVEL=warning
export CARD=${CARD:-0} SDL_KMSDRM_DEVICE_INDEX=${CARD:-0} SDL_VIDEO_KMSDRM_DEVICE_INDEX=${CARD:-0} SDL_KMSDRM_REQUIRE_DRM_MASTER=1 LIBSEAT_BACKEND=noop
export VK_LOADER_DEBUG=${VK_LOADER_DEBUG:-error}; vulkaninfo --summary 2>&1 | head -60
bad=0
t() { # name, expected line, then env and command
  local n=$1 want=$2; shift 2; echo "::group::$n"
  timeout 120 env "$@" > /tmp/o 2>&1; local rc=$?; cat /tmp/o
  if [ $rc -ge 128 ]; then bad=1; timeout 200 env "${@:1:$(($#-2))}" gdb -q -batch -ex run -ex bt -ex 'info locals' --args "${@: -2}" 2>&1 | tail -45; fi; echo "exit $rc"; echo "::endgroup::"
  if [ $rc -lt 128 ] && grep -qE "$want" /tmp/o; then echo "PASS $n: $(grep -E 'NO |RESULT' /tmp/o | tr '\n' ' ')"; else echo "FAIL $n (wanted $want): $(tail -3 /tmp/o | tr '\n' ' ')"; bad=1; fi
}
for v in 2 3; do P=/opt/t/probe$v
  for o in aca abab agaga bgcgb aaa; do t "SDL$v one instance, windows $o" 'RESULT vulkan=0 gles=0' LVP_TEST_ANY_CARD=1 PROBE_SETTLE=1 PROBE_ONE=$o $P 10; t "SDL$v one instance, windows $o, unsettled" 'RESULT vulkan=0 gles=0' LVP_TEST_ANY_CARD=1 PROBE_ONE=$o $P 10; done
  t "SDL$v window destroyed before its swapchain" 'RESULT vulkan=0 gles=0' LVP_TEST_ANY_CARD=1 PROBE_LATE=w PROBE_ORDER=vgvg $P 10
  t "SDL$v SDL_Quit before the swapchain is destroyed" 'RESULT vulkan=0 gles=0' LVP_TEST_ANY_CARD=1 PROBE_LATE=q PROBE_ORDER=vgvg $P 10
  t "SDL$v SDL_Quit, then only Vulkan again" 'RESULT vulkan=0 gles=0' LVP_TEST_ANY_CARD=1 PROBE_LATE=q PROBE_ORDER=vvv $P 10
  t "SDL$v GLES alone" 'RESULT vulkan=0 gles=0' PROBE_ORDER=g $P 20
  t "SDL$v Vulkan frames, then GLES" 'RESULT vulkan=0 gles=0' LVP_TEST_ANY_CARD=1 PROBE_STATE=1 $P 30
  t "SDL$v GLES, Vulkan, GLES, Vulkan" 'RESULT vulkan=0 gles=0' LVP_TEST_ANY_CARD=1 PROBE_ORDER=gvgv $P 10
  t "SDL$v GLES and Vulkan five times over" 'RESULT vulkan=0 gles=0' LVP_TEST_ANY_CARD=1 PROBE_ORDER=gvgvgvgvgvg $P 7
  t "SDL$v second surface and window, GLES with the instance alive" 'RESULT vulkan=0 gles=0' LVP_TEST_ANY_CARD=1 PROBE_TWICE=1 $P 10
  t "SDL$v window size without a mode" 'VULKAN SURFACE, window 1024x768' LVP_TEST_ANY_CARD=1 PROBE_SIZE=333x222 $P 5
  t "SDL$v driver refuses the card" 'NO VULKAN SURFACE: Thimsy: no Vulkan device can show' $P 5
  grep -q 'gles=0' /tmp/o || bad=1
  t "SDL$v instance without the extension" 'RESULT vulkan=1 gles=0' LVP_TEST_ANY_CARD=1 PROBE_KHR_ONLY=1 $P 5
  t "SDL$v panel turned 90" 'NO VULKAN WINDOW: Thimsy: no Vulkan surface on a panel turned by' LVP_TEST_ANY_CARD=1 THIMSY_PANEL_ROTATION=90 $P 5
  grep -q 'gles=0' /tmp/o || bad=1
  t "SDL$v turned copy" "NO VULKAN WINDOW: Thimsy: no Vulkan surface under the plane hook" LVP_TEST_ANY_CARD=1 THIMSY_PANEL_ROTATION=90 THIMSY_SDL_ROTATE=0 THIMSY_TURN_COPY=1 $P 5
  t "SDL$v program turns its own picture" 'RESULT vulkan=0 gles=0' LVP_TEST_ANY_CARD=1 THIMSY_PANEL_ROTATION=90 THIMSY_SDL_ROTATE=0 $P 5
  t "SDL$v no Vulkan driver" 'RESULT vulkan=1 gles=0|RESULT vulkan=2 gles=0' VK_DRIVER_FILES=/nonexistent.json $P 5
  t "SDL$v no Vulkan loader" 'RESULT vulkan=2 gles=0' SDL_VULKAN_LIBRARY=/nonexistent.so $P 5
done
vg() { # name, SDL version, then env
  local n=$1 v=$2; shift 2
  env LP_NATIVE_VECTOR_WIDTH=128 LVP_TEST_ANY_CARD=1 "$@" timeout 600 valgrind --error-exitcode=77 --num-callers=30 --error-limit=no --undef-value-errors=no /opt/t/probe$v 3 > /tmp/o 2>&1; local rc=$?
  echo "valgrind SDL$v $n: exit $rc, $(grep 'ERROR SUMMARY' /tmp/o)"; [ $rc = 0 ] || { bad=1; grep -v MESA-LOADER /tmp/o | grep -A45 -m3 'Invalid \|Process terminating' | head -100; }
}
many() { # name, SDL version, then env
  local n=$1 v=$2 c=0 h=0 o=0 i rc; shift 2
  for i in $(seq 1 25); do env LVP_TEST_ANY_CARD=1 "$@" timeout 40 /opt/t/probe$v 7 > /tmp/o 2>&1; rc=$?; if [ $rc = 124 ]; then h=$((h+1)); elif [ $rc -ge 128 ]; then c=$((c+1)); elif [ $rc != 0 ]; then o=$((o+1)); fi; done 2>/dev/null
  echo "runs SDL$v $n: 25, crashed $c, hung $h, failed $o"; [ $((c+h+o)) = 0 ] || bad=1
}
for v in 2 3; do for o in PROBE_ONE=aca PROBE_ONE=abab PROBE_ONE=agaga PROBE_ONE=bgagb PROBE_LATE=w PROBE_LATE=q; do
  echo "BEFORE THIS CHANGE, SDL$v $o: $( { env LD_LIBRARY_PATH=/opt/old/lib:/opt/t/lib LVP_TEST_ANY_CARD=1 PROBE_SETTLE=1 $o timeout -k 2 20 /opt/t/probe$v 10; echo "exit $?"; } 2>&1 | grep -E 'CRTC|WRONG|FAIL|NO |gone|RESULT|exit' | tr '\n' ';')"
done; done
for v in 2 3; do
  vg "one instance agaca" $v PROBE_ONE=agaca; vg "late window" $v PROBE_LATE=w PROBE_ORDER=vgvg; vg "late quit" $v PROBE_LATE=q PROBE_ORDER=vgvg
  many "one instance, three sizes" $v PROBE_ONE=abcgab PROBE_SETTLE=1; many "late window" $v PROBE_LATE=w PROBE_ORDER=vgvg; many "late quit" $v PROBE_LATE=q PROBE_ORDER=vgvg
  vg "ggg" $v PROBE_ORDER=ggg; vg "gvgvg" $v PROBE_ORDER=gvgvg
  vg "ggg turned" $v PROBE_ORDER=ggg THIMSY_PANEL_ROTATION=90
  many "eleven GLES windows" $v PROBE_ORDER=ggggggggggg; many "GLES and Vulkan in turn" $v PROBE_ORDER=gvgvgvgvgvg
  many "GLES windows, turned" $v PROBE_ORDER=ggggg THIMSY_PANEL_ROTATION=90
done
vg "ggg legacy KMS" 3 PROBE_ORDER=ggg SDL_KMSDRM_ATOMIC=0; vg "gvgvg legacy KMS" 3 PROBE_ORDER=gvgvg SDL_KMSDRM_ATOMIC=0
many "eleven GLES windows, legacy KMS" 3 PROBE_ORDER=ggggggggggg SDL_KMSDRM_ATOMIC=0
exit $bad
