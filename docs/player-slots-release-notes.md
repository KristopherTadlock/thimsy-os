# Player slots: release notes (draft)

Design: `player_slots_plan.md` (§18 migration, phase 11). For the build
that ships player slots; trim to the release's format. **First built in private test 57**
(padmerge56, PR #145): the whole system compiles and the host tests pass,
but nothing has run on a device yet. Do not publish until a device pass
verifies it.

## Controllers now have players

Every controller gets a player number. The handheld's own controls are
always player 1. With Merge Controllers on (the default), the first
external controller joins them as player 1 and later controllers are
players 2, 3, ... up to 16; with Merge off, external controllers are
players 2 and up. A new controller takes the lowest free number, nobody
is renumbered when one disconnects, and a controller that comes back
gets its old number back if it is free. A number you set by hand lasts
until the handheld restarts. The pads of one wireless receiver (an Xbox
360 receiver, for example) are players of their own too. All of this also
works in normal Android (Boot Android), where the app in front decides
whether players 2 and up are heard.

**Quick Menu → Controller → External Controllers** shows which controller
is which player. Player 1 can change a controller's number there (Left
and Right step it, A opens the full list; **Automatic** hands it back to
the lowest-free rule), press Vibrate (Y) to buzz just that controller,
and a button pressed on any controller lights its row — handy for a
controller with no motor. The built-in controls' row lights too, and
always says player 1. Several controllers may share one player (the row
says who with), and a 17th controller waits, silent, until a number
frees up or player 1 gives it one. A number set by hand is kept until
the handheld restarts, and the controller returns to it after a
disconnect or sleep even if another controller has it then — they share
it until one is moved.

Only player 1 uses Thimsy's menus and hotkeys. Each emulator's own
hotkeys and menu buttons work exactly as before, with one change: a menu
on Back or Guide opens only for player 1, since those are system keys.

## What changed for existing users

- **Controller Enable is on by default** where it was never set, so
  players work out of the box. If you turned it off, it stays off; turn
  it on in Settings → Gamepad Settings to get players. With it off there
  are no player devices, and every controller can use Nano's menus, as
  before. Thimsy's hotkeys and the Back hold are player 1's only: the
  handheld's own controls and, with Merge Controllers on, the first external
  controller. Nothing is bound to a player while it is
  off, and nothing is undone when you turn it off: a known limit is an
  emulator that was bound to a player device while it was on (Dolphin,
  ARMSX2, Flycast, hakuX, M64Plus FZ, Joey64), which may then see no pad
  at all (M64Plus FZ and Joey64 find no matching bound device).
  YabaSanshiro 2 build 8 falls back to a connected pad. Turn Controller
  Enable on if a game sees no controller.
- **The virtual controller's identity is fixed** as "Thimsy Player N".
  The Virtual Device Name and VID/PID settings and the Xbox 360 preset
  are gone. Controller mappings you made under the old name (for example
  a Flycast or hakuX mapping for "Xbox Wireless Controller") no longer
  apply; the built-in layouts are by position, as before.
- **ABXY Swap applies to player 1 only.** Players 2 and up are always by
  position.
- **Single-player emulators take player 1 only** (PPSSPP, Azahar,
  WatermelonDS, SeedlessDS, ScummVM, Vita3K): a second controller no
  longer steers the same character. To play together on one character,
  set both controllers to Player 1 in External Controllers. Vita3K's
  PSTV-mode multiplayer is given up.
- **Merge Controllers** now fills player slots (above) instead of
  merging every controller into player 1. Your on/off choice is kept.
- Emulator player bindings are set up once for you (RetroArch players
  1-8, Dolphin GameCube and Wii players 1-4, Flycast, ARMSX2, M64Plus
  FZ, Joey64, hakuX, YabaSanshiro 2). Settings you chose yourself are
  kept. In ARMSX2, turn Multitap on for a game with 3 or more players;
  with it off, controllers 3-8 join player 1, as ARMSX2 itself does.
  In M64Plus FZ, players are plugged in when the game starts, so a
  controller joining mid-game plays from the next launch.

- **Controller Enable stored as "true":** if an older build stored the
  setting as "true", it shows Off; switch it On once.
- **Brave and Fulguris take player 1 only.** While either browser is in
  front, other players have no input, so two-player web games get player
  1 only, even with Controller Bindings off.

- **Going back to test 56 (private test):** an older build installed
  over this one with its data kept has no "Thimsy Player" controllers, but
  the emulators still name them. There, choose the controller again in
  Dolphin (GameCube and Wii Remote 1) and in any other emulator that sees
  none (Flycast, ARMSX2, M64Plus FZ, Joey64, hakuX, YabaSanshiro 2). After
  you update again, choose "Thimsy Player 1" in the same places: Thimsy
  sets this up only once.

## Per-emulator notes

- **RetroArch multitap games** (SNES, NES, Genesis, 32X, PlayStation and
  friends): multitap is off by default and only enabled for games that
  support 3 or more players at the same time (the list was audited game
  by game; turn-taking games like golf, pinball and board games don't
  get one). For those games Thimsy writes the multitap setting once, so
  players 3+ just work. Your own per-game
  remap or options file is never touched; edit or delete Thimsy's file
  and it stays as you left it. A multi-disc game launched through its
  playlist (an `.m3u`) is covered too: the setting is written for the
  playlist's name as well as for each disc's. Quick Resume plugs in the
  same multitap RetroArch will (the adapter's device types, and for
  PlayStation and PicoDrive games the multitap option from the game's
  options file), so the preview and the game after it agree. If
  RetroArch's folder is on a card or has been moved, the files are
  written in the folder RetroArch actually reads. Saturn and Sega CD games are the
  exception: the games database has no player counts for them, so set
  the multitap by hand in RetroArch for those. PC Engine needs nothing:
  its multitap is always on.
- **Dolphin Wii:** Wii Remotes 2-4 are set up for players 2-4 and stay
  connected even when nobody is holding that player (they send nothing
  while absent). Most games ignore an idle remote; if one counts it or
  shows an extra player, set that remote's Source to None in Dolphin's
  Settings → Wii Input. That edits the global WiimoteNew.ini, so the
  remote stays None in every later game until you set it back there.
  GameCube controllers do come and go with their player.
- **YabaSanshiro 2:** player 2 can join mid-game. Extra controllers do
  nothing in it, menus included. (Needs the Thimsy build 8 mirror;
  until then the shipped build 7 lets an extra controller reach its
  menu.)
