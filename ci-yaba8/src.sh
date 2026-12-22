cd /tmp/yaba/src/yabause/src
grep -rn "YabauseRA_\|YabauseThread_" --include=*.c --include=*.cpp --include=*.h . | cut -c1-240 > /tmp/yaba/threadsyms.log
cp memory.c /tmp/yaba/src-memory.log; cp PlayRecorder.cpp /tmp/yaba/src-playrec.log; cp yabause.h /tmp/yaba/src-yabauseh.log
cp glfw/main.c* /tmp/yaba/port-glfwmain.log 2>/dev/null
cp vdp2.c /tmp/yaba/src-vdp2.log; cp yabause.c /tmp/yaba/src-yabause.log; cp sndsdl.c /tmp/yaba/src-sndsdl.log; cp yui.h /tmp/yaba/src-yuih.log
grep -rln "YuiRevokeOGLOnThisThread" . > /tmp/yaba/revoke.log
grep -rn -A14 "YuiRevokeOGLOnThisThread\|YuiUseOGLOnThisThread" --include=*.c --include=*.cpp . | cut -c1-200 >> /tmp/yaba/revoke.log
true
