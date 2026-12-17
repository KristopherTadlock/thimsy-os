#!/usr/bin/env bash
# HELD, not in patches/series (review53): the three-game limit is what the free
# build sells (its banner: subscribe to unlock your whole library), and the owner
# reported only that the library was not preseeded; whether Thimsy's build lifts
# it is the owner's call (OWNER_DECISIONS_45.md romseed53-7, open question). As
# written it also lifts the free build's "add a game file" and SMB-import limits
# (they compare with MAX_FREE_GAMES); the narrower choice is FreeGameSlots only.
# To ship it once decided: move it to patches/, add its series line, bump
# THIMSY_BUILD, and point tests/unit/test_yabasanshiro2.py's LIST_DIR at patches.
# Edit of the source tree (argument 1), as a script because the source's files
# have CRLF line endings. The free build lists every game it finds but plays only
# three of them (owner 2026-12-16: "yabasanshiro's game library is not
# preseeded"; with Nano's Saturn folders in its list, all but three games showed
# locked). The cap is two things in the source:
#
# - FreeGameSlots.kt: the list, the launcher (GameSelectPresenter.startGame) and
#   the disc-swap picker ask FreeGameSlots, which unlocks only the first
#   BuildConfig.MAX_FREE_GAMES games by arrival unless YabauseApplication.isPro()
#   (the Pro build, a donation or a subscription). It now has no limit: it
#   publishes "not limited", so isLockedNow() never locks a game either, a disc 2
#   that arrived after the list was last built included.
# - app/build.gradle: MAX_FREE_GAMES = 3, which the older list screens (they cut
#   the list to that many), "add a game file" and the SMB import compare the
#   game count with. It is now Integer.MAX_VALUE: no count reaches it, and every
#   use is a comparison, a take() or max minus a count (no sum that could wrap).
#
# Nothing else that is Pro-only changes (cloud backup, cheats, adding a folder in
# the app, the "scan" buttons, starting a game from a shortcut by content URI):
# Nano writes the game folders into the app's own setting (pref_game_directory,
# plain paths: the app has All files access) and starts games by file path, and
# the app scans its folders by itself each time its list opens.
set -euo pipefail
exec python3 -I - "$1/yabause/src/android/app" <<'PY'
import os
import sys

app = sys.argv[1]
NL = "\r\n"


class Source:
    def __init__(self, rel):
        self.path = os.path.join(app, rel)
        self.name = os.path.basename(rel)
        self.data = open(self.path, "rb").read().decode("utf-8")

    def once(self, old, new):
        assert self.data.count(old) == 1, self.name + ": not the expected source: " + old.splitlines()[0]
        self.data = self.data.replace(old, new)

    def save(self):
        open(self.path, "wb").write(self.data.encode("utf-8"))


def lines(*ls):
    return "".join(l + NL for l in ls)


g = Source("build.gradle")
assert "Thimsy (0011)" not in g.data, "build.gradle: already patched"
g.once(lines('        buildConfigField "int", "MAX_FREE_GAMES", "3"'),
       lines('        // Thimsy (0011): no cap on the games the free build lists and plays.',
             '        buildConfigField "int", "MAX_FREE_GAMES", "Integer.MAX_VALUE"'))

f = Source("src/main/java/org/uoyabause/android/FreeGameSlots.kt")
assert "Thimsy (0011)" not in f.data, "FreeGameSlots.kt: already patched"
f.once(lines("    private fun hasNoLimit(isSubscribed: Boolean): Boolean = isSubscribed || YabauseApplication.isPro()"),
       lines("    // Thimsy (0011): every game in the list is playable in this build, Pro or not.",
             "    @Suppress(\"UNUSED_PARAMETER\")",
             "    private fun hasNoLimit(isSubscribed: Boolean): Boolean = true"))

# Both checked before either is written: a source that is not as expected is left as it was.
for s in (g, f):
    s.save()
PY
