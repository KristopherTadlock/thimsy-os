#!/usr/bin/env bash
# Edit of the source tree (argument 1), as a script because the source's files
# have CRLF line endings. Two owner decisions of 2026-12-16 (build 52 test):
#
# 1. Fast forward (F6) runs as fast as the CPU can, not at a fixed 2x. 0005's F6
#    set the app's Double mode (a 120 Hz limiter target), but every drawn frame's
#    eglSwapBuffers waits for the 60 Hz panel (the app never sets a swap
#    interval) and the app's frame skip never skips two frames in a row, so it
#    gave 2x at best and only with the game's frame skip on (the owner's game
#    has it off: no speed-up at all). Fast forward is now a state of its own in
#    the core (vdp2.cpp), apart from the game's frame limit setting:
#    - the frame limiter is off;
#    - a frame is drawn (VDP2 and the present) only when one frame time has
#      passed since the last one drawn, with at most THIMSY_FF_MAX_SKIPS skipped
#      in a row; the others skip VDP2's drawing and the present through the
#      core's own frame skip path (VDP1 still draws every frame). The emulation
#      thread then waits on the render thread only for the cheap skipped frames;
#      the presents stay at about the panel's rate, so no CPU or GPU time goes to
#      frames the screen would never show. The cap keeps the texture atlas,
#      reset only when VDP2 draws, from collecting more than four frames;
#    - OpenGL (and software): the swap interval is 0 while it is on, set on the
#      thread that presents just before its present (YuiSwapBuffers), so a drawn
#      frame never waits for the panel either; it goes back to 1 at the first
#      present after fast forward ends, and a new surface starts at EGL's
#      default 1. Vulkan returns before that from its own present, and takes its
#      present mode from the frame limit mode (FIFO for 0, MAILBOX otherwise):
#      a game at mode 0 gets MAILBOX while fast forward is on (set on the render
#      thread when it sees the change; the swapchain is rebuilt at the next
#      drawn frame) and FIFO back after; a driver without MAILBOX keeps FIFO,
#      leaving the throttle alone, as a refused interval 0 does on OpenGL.
#    Why this design on a CPU-bound H700: the limiter and the vsync wait were
#    the only things holding the loop to 60, and skipped frames cost the render
#    thread almost nothing, so the emulation thread's own time per frame sets the
#    speed. Interval 0 alone would still draw every frame (render CPU and GPU
#    per frame); the throttle alone would still wait at the swap whenever the
#    queue is full. A driver that refuses interval 0 (logged) leaves the
#    throttle, whose presents at the panel's rate rarely wait.
#    Fast forward ends by itself (the state lives in the core, so F6 asks it):
#    F6 again, the game's frame limit applied again (VDP2SetFrameLimit: in-game
#    settings closed, a game's settings read, a game started), a pause (the
#    app's menu, the app going to the background), a window change or the
#    window going away, and exit. Each logs "Thimsy: fast forward on/off (why)".
#    When it ends, the limiter restarts its second from now (no catch-up burst).
#
# 2. At normal speed, frame skip only catches up. Upstream's auto frame skip
#    (frameSkipAndLimit, run at VBlank-IN after the frame's present) skips the
#    next frame as soon as the time used in this second passes the frame's ideal
#    deadline by any amount. At 100% that happens: the present waits for the
#    panel's vsync, whose phase against the limiter's own 60 Hz clock is
#    arbitrary, so a game that emulates well within its frame can return from
#    the swap just past the deadline every frame (skipping every other frame),
#    and one slow frame among fast ones skips too. After a pause the second's
#    clock still counts the paused time, so the game ran unthrottled, skipping,
#    for up to a second. Now a frame is skipped only when the game is behind
#    real time by more than one whole frame (a swap waits at most one refresh,
#    so a game that emulates within its frame time never gets there), and a lag
#    of more than four frames (a pause, a window change, a long stall) is
#    forgotten at once rather than at the second's end, as the limiter already
#    forgets it there. The setting itself (the game's pref_frameskip) is left
#    as the owner set it; fast forward does not use it.
#
# Per-frame cost at normal speed: one flag compared in vdp2VBlankOUT and in
# frameSkipAndLimit, two in YuiSwapBuffers, one add in the skip test; nothing
# else runs unless fast forward is on.
set -euo pipefail
exec python3 -I - "$1/yabause/src" <<'PY'
import os
import re
import sys

