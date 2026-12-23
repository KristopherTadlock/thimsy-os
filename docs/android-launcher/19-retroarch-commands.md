# AL-19: RetroArch by its network commands

- **Stage:** 4, Over a game
- **Depends on:** [AL-16](16-game-actions.md), [AL-18](18-overlay.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 8.1
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
Everything in the Quick Menu's Game page works in the user's own, unmodified RetroArch, without root.

## Facts
From the source of RetroArch 1.22.2, the newest tag on 2026-12-22:
- Commands arrive over UDP, port 55355 by default. The setting `network_cmd_enable` is off by default.
- `GET_STATUS` answers playing or paused, with the system and content name.
- It has `LOAD_STATE_SLOT` with a number, but no matching save. `SAVE_STATE` uses the current slot.
- It listens on **all** network interfaces. Newer source has a setting for the address; it is not in 1.22.2.

## Design
### Turning it on
1. If RetroArch's config can be reached (root), the launcher offers to change the setting while RetroArch is closed, with a backup.
2. Otherwise a short page shows the menu path in RetroArch, then **Check** starts a game and asks for its status.
3. The page says that other devices on the same network could then also control RetroArch, and suggests using it on trusted networks. When a RetroArch release has the address setting, the page adds it.

RetroArch keeps its own config (D-3, D-4). The launcher adds no other file.

### Sending
- One small client in shared C++, used from the overlay. Sockets are non-blocking, on a worker thread.
- Only a fixed list of commands is ever sent. The memory, core option and netplay commands are not on it.
- A status question before each action, with a limit of about 200 ms and two more tries. No answer means the actions are shown as unavailable and the setup page is offered.
- The status names the content, so an action is sent only when it matches the game the launcher started.

### Pause
- `PAUSE_TOGGLE` is a switch, so the state is read before and after. If the user had paused, closing the menu leaves it paused.

### Actions
Those listed for RetroArch in section 7.3. State Slot uses the next and previous slot commands, and shows no number unless RetroArch reports one.

### Shaders
- `SET_SHADER` with a preset path. The list comes from RetroArch's shader folder when it can be read, else from presets the launcher keeps in shared storage.
- The choice is kept per system by the launcher and applied after a game starts. It never writes RetroArch's own preset files.

## Files
- `nano/NanoRaCommand.*`, `nano/platform/android/GameActions.cpp`, `nano/NanoMenuGame.cpp`

## Tests
- A fake RetroArch in the tests answers, stays silent, answers late, or reports another game.
- Pause state in all four cases of who paused and who resumed.
- On a device with the released version: every action once, with the result noted (check C14).

## Done when
- Save, load, pause, fast forward, reset, slots, discs and shaders work in both RetroArch builds on two stock devices.
