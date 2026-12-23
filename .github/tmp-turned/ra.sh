#!/bin/bash
# In the same container: RetroArch 1.22.2 with Thimsy's patches and the recipe's options (no sound), then its own
# menu and a message on a panel mounted sideways, compared with the same on one that is not.
set -euo pipefail
R=/src; mkdir -p /w/ra; cd /w/ra
if [ ! -x ra/retroarch ]; then
  curl -fsSL https://github.com/libretro/RetroArch/archive/v1.22.2/retroarch-1.22.2.tar.gz | tar xz; mv RetroArch-1.22.2 ra; cd ra
  for p in $R/linux/gpl/patches/retroarch/*.patch; do echo "$p"; patch -p1 -F0 < "$p"; done
  export CPATH=/opt/t/include LIBRARY_PATH=/opt/t/lib; opts=$(sed -n '/^RETROARCH_CONF_OPTS = /,/[^\\]$/p' $R/linux/package/retroarch/retroarch.mk | grep -oE -- '--[a-z0-9_=/-]+' | grep -v alsa | tr '\n' ' ')
  echo "$opts"; PKG_CONFIG_PATH=/opt/t/lib/pkgconfig CFLAGS='-O2 -I/opt/t/include' CXXFLAGS='-O2 -I/opt/t/include' LDFLAGS='-rdynamic -L/opt/t/lib' ./configure $opts --disable-alsa --disable-opengl_core --disable-slang --disable-glslang --disable-spirv_cross > /tmp/conf.log 2>&1 || { tail -40 /tmp/conf.log; exit 1; }
  grep -E 'HAVE_(KMS|EGL|OPENGLES|STDIN_CMD|GFX_WIDGETS|OVERLAY|RGUI)\b' config.mk
  export CPATH=/opt/t/include LIBRARY_PATH=/opt/t/lib
  make -j4 THIMSY_PLANE_LIBS="-Wl,-rpath-link,/opt/t/lib -L/opt/s -Wl,-rpath,/opt/s -Wl,--push-state,--no-as-needed -lthimsy-plane -Wl,--pop-state" > /tmp/make.log 2>&1 || { grep -B2 -A8 'error' /tmp/make.log | head -60; tail -20 /tmp/make.log; exit 1; }
  grep -A6 'warning' /tmp/make.log | grep -A6 'drm_common\|drm_ctx\|command\.c\|configuration\.c' | head -30 || true
  cat > /tmp/save.c <<'C'
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "config.h"
#include "runloop.h"
#include "configuration.h"
#pragma weak config_get_ptr
#pragma weak config_save_overrides
static void *later(void *a)
{
   static rarch_system_info_t s;
   int8_t r;
   usleep(12500 * 1000);
   s.info.library_name = "probe";
   if (getenv("MENU_ROTATION")) config_get_ptr()->uints.video_rotation = atoi(getenv("MENU_ROTATION"));
   fprintf(stderr, "saving with %u in memory\n", config_get_ptr()->uints.video_rotation);
   r = config_save_overrides(OVERRIDE_CORE, &s, false, NULL);
   fprintf(stderr, "override saved: %d\n", r);
   return a;
}
__attribute__((constructor)) static void begin(void)
{
   pthread_t t;
   if (config_get_ptr) pthread_create(&t, NULL, later, NULL);
}
C
  # With configuration.c's own flags: settings_t's layout follows them.
  obj=$(find . -name configuration.o | head -1 | sed 's#^./##'); echo "object: $obj"; touch configuration.c
  make -n V=1 "$obj" > /tmp/dry.log 2>&1 || true; tail -5 /tmp/dry.log | cut -c1-3000
  cc=$(grep -E 'configuration\.c' /tmp/dry.log | grep -v '^ *echo' | tail -1 || true)
  cc=$(echo "$cc" | sed -E 's# -c # #; s#-o [^ ]+#-fPIC -shared -o /tmp/save.so#; s#(^| )[^ ]*configuration\.c#\1/tmp/save.c -I.#; s#-M[MTFP]?D? [^ ]*\.d##g')
  echo "$cc"; eval "$cc"; ls -l /tmp/save.so
  cd ..
fi
set +e
export LD_LIBRARY_PATH=/opt/s:/opt/t/lib LIBGL_DRIVERS_PATH=/opt/t/lib/dri HOME=/tmp/rahome THIMSY_RUN_DIR=/tmp/run THIMSY_PERSIST_FILE=/tmp/persist THIMSY_COLOUR_FILE=/tmp/colour
mkdir -p $HOME /tmp/run /tmp/s
cat > /tmp/ra.cfg <<C
video_driver = "gl"
video_context_driver = "kms"
video_fullscreen = "true"
menu_driver = "rgui"
menu_timedate_enable = "false"
menu_battery_level_enable = "false"
input_driver = "null"
input_joypad_driver = "null"
audio_enable = "false"
stdin_cmd_enable = "true"
config_save_on_exit = "false"
video_font_enable = "true"
menu_enable_widgets = "true"
C
bad=0
ra() { # name, video_rotation, panel mode, then env; shots: the menu, a message, and after THIMSY_ROTATION
  local n=$1 rot=$2 mode=$3; shift 3
  { cat /tmp/ra.cfg; echo "video_rotation = \"$rot\""; } > /tmp/ra-$n.cfg
  { sleep 6; echo "SHOW_MSG thimsy"; sleep 5; [ -z "${LIVE:-}" ] || echo "THIMSY_ROTATION $LIVE"; sleep 3; echo QUIT; sleep 1; echo QUIT; sleep 2; } |
    env LD_PRELOAD=/opt/s/panel.so PANEL_MODE=$mode PANEL_CRTC=1 THIMSY_PANEL_ROTATION=$((rot*90)) SHOTS=4000:/tmp/s/$n-menu.ppm,7300:/tmp/s/$n-msg.ppm,12500:/tmp/s/$n-live.ppm "$@" \
    timeout 60 ra/retroarch -v --menu --config /tmp/ra-$n.cfg > /tmp/ra-$n.log 2>&1
  local rc=$?; echo "RetroArch $n: exit $rc; $(grep -E 'display plane|shot|ERROR' /tmp/ra-$n.log | tr '\n' ';' | cut -c1-500)"
  [ $rc = 0 ] || { bad=1; tail -30 /tmp/ra-$n.log; }
}
log() { grep -q "$2" /tmp/ra-$1.log && echo "PASS log of $1: $2" || { bad=1; echo "FAIL log of $1: no $2"; tail -40 /tmp/ra-$1.log; }; }
same() { python3 - "$@" <<'PY' || bad=1
import sys
def ppm(p):
    d=open(p,'rb').read().split(b'\n',3); w,h=map(int,d[1].split()); return w,h,d[3]
a,b,cw,want=sys.argv[1:5]; cw=int(cw)
try: (w,h,p),(W,H,q)=ppm('/tmp/s/%s.ppm'%a),ppm('/tmp/s/%s.ppm'%b)
except OSError as e: print('FAIL',e); sys.exit(1)
px=lambda x,y:p[(y*w+x)*3:(y*w+x)*3+3]
bad=0
for Y in range(H):
    for X in range(W):
        x,y={0:(X,Y),90:(Y,h-1-X),180:(w-1-X,h-1-Y),270:(w-1-Y,X)}[cw]
        bad+=px(x,y)!=q[(Y*W+X)*3:(Y*W+X)*3+3] if 0<=x<w and 0<=y<h else 1
lit=sum(1 for i in range(0,len(q),3) if q[i:i+3]!=q[:3])
ok=(bad==0 and lit>500)==(want=='same')
print('PASS' if ok else 'FAIL','%s is %s turned %d (%s wanted): %d of %d pixels differ, %d lit'%(b,a,cw,want,bad,W*H,lit)); sys.exit(not ok)
PY
}
ra ref 0 640x480
same ref-menu ref-msg 0 differ
LIVE=3 ra plane90 1 480x640
log plane90 'A display plane turns the picture by 90'
same ref-menu plane90-menu 270 same; same ref-msg plane90-msg 270 same; same ref-menu plane90-live 90 same
ra plane180 2 640x480
same ref-menu plane180-menu 180 same; same ref-msg plane180-msg 180 same
ra plane270 3 480x640
same ref-menu plane270-menu 90 same; same ref-msg plane270-msg 90 same
# No plane: video_rotation, and no widgets or messages.
ra free90 1 480x640 THIMSY_TURN_PATH=copy
log free90 'No display plane turns the picture'
same free90-menu free90-msg 0 same
ra nohook90 1 480x640 THIMSY_HOOK=none
same free90-menu nohook90-menu 0 same
# The plane's buffers refused: the same as with no plane.
ra refused90 1 480x640 FAIL_MODIFIERS=1
log refused90 'does not turn the picture: video_rotation does'
same free90-menu refused90-menu 0 same
# An override saved from the menu: after a turn while playing nothing is written, with the menu's own Video
# Rotation on top the sum is. (A preloaded thread calls RetroArch's own config_save_overrides.)
over() { # name, wanted ("" for none), how many turns in memory
  local got; got=$(grep -rhE '^video_rotation' $HOME/.config/retroarch --include=probe.cfg 2>/dev/null)
  grep -E 'saving with|override saved' /tmp/ra-$1.log
  grep -q "saving with $3 in memory" /tmp/ra-$1.log && grep -qE 'override saved: -?1$' /tmp/ra-$1.log && [ "$got" = "$2" ] &&
    echo "PASS override of $1: '$got'" || { bad=1; echo "FAIL override of $1: '$got', wanted '$2'"; }
  find $HOME -name probe.cfg -exec cat {} + -delete
}
P="LD_PRELOAD=/opt/s/panel.so /tmp/save.so"
ra save90 1 480x640 "$P"; over save90 "" 0
LIVE=3 ra savelive90 1 480x640 "$P"; over savelive90 "" 0
ra savemenu90 1 480x640 "$P" MENU_ROTATION=1; over savemenu90 'video_rotation = "2"' 1
LIVE=3 ra savefree90 1 480x640 "$P" THIMSY_TURN_PATH=copy; over savefree90 "" 3
exit $bad