src = sys.argv[1]
NL = "\r\n"


class Source:
    def __init__(self, rel):
        self.path = os.path.join(src, rel)
        self.name = os.path.basename(rel)
        self.data = open(self.path, "rb").read().decode("utf-8")

    def once(self, old, new):
        assert self.data.count(old) == 1, self.name + ": not the expected source: " + old.splitlines()[0]
        self.data = self.data.replace(old, new)

    def save(self):
        open(self.path, "wb").write(self.data.encode("utf-8"))


def lines(*ls):
    return "".join(l + NL for l in ls)


# --- vdp2.h: the core's fast forward, for yui.cpp ---------------------------------------------
h = Source("vdp2.h")
assert "VDP2ThimsySetFastForward" not in h.data, "vdp2.h: already patched"
h.once(lines("void VDP2SetFrameLimit(int mode);"),
       lines("void VDP2SetFrameLimit(int mode);",
             "// Thimsy: fast forward (0009). Any thread may ask; the thread that renders acts on it.",
             "void VDP2ThimsySetFastForward(int on, const char *why);",
             "int VDP2ThimsyFastForward(void);"))

# --- vdp2.cpp: the limiter off, a frame drawn at most once a frame time, skip only to catch up --
v = Source("vdp2.cpp")
assert "thimsy_ff_" not in v.data, "vdp2.cpp: already patched"

# 1. The state, next to the limiter's.
v.once(lines("static int frameLimitShift = 0;"),
       lines("static int frameLimitShift = 0;",
             "// Thimsy: fast forward (0009). thimsy_ff_wanted is set from any thread; the thread that",
             "// renders (VdpProc, or the emulation thread without async rendering) follows it in",
             "// thimsyFastForwardFrame(), so the limiter and frame skip state stay on that thread.",
             "#define THIMSY_FF_MAX_SKIPS 3",
             "static volatile int thimsy_ff_wanted = 0;",
             "static int thimsy_ff_active = 0;",
             "static int thimsy_ff_skips = 0;",
             "static s64 thimsy_ff_last_draw = 0;",
             "// The game's frame limit mode (VDP2SetFrameLimit), for the Vulkan core's present mode below.",
             "static volatile int thimsy_game_limit_mode = 0;"))

# 2. Applying a frame limit (the game's setting applied again, a game started) ends fast forward.
v.once(lines("void VDP2SetFrameLimit(int mode) {", "  switch (mode) {"),
       lines("void VDP2SetFrameLimit(int mode) {",
             "  thimsy_game_limit_mode = mode;",
             "  VDP2ThimsySetFastForward(0, \"frame limit set\");",
             "  switch (mode) {"))

