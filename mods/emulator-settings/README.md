# The first settings of Flycast and PPSSPP

`26-emulator-settings.sh` puts these files in the image in place of GammaOS's own archives. First-boot
setup unpacks them when it installs the app, so they only reach a fresh install. Everything that is not
written here is the emulator's own default.

| File | What it says, and why |
|---|---|
| `flycast/emu.cfg` | The Dreamcast's processor at its real 200 MHz (GammaOS's file had 100, half speed). Vulkan. A frame is left out when a game can't keep up. The on-screen buttons are invisible: these are handhelds. One set of memory cards for all games, as in every Thimsy so far. |
| `flycast/com.flycast.emulator_preferences.xml` | Flycast's home folder, the one Nano looks in. |
| `ppsspp/ppsspp.ini` | No welcome screen, Vulkan, the PSP's own resolution, frames left out when a game can't keep up, no on-screen buttons, RetroAchievements ready for an account. |
| `ppsspp/controls.ini` | PPSSPP's Android layout by position (the bottom button is Cross); L2 pauses, R2 is fast forward. The triggers are axes only (xbox_triggers_plan.md). |

Nano adds the hotkeys, the players and the ROM folders at its start (`mods/hotkeys/`, NanoRomSeed).
