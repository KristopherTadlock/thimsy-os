#!/usr/bin/env bash
# Edit of the source tree (argument 1), as a script because the source's files
# have CRLF line endings. Thimsy's hotkeys (HOTKEYS.md): the game screen has no
# key for a save state, a load or fast forward (Yabause.dispatchKeyEvent hands
# every key to the pads and only opens the menu), so the hotkey controller had
# nothing to send. The game screen now acts on the keys Thimsy uses for its
# other emulators, sent by its virtual keyboard: F2 saves a state as the menu's
# Save State does, F4 loads this game's newest state (as the auto state load
# picks it), F6 runs at double speed and back to the game's setting, and
# F8 exits as the menu's Exit does (with its state save when "auto state save"
# is on). Only while the game runs: with the menu, a list or a dialog of the app
# up the keys go where they went before. The save and the load run on their own
# thread, as Exit's save does: the emulator thread does the work and the call
# waits for it, so the UI thread never waits on it.
set -euo pipefail
exec python3 -I - "$1/yabause/src/android/app/src/main/java/org/uoyabause/android/Yabause.kt" <<'PY'
import sys
path = sys.argv[1]
data = open(path, "rb").read()


def lines(*ls):
    return b"".join(l.encode() + b"\r\n" for l in ls)


# 1. In dispatchKeyEvent, once the app's menu and its lists are not up: the hotkeys.
anchor = lines(
    "        if (menuShowing) {",
    "            return super.dispatchKeyEvent(event)",
    "        }",
    "",
)
assert data.count(anchor) == 1, "Yabause.kt: not the expected dispatchKeyEvent"
assert data.count(b"thimsyHotkey") == 0, "Yabause.kt: already patched"
hook = lines(
    "        // Thimsy: its hotkeys (F2, F4, F6, F8 from its virtual keyboard) act when pressed and never",
    "        // reach the pads. Not in a benchmark run, which sets its own frame limit and disc.",
    "        if (benchmarkDisc == 0 && event.deviceId == android.view.KeyCharacterMap.VIRTUAL_KEYBOARD &&",
    "            thimsyIsHotkey(keyCode)",
    "        ) {",
    "            if (action == KeyEvent.ACTION_DOWN && event.repeatCount == 0) thimsyHotkey(keyCode)",
    "            return true",
    "        }",
    "",
)
data = data.replace(anchor, anchor + hook)