# 3. The calls, and what the render thread does each frame.
v.once(lines("  VideoSetSetting(VDP_SETTING_FRAMELIMIT_MODE, mode);", "}"),
       lines("  VideoSetSetting(VDP_SETTING_FRAMELIMIT_MODE, mode);",
             "}",
             "",
             "// Thimsy: fast forward on or off; why goes to the log (\"Thimsy: fast forward on/off (why)\").",
             "void VDP2ThimsySetFastForward(int on, const char *why) {",
             "  on = on ? 1 : 0;",
             "  if (thimsy_ff_wanted == on) return;",
             "  __sync_synchronize();   // the game's mode (VDP2SetFrameLimit) is seen before this",
             "  thimsy_ff_wanted = on;",
             "  yprintf(\"Thimsy: fast forward %s (%s)\", on ? \"on\" : \"off\", why);",
             "}",
             "",
             "int VDP2ThimsyFastForward(void) {",
             "  return thimsy_ff_wanted;",
             "}",
             "",
             "// Thimsy: at the start of each frame (vdp2VBlankOUT), on the thread that renders. Fast forward",
             "// draws a frame only when one frame time has passed since the last one drawn, never skipping",
             "// more than THIMSY_FF_MAX_SKIPS in a row (the texture atlas is reset only by a drawn frame).",
             "// When it ends, the frame skip state is cleared and the limiter starts its second from now.",
             "static void thimsyFastForwardFrame(void) {",
             "  const int want = thimsy_ff_wanted;",
             "  if (want != thimsy_ff_active) {",
             "    thimsy_ff_active = want;",
             "    thimsy_ff_skips = 0;",
             "    thimsy_ff_last_draw = 0;",
             "    skipnextframe = 0;",
             "    framestoskip = 0;",
             "    previous_skipped = 0;",
             "    if (!want) {",
             "      framecount = 0;",
             "      onesecondticks = 0;",
             "      lastticks = YabauseGetTicks();",
             "    }",
             "    // The Vulkan core presents from its own swapchain (no eglSwapInterval there) and takes its",
             "    // present mode from the frame limit mode: FIFO (waits for the panel) for 0, MAILBOX for any",
             "    // other; the OpenGL and software cores ignore the setting. A game at mode 0 gets MAILBOX for",
             "    // fast forward and FIFO back after it; a game at another mode already has MAILBOX. The core",
             "    // rebuilds its swapchain at the next drawn frame (as for the app's own mode change).",
             "    if (thimsy_game_limit_mode == 0) {",
             "      VideoSetSetting(VDP_SETTING_FRAMELIMIT_MODE, want ? 1 : 0);",
             "      yprintf(\"Thimsy: fast forward video core present mode %s\", want ? \"mailbox\" : \"fifo\");",
             "    }",
             "  }",
             "  if (!thimsy_ff_active) return;",
             "  const s64 now = YabauseGetTicks();",
             "  if (thimsy_ff_skips < THIMSY_FF_MAX_SKIPS && now - thimsy_ff_last_draw < (s64)yabsys.OneFrameTime) {",
             "    skipnextframe = 1;",
             "    thimsy_ff_skips++;",
             "  }",
             "  else {",
             "    skipnextframe = 0;",
             "    thimsy_ff_skips = 0;",
             "    thimsy_ff_last_draw = now;",
             "  }",
             "}"))

# 4. The limiter is off in fast forward.
v.once(lines("  if (FrameAdvanceVariable == 0 && enableFrameLimit )"),
       lines("  if (FrameAdvanceVariable == 0 && enableFrameLimit && !thimsy_ff_active)"))

# 5. Frame skip only when behind by more than a frame; a lag past four frames is forgotten.
v.once(lines("    diffticks = curticks - lastticks;",
             "",
             "    if ( autoframeskipenab && (onesecondticks + diffticks) > targetTime )"),
       lines("    diffticks = curticks - lastticks;",
             "",
             "    // Thimsy: a frame is skipped only when the game is behind real time by more than one whole",
             "    // frame. Behind by less is the present's wait for the panel's vsync (its phase against this",
             "    // clock is arbitrary) or one slow frame among fast ones: the limiter's shorter waits catch",
             "    // that up, and skipping then dropped frames of a game running at 100%. A lag of more than",
             "    // four frames (a pause, a window change, a long stall) is forgotten here at once, as the",
             "    // second's end below already does, instead of running unthrottled until then.",
             "    const s64 thimsyFrameTime = (s64)(yabsys.OneFrameTime >> frameLimitShift);",
             "    if ((onesecondticks + diffticks) - targetTime > thimsyFrameTime * 4) {",
             "      onesecondticks = targetTime - diffticks;",
             "    }",
             "",
             "    if ( autoframeskipenab && (onesecondticks + diffticks) > targetTime + thimsyFrameTime )"))

