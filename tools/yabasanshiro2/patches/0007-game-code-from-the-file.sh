#!/usr/bin/env bash
# Edit of the source tree (argument 1), as a script because the source's files
# have CRLF line endings. Thimsy's launcher starts a game by its path
# (org.uoyabause.android.FileNameEx, yaba2fix52-1) and names no game code. The
# game screen reads its settings (readPreferences: the SH-2 core, the video core
# and the rest) only for a game code, so a game started that way ran with the
# built-in defaults, whose SH-2 core this arm64 build does not have: "Cannot
# initialize SH2" for every game (owner's Cube, build 51 test of 2026-12-15).
# Now a path with no game code gets its code from the file, as the app's game
# list reads it (GameInfo.genGameInfoFrom*), and the game is set up as one
# started from that list. A file whose code cannot be read still gets the app's
# settings, kept under the file's name.
set -euo pipefail
exec python3 -I - "$1/yabause/src/android/app/src/main/java/org/uoyabause/android/Yabause.kt" <<'PY'
import sys

path = sys.argv[1]
data = open(path, "rb").read()
assert data.count(b"thimsyGameCodeFromFile") == 0, "Yabause.kt: already patched"


def lines(*ls):
    return b"".join(l.encode() + b"\r\n" for l in ls)


# Before the game is set up (setupGameContext reads its settings), right after the intent's own
# game code and the URI lookup.
anchor = lines('        testCase = intent.getStringExtra("TestCase")')
assert data.count(anchor) == 1, "Yabause.kt: not the expected onCreate"
setup = lines(
    "        // Thimsy: a game started by its path names no game code: read it from the file, as the game",
    "        // list does, so its settings (the SH-2 and video cores among them) apply.",
    "        var thimsyFallbackKey: String? = null",
    "        if (gameCode == null) {",
    '            val thimsyPath = intent.getStringExtra("org.uoyabause.android.FileNameEx")',
    "            if (thimsyPath != null) {",
    "                gameCode = thimsyGameCodeFromFile(thimsyPath)",
    "                if (gameCode == null) {",
    '                    thimsyFallbackKey = File(thimsyPath).nameWithoutExtension.ifEmpty { "default" }',
    "                    thimsyPrefsKey = thimsyFallbackKey",
    "                }",
    "            }",
    "        }",
    "",
)
data = data.replace(anchor, setup + anchor)

# The settings for a file whose code could not be read: after the game code's own setup.
anchor = lines(
    "        if (gameCode != null) {",
    "            setupGameContext(gameCode!!)",
    "        }",
)
assert data.count(anchor) == 1, "Yabause.kt: not the expected game setup"
data = data.replace(anchor, anchor + lines(
    "        if (gameCode == null && thimsyFallbackKey != null) {",
    "            readPreferences(thimsyFallbackKey)",
    "        }",
))

# The reader, before the menu's state (next to Thimsy's hotkeys, 0005).
anchor = lines("    private var menuShowing = false")
assert data.count(anchor) == 1, "Yabause.kt: no menuShowing field"
reader = lines(
    "    // Thimsy: the key the settings were read under when the file's game code could not be read.",
    "    private var thimsyPrefsKey: String? = null",
    "",
    "    // Thimsy: the game code of a disc image, as the game list reads it; null when it cannot be read.",
    "    private fun thimsyGameCodeFromFile(path: String): String? {",
    "        val lower = path.lowercase()",
    "        val info =",
    "            try {",
    "                when {",
    '                    lower.endsWith(".chd") -> GameInfo.genGameInfoFromCHD(path)',
    '                    lower.endsWith(".cue") -> GameInfo.genGameInfoFromCUE(path)',
    '                    lower.endsWith(".mds") -> GameInfo.genGameInfoFromMDS(path)',
    '                    lower.endsWith(".ccd") -> GameInfo.genGameInfoFromCCD(path)',
    "                    else -> GameInfo.genGameInfoFromIso(path)",
    "                }",
    "            } catch (e: Exception) {",
    '                Log.e(TAG, "Thimsy: no game code from $path", e)',
    "                null",
    "            }",
    "        val code = info?.product_number?.trim()",
    '        Log.d(TAG, "Thimsy: game code ${code ?: "(none)"} from $path")',
    "        return if (code.isNullOrEmpty()) null else code",
    "    }",
    "",
)
data = data.replace(anchor, reader + anchor)
# F6 (0005) restores the frame limit of the settings that were read: under that key.
old = b"                val gamecode = YabauseRunnable.getCurrentGameCode()\r\n                if (gamecode.isNullOrEmpty()) {"
assert data.count(old) == 1, "Yabause.kt: no F6 from 0005"
data = data.replace(old, b"                val gamecode = thimsyPrefsKey ?: YabauseRunnable.getCurrentGameCode()\r\n                if (gamecode.isNullOrEmpty()) {")
open(path, "wb").write(data)
PY