# 2. The actions, before the menu's state.
anchor = lines("    private var menuShowing = false")
assert data.count(anchor) == 1, "Yabause.kt: no menuShowing field"
helpers = lines(
    "    // Thimsy: the hotkeys its hotkey controller sends (keys of its virtual keyboard).",
    "    private var thimsyFastForward = false",
    "    private var thimsyStateBusy = false",
    "    private var thimsyExitPending = false",
    "",
    "    private fun thimsyIsHotkey(keyCode: Int): Boolean =",
    "        keyCode == KeyEvent.KEYCODE_F2 || keyCode == KeyEvent.KEYCODE_F4 ||",
    "            keyCode == KeyEvent.KEYCODE_F6 || keyCode == KeyEvent.KEYCODE_F8",
    "",
    "    private fun thimsyHotkey(keyCode: Int) {",
    "        when (keyCode) {",
    "            KeyEvent.KEYCODE_F2 -> thimsySaveState()",
    "            KeyEvent.KEYCODE_F4 -> thimsyLoadState()",
    "            KeyEvent.KEYCODE_F6 -> thimsyToggleFastForward()",
    "            KeyEvent.KEYCODE_F8 -> thimsyExit()",
    "        }",
    "    }",
    "",
    "    // As the menu's Save State: a new state file in this game's folder, its screenshot beside it,",
    "    // the oldest dropped past the app's limit.",
    "    private fun thimsySaveState() {",
    "        if (thimsyStateBusy) return",
    "        val gamecode = YabauseRunnable.getCurrentGameCode() ?: return",
    "        val savePath = YabauseStorage.storage.stateSavePath",
    "        thimsyStateBusy = true",
    "        Thread {",
    "            val saveRoot = File(savePath, gamecode)",
    "            if (!saveRoot.exists()) saveRoot.mkdir()",
    "            val saved = YabauseRunnable.savestate(savePath + gamecode)",
    "            val base = saved?.let { val point = it.lastIndexOf(\".\"); if (point != -1) it.substring(0, point) else it }",
    "            if (base != null) {",
    "                YabauseRunnable.screenshot(\"$base.png\")",
    "                checkMaxFileCount(savePath + gamecode)",
    "            }",
    "            runOnUiThread {",
    "                thimsyStateBusy = false",
    "                if (thimsyExitPending) {",
    "                    thimsyExit()",
    "                    return@runOnUiThread",
    "                }",
    "                Snackbar",
    "                    .make(",
    "                        drawerLayout,",
    "                        if (base != null) \"Current state is saved as $base\" else \"Failed to save the current state\",",
    "                        Snackbar.LENGTH_SHORT,",
    "                    ).show()",
    "            }",
    "        }.start()",
    "    }",
    "",
    "    // This game's newest state, as the auto state load picks it. Not in hardcore mode, as the menu.",
    "    private fun thimsyLoadState() {",
    "        if (thimsyStateBusy) return",
    "        if (RetroAchievementsManager.getInstance(this).isHardcoreEnabled()) {",
    "            Toast",
    "                .makeText(",
    "                    this,",
    "                    \"Loading save states is not allowed in hardcore mode. Disable hardcore mode to use this feature.\",",
    "                    Toast.LENGTH_LONG,",
    "                ).show()",
    "            return",
    "        }",
    "        val gamecode = YabauseRunnable.getCurrentGameCode() ?: return",
    "        val newest =",
    "            File(YabauseStorage.storage.stateSavePath, gamecode)",
    "                .listFiles { _, name -> name.endsWith(\".yss\") }",
    "                ?.maxByOrNull { it.lastModified() }",
    "        if (newest == null) {",
    "            Snackbar.make(drawerLayout, \"No saved state for this game\", Snackbar.LENGTH_SHORT).show()",
    "            return",
    "        }",
    "        thimsyStateBusy = true",
    "        Thread {",
    "            YabauseRunnable.loadstate(newest.absolutePath)",
    "            runOnUiThread {",
    "                thimsyStateBusy = false",
    "                if (thimsyExitPending) {",
    "                    thimsyExit()",
    "                    return@runOnUiThread",
    "                }",
    "                Snackbar.make(drawerLayout, \"Loaded ${newest.nameWithoutExtension}\", Snackbar.LENGTH_SHORT).show()",
    "            }",
    "        }.start()",
    "    }",
    "",
    "    // Double speed (2 in entryValuesFrameLimit: 120 Hz with frame skipping) and back to this game's",
    "    // frame limit setting. Unlimited (1) only stops the 60 Hz pacing: each frame still waits for the",
    "    // screen's refresh, so on the Cube it runs at normal speed (build 51 test, 2026-12-15).",
    "    private fun thimsyToggleFastForward() {",
    "        thimsyFastForward = !thimsyFastForward",
    "        val mode =",
    "            if (thimsyFastForward) {",
    "                2",
    "            } else {",
    "                val gamecode = YabauseRunnable.getCurrentGameCode()",
    "                if (gamecode.isNullOrEmpty()) {",
    "                    0",
    "                } else {",
    "                    getHarmonySharedPreferences(gamecode.replace(\" \", \"-\"))",
    "                        .getStringSafe(\"pref_frameLimit\", \"0\")",
    "                        .toIntOrNull() ?: 0",
    "                }",
    "            }",
    "        YabauseRunnable.setFrameLimitMode(mode)",
    "    }",
    "",
    "    // The menu's Exit: its state save when auto state save is on, then the app closes. After a save",
    "    // or load still running (one request at a time, 0006), and paused and muted first, as the menu",
    "    // does before its Exit.",
    "    private fun thimsyExit() {",
    "        if (thimsyStateBusy) {",
    "            thimsyExitPending = true",
    "            return",
    "        }",
    "        thimsyExitPending = false",
    "        thimsyStateBusy = true",
    "        YabauseRunnable.pause()",
    "        audio?.mute(YabauseAudio.SYSTEM)",
    "        val item = findViewById<NavigationView>(R.id.nav_view)?.menu?.findItem(R.id.exit)",
    "        if (item != null) onNavigationItemSelected(item) else finish()",
    "    }",
    "",
)
data = data.replace(anchor, helpers + anchor)

# 3. Wherever the app applies the game's frame limit again (in-game settings closed, a game's
# settings read), fast forward is off, so the next F6 turns it on.
import re
reapply = re.compile(rb"\r\n([ \t]*)YabauseRunnable\.setFrameLimitMode\(frameLimitMode\)\r\n")
assert len(reapply.findall(data)) == 2, "Yabause.kt: not the two frame limit applications expected"
data = reapply.sub(lambda m: m.group(0) + m.group(1) + b"thimsyFastForward = false\r\n", data)
open(path, "wb").write(data)
PY