# 6. vdp2VBlankOUT: fast forward decides each frame; the app's skip rules apply only without it.
v.once(lines("  // Async: the swap flag itself is consumed by vdp2Vdp1FrameOps() below,"),
       lines("  // Thimsy: fast forward decides here whether this frame is drawn (0009).",
             "  thimsyFastForwardFrame();",
             "",
             "  // Async: the swap flag itself is consumed by vdp2Vdp1FrameOps() below,"))
v.once(lines("  if (pre_swap_frame_buffer == 0 && skipnextframe && cur_swap ){"),
       lines("  if (!thimsy_ff_active && pre_swap_frame_buffer == 0 && skipnextframe && cur_swap ){"))
v.once(lines("  if (previous_skipped != 0 && skipnextframe != 0) {"),
       lines("  if (!thimsy_ff_active && previous_skipped != 0 && skipnextframe != 0) {"))
v.once(lines("   if ( skipnextframe == 0)", "   {", "      framesskipped = 0;"),
       lines("   if (thimsy_ff_active)",
             "   {",
             "      // Thimsy: fast forward decides at the start of the next frame.",
             "   }",
             "   else if ( skipnextframe == 0)",
             "   {",
             "      framesskipped = 0;"))

# --- yui.cpp: the swap interval on the presenting thread; every way out ends fast forward ---------
y = Source("android/jni/yui.cpp")
assert "thimsyApplySwapInterval" not in y.data, "yui.cpp: already patched"
y.once(lines("extern \"C\" void YuiSwapBuffers(void)", "{"),
       lines("// Thimsy: fast forward presents without waiting for the panel (swap interval 0), 1 otherwise.",
             "// Set here, on the thread that presents and for the surface it presents to, just before the",
             "// present; a new surface (a window change) starts at EGL's default, 1.",
             "static EGLSurface s_thimsyIntervalSurface = EGL_NO_SURFACE;",
             "static int s_thimsyInterval = 1;",
             "static void thimsyApplySwapInterval(void)",
             "{",
             "    if (g_Surface != s_thimsyIntervalSurface)",
             "    {",
             "        s_thimsyIntervalSurface = g_Surface;",
             "        s_thimsyInterval = 1;",
             "    }",
             "    const int want = VDP2ThimsyFastForward() ? 0 : 1;",
             "    if (want == s_thimsyInterval)",
             "        return;",
             "    s_thimsyInterval = want;",
             "    const EGLBoolean ok = eglSwapInterval(g_Display, want);",
             "    YUI_LOG(\"Thimsy: fast forward swap interval %d %s\", want, ok == EGL_TRUE ? \"set\" : \"refused\");",
             "}",
             "",
             "extern \"C\" void YuiSwapBuffers(void)",
             "{"))
y.once(lines("    eglSwapBuffers(g_Display, g_Surface);", "    SetOSDToggle(g_EnagleFPS);"),
       lines("    thimsyApplySwapInterval();",
             "    eglSwapBuffers(g_Display, g_Surface);",
             "    SetOSDToggle(g_EnagleFPS);"))
# Pause (the app's menu, the app going to the background), done at once, not through the loop's slot.
y.once(lines("extern \"C\" JNIEXPORT int JNICALL Java_org_uoyabause_android_YabauseRunnable_pause(JNIEnv *env)", "{"),
       lines("extern \"C\" JNIEXPORT int JNICALL Java_org_uoyabause_android_YabauseRunnable_pause(JNIEnv *env)",
             "{",
             "    VDP2ThimsySetFastForward(0, \"pause\");"))
y.once(lines("            g_msg = MSG_WINDOW_CHG;"),
       lines("            VDP2ThimsySetFastForward(0, \"window change\");",
             "            g_msg = MSG_WINDOW_CHG;"))
y.once(lines("        YUI_LOG(\"Releasing window\");"),
       lines("        YUI_LOG(\"Releasing window\");",
             "        VDP2ThimsySetFastForward(0, \"window released\");"))
y.once(lines("        g_msg = MSG_RENDER_LOOP_EXIT;"),
       lines("        VDP2ThimsySetFastForward(0, \"exit\");",
             "        g_msg = MSG_RENDER_LOOP_EXIT;"))
# F6's calls, after the frame limit's.
y.once(lines("    VDP2SetFrameLimit(mode);", "    return 0;", "}"),
       lines("    VDP2SetFrameLimit(mode);",
             "    return 0;",
             "}",
             "",
             "// Thimsy: F6 (0005, 0009) turns fast forward on and off; the state lives in the core, which",
             "// also ends it by itself, so the key asks which way to go.",
             "extern \"C\" JNIEXPORT void JNICALL Java_org_uoyabause_android_YabauseRunnable_thimsySetFastForward(JNIEnv *env, jobject obj, jint on)",
             "{",
             "    VDP2ThimsySetFastForward(on, \"F6\");",
             "}",
             "",
             "extern \"C\" JNIEXPORT jint JNICALL Java_org_uoyabause_android_YabauseRunnable_thimsyIsFastForward(JNIEnv *env, jobject obj)",
             "{",
             "    return VDP2ThimsyFastForward();",
             "}"))

# --- YabauseRunnable.kt: the two calls ----------------------------------------------------------
r = Source("android/app/src/main/java/org/uoyabause/android/YabauseRunnable.kt")
assert "thimsySetFastForward" not in r.data, "YabauseRunnable.kt: already patched"
r.once(lines("        external fun setFrameLimitMode(mode: Int)"),
       lines("        external fun setFrameLimitMode(mode: Int)",
             "",
             "        // Thimsy: fast forward (0009): 1 on, 0 off; and whether it is on.",
             "        @JvmStatic",
             "        external fun thimsySetFastForward(on: Int)",
             "",
             "        @JvmStatic",
             "        external fun thimsyIsFastForward(): Int"))

# --- Yabause.kt: F6 toggles the core's state ----------------------------------------------------
k = Source("android/app/src/main/java/org/uoyabause/android/Yabause.kt")
assert "thimsySetFastForward" not in k.data, "Yabause.kt: already patched"
k.once(lines("    private var thimsyFastForward = false"), "")
start = k.data.find("    // Double speed (2 in entryValuesFrameLimit")
end = k.data.find("    // The menu's Exit: its state save")
assert 0 <= start < end, "Yabause.kt: not 0005's thimsyToggleFastForward"
assert k.data.count("private fun thimsyToggleFastForward()", start, end) == 1, "Yabause.kt: not 0005's F6"
k.data = k.data[:start] + lines(
    "    // Fast forward (0009): as fast as the CPU allows (the frame limiter off, a frame drawn at most",
    "    // once a frame time, presented without waiting for the panel), and back to the game's own speed",
    "    // setting, which fast forward never changes. The core holds the state and ends it by itself on",
    "    // a pause, a window change, an exit and wherever the game's frame limit is applied again, so F6",
    "    // asks it which way to go.",
    "    private fun thimsyToggleFastForward() {",
    "        YabauseRunnable.thimsySetFastForward(if (YabauseRunnable.thimsyIsFastForward() == 0) 1 else 0)",
    "    }",
    "",
) + k.data[end:]
# 0005 cleared its own flag where the app applies the frame limit again; the core does that now.
reset = re.compile(r"\r\n[ \t]*thimsyFastForward = false(?=\r\n)")
assert len(reset.findall(k.data)) == 2, "Yabause.kt: not 0005's two fast forward resets"
k.data = reset.sub("", k.data)
assert not re.search(r"\bthimsyFastForward\b", k.data), "Yabause.kt: 0005's flag still used"

for f in (h, v, y, r, k):
    f.save()
PY
