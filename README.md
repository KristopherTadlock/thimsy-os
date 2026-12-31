<p align="center"><img src="docs/thimsy.png" alt="The Thimsy OS mascot: an elf in a thimble helmet, raising a sword" width="160"></p>

# Thimsy OS

Thimsy OS, formerly gamma-os-next-improved, is a modified build of
[GammaOS Next](https://github.com/TheGammaSqueeze/GammaOSNext)
v1.2 (Full edition) for the **Anbernic RG Cube**.

This repository doesn't contain firmware images. It holds the scripts and
file overlays that turn the official GammaOS Next release into the modified
build, so you can rebuild it yourself.

## Base

- Upstream release: [`v.1.2.0-ANBERNICRGCUBE`](https://github.com/TheGammaSqueeze/GammaOSNext/releases/tag/v.1.2.0-ANBERNICRGCUBE)
- Edition: Full (Android 14 / LineageOS 21, with Google Play)
- Prebuilt firmware: none published at the moment; build it yourself (see Building)

## Linux

A Linux build of Thimsy OS for handhelds (Thimsy Base: Buildroot, no Android)
is being written in [`linux/`](linux/README.md), from the same Nano source. No
Linux image is released yet. [`linux/README.md`](linux/README.md) describes the
tree and its build (`linux/build.sh`), and `docs/linux/` holds the design and
the decisions.

## Changes from upstream

Emulators updated to their latest releases (installed on first boot):

| Emulator | Upstream v1.2 | This build |
|---|---|---|
| RetroArch | 1.22.1 | 1.22.2 |
| RetroArch cores | 152 cores, mixed 2023-2025 builds | one core per system (see `mods/retroarch-cores.txt`), the buildbot nightlies pinned in `mods/retroarch-cores.lock` |
| Flycast | 2.5 | 2.7 |
| PPSSPP | 1.19.2 | 2.0 |

The RetroArch cores are cut down to a curated set (see
`mods/retroarch-cores.txt`), which shrinks `retroarch.tar.xz` from 336 MB to
271 MB. Game Boy and Game Boy Advance link-cable play over RetroArch netplay
(local network or internet) is available through the DoubleCherryGB and gpSP
cores. Edit `mods/retroarch-cores.txt` to change the selection.

The cores marked `D - ` in that file are each system's default emulator in
Nano and ES-DE. Where they differ from upstream v1.2's defaults (Daijisho's):

| Platform | Upstream v1.2 | This build |
|---|---|---|
| Game Boy, Game Boy Color | Gambatte | SameBoy |
| Game Boy Advance | gpSP | mGBA |
| NES | Nestopia | Mesen |

PlayStation games run on Beetle PSX HW, which supports RetroArch netplay. It
needs a PlayStation BIOS (for example `scph5501.bin`) in
`/sdcard/RetroArch/system`; PCSX ReARMed, which runs without one, is still
shipped and can be chosen per game or for the system.

RetroArch's core info files are refreshed to match the new cores, and the
PPSSPP core's assets are removed with the core (PSP uses the standalone
PPSSPP app). Its default config is marked as set up for the shipped APK's
version (`scripts/ra_bundle_version.py`), so RetroArch's first start from its
icon doesn't extract the APK's own assets over these files. Mupen64Plus FZ stays at 3.0.335 because newer builds
are only on Google Play.

Other apps:

| App | Upstream v1.2 | This build |
|---|---|---|
| Daijisho | 1.4.80 | removed |
| MiXplorer | 6.64.3 | removed |
| Aurora Store | 4.6.4 | 4.8.4 |
| Firefox | 139.0 | replaced by [Brave](https://github.com/brave/brave-browser) 1.99.55 |
| — | — | [Fulguris](https://github.com/Slion/Fulguris) 2.1.2 (F-Droid build), 1.4.4 base, only on devices with 1.3 GB of RAM or less |

Daijisho and MiXplorer are closed apps with no grant to redistribute them, so
they are removed (`mods/15-update-apps.sh`). Android's home is Trebuchet,
LineageOS's launcher, which both bases ship. Files are managed in Android's
own Files app, or in Nano's File Explorer on the 1.4.4 base.

Brave is the default browser, set by a fresh setup (`mods/15-update-apps.sh`),
so a browser chosen later stays chosen. Setup skips Brave on devices with
1.3 GB of RAM or less; on the 1.4.4 base they get Fulguris, a lighter browser,
as their default instead (the `maxmem:` condition in `apps.list`).

A fresh Brave opens straight to a usable browser: setup (`mods/16-brave-first-run.sh`,
set out in `mods/brave-first-run.hook`) answers its welcome and onboarding pages, the
crash-report choice (usage and crash reports off; Brave's own privacy-preserving P3A analytics and stats ping stay at Brave's defaults, switchable in Brave Settings > Privacy and security), the rating and Rewards promos, and Android's
notification dialog (denied), and blocks sites asking for notifications, location,
microphone or camera by default. It does so only for a Brave that has never run, so an
update or a setup re-run keeps a used profile. The user can still allow notifications in
Android Settings > Apps > Brave, and a site's permissions in Brave's site settings.
Safe Browsing, HTTPS upgrades and Shields are untouched. To get a prompt back, remove its
line from the hook (`OWNER_DECISIONS_45.md`, brave-1 to brave-4). Android only: not on the
Linux build.

Joey64 is the default Nintendo 64 emulator on a fresh install (Nano's N64 system, the
chooser lists M64Plus FZ beside it); there is no RetroArch N64 core any more. Setup
(`mods/49-joey64-first-run.sh`, set out in `mods/joey64-first-run.hook`) gives a Joey64 that
has never run its controller setup by position (N64 A on the bottom button, B on the left,
so ABXY Swap moves it like every other app), its hotkeys on F2, F4, F6 and F8 (the keys
Universal Hotkeys press, and Joey64's own quit moved off Select + Start, which can be
Thimsy's Hotkey Combo), the N64 ROMs folder (`ROMs/n64`) and, when a microSD card is in, its data
folder (saves, states, screenshots) in `emulator_config/joey64` on the card. Without a card
Joey64 asks where to keep its data once. Nano also keeps Joey64's small settings files on
the card (`emulator_config/joey64/app`, Keep Emulator Files on microSD). A Joey64 already
used keeps everything it has, and an updated Cube keeps its saved N64 emulator
(M64Plus FZ) and the old RetroArch core file. Decisions and unproven points:
`OWNER_DECISIONS_45.md`, joey64def-1 to joey64def-8. On the Linux build Joey64 is the N64 and 64DD
default on every device, the 1 GB ones included: the image carries the Linux build of Kristopher's
Joey64 fork (its release 0.2.18-linux3, pinned by SHA-256; not an official Joey64 release). Its first start
gives it the same controls and hotkeys, the games drive's `ROMs/n64` and, on a boot card, its data
folder in `emulator_config/joey64` on the games drive, so saves and states travel with the card
between Android and Linux; Joey64's own library is in Applications; Install Your Own BIOS Files
puts the 64DD IPL in its data folder; and on the RK3566 ARC it can use Vulkan (PanVK) for
parallel-RDP (`docs/linux/DECISIONS.md` CU-JOEY64-LINUX).

Aurora Store comes from IzzyOnDroid, which only keeps recent versions, so its
link in `mods/15-update-apps.sh` will need updating for later builds.
Magisk stays at 30.6, the version the boot image is patched with, and
can update itself after setup. See `mods/15-update-apps.sh`.

**No Google apps.** Upstream's Full image carries Google Play Store, Play
Services, Services Framework, Google's setup and its sync adapters; this build
leaves them all out (`device/phh/treble/lineage_arm64_bgN.mk`). Aurora Store
installs Play apps without them, though apps that need Play Services (Google
sign-in, Firebase notifications, some licence checks) won't work. To add Google
Play yourself: install a Google apps package for Android 14 arm64 that installs
as a Magisk module (the system partition is read-only, so recovery-flashed
packages can't write to it), restart, then register the device at
<https://www.google.com/android/uncertified> with its Google Services Framework
ID, since this build isn't Play Protect certified.

File Transfer (MTP) is the default USB mode (Developer options → Default USB
configuration), so a computer sees the device's storage as soon as it's
plugged in (`mods/25-usb-mtp.sh`).

MTP reads and writes the microSD card (and a USB drive mounted the same way)
on the card's own mount, `/mnt/media_rw/<card>`, not through Android's FUSE
layer (`/storage/<card>`). Through FUSE a new file could wait seconds while the
card wrote, and Windows then stopped the copy for good. The MTP process already
has the card's group `sdcard_rw`; when the card is not mounted that way (or
access is refused), MTP uses `/storage/<card>` as before. Internal storage
stays on FUSE. MediaStore still gets every file MTP adds, renames, moves or
deletes, under its `/storage` path, and apps reading the card through
`/storage` see those changes at once; a file MTP replaces while an app still
has the old one open reaches the next reader as the new file, since review44
round 1 (MediaProvider's FUSE daemon makes a new node for a card file whose
inode changed). `adb shell setprop persist.gammaos.mtp.direct
false` and a replug go back to FUSE for the card. Files of 4 GiB or more copied
to the device arrive at their exact size (the stock code appended up to 3 MiB
of stale data to them). The MTP function's control requests (a computer's
Cancel, Get Device Status, Device Reset) are answered by a thread of their own
at once, and a file's data is read ahead while the card is busy creating it:
before, a create that took seconds on the card left a request unanswered, and
that stopped the whole USB connection, adb included, until the cable was
pulled. mtp_transfer_findings.md has the details.

In Nano mode, Android's "Allow wireless debugging on this network?" and
"Allow USB debugging?" questions are shown by Nano, over its home, its menus
or an app. Focus starts on Deny and the "Always" box is unticked. Allow works
only once the pop-up has been up for a moment, with a new press and release.
B, Back, or 60 seconds without an answer deny. "Always allow on this network"
trusts one access point: another router or Wi-Fi band asks again. SystemUI
and Seedvault are never started in Nano mode, and Android backup runs in
Android mode only. Android mode is unchanged.

A wrong Wi-Fi password is now said so. Joining a network from Settings > Wi-Fi,
the Internet Connection wizard or the first-boot setup shows what happened:
"Wrong password" (and asks for the password again), "Network not found",
"Connection timed out" or "Could not connect". In the wizard the Save page says
"Connecting... Please wait..." until the network is joined, then shows the
result (before, it said "Save completed" at once, whatever the outcome); OK on a
failure goes back to the password with what you typed kept, or tries again.
Back works throughout. A new network that is refused its password is not left
saved. A WPA2 password under 8 characters is refused at once. The Developer
Options switch Wireless Debugging does not turn on without a joined Wi-Fi
network (as Android's own switch): it stays Off and says "Please connect to a
Wi-Fi network". Not tried on a Cube yet (TODO.md, "Wi-Fi connect results and
Wireless Debugging without a network").

Since build 45 Nano also shows, in Nano mode:
- **An app asking for a USB device** (Dolphin with a GameCube adapter, for
  example): a pop-up with the app's name, its package and the device. Allow
  lets that app use that device until it is unplugged; there is no "Always"
  box, so after a replug the app asks again. Deny, B, unplugging the device or
  30 seconds without an answer refuse it, and the app is always told.
- **Plugging in a USB device opens no app**, even one you chose as the
  default in Android mode. Apps are started from Nano; one that then uses the
  device asks as above.
- **"Turn on Battery Saver?"** the first time Battery Saver is turned on from
  Settings' low battery tip: Turn on (pressed like Allow) or Cancel, 30
  seconds. Settings' own Battery Saver switch turns it on without asking.
- **"Turn on the Battery Saver schedule?"** the first time Battery Saver >
  Set a schedule > Based on percentage is chosen: Turn on sets the schedule,
  Cancel leaves it off.
- **Display > Brightness level** opens Nano's brightness bar: Left and Right,
  or a touch on the bar, change it; A or B closes it.
- **Apps' short messages** ("toasts", such as Settings' "You are now a
  developer!") as a banner near the foot of the screen, over Nano or over the
  app. A banner never takes the controller, one shows at a time, and the same
  message twice in a row shows once.
- **Notices** for what Nano mode can't do: screen capture, "Play media to" and
  the contrast dialog ("Not available in Nano mode"), an app reading the
  system log, and a blocked microphone or camera. The battery warns at 20 %
  and at 10 % while it is not charging.
- **Volume changes made by apps** (or Bluetooth headphones) show Nano's
  volume bar. An app opening the Internet panel gets Settings' Wi-Fi page.

Over an app the Quick Menu stays above every pop-up and banner: the Anbernic
button still opens it (pressed on its own), and a pop-up waits until it is
closed (its time keeps running). At the home, where the Quick Menu is the XMB's
first column, pop-ups and banners don't wait for it. In Dual Screen a pop-up the game on the main screen asked for itself (an
emulator's USB permission) shows on the main screen and is answered with the controller; every other
pop-up shows on the Cube's screen and is answered by touch, and the game keeps the controller. A banner
over a game shows on the main screen. Lock screen shortcuts, Wallpaper & style and the
Volume-down + Power screenshot still do nothing in Nano mode. `setprop
persist.gammaos.prompt.enable 0` turns the pop-ups off; every request is then
denied, and no banners show.

The built-in controller reports its face buttons by position, like an Xbox
controller (`mods/27-controller-layout.sh`): the bottom button (printed B)
is A, the right one (printed A) is B, the left one (printed Y) is X and the
top one (printed X) is Y. The vendor's layout reported them by their print,
so games put PlayStation Cross on the right button instead of the bottom one.
RetroArch's profile for the controller and PPSSPP's controls, which were set
for the print, are swapped to match, so they keep Cross on the bottom button.
Nano reads the buttons directly, so in its menus A still confirms.
Controller Enable (gammapad) reads only the vendor's layout, so it swaps the
built-in controller's face buttons itself: apps still get them by position. A
controller that already reports by position, such as an Xbox controller,
passes through as it is, so every controller gives games the same layout.
**ABXY Swap** (off by default) then swaps A with B and X with Y on player 1
only (below). Nano swaps the buttons back as it reads them, so player 1's
printed A confirms in its menus. gammapad tells Nano which layout each face button came from
with an `EV_MSC`/`MSC_SERIAL` event before it.

In short: with ABXY Swap off, every controller reaches apps and emulators by
position. The bottom button is A, as on an Xbox controller, whatever letter is
printed on it. So the same spot gives the same action on every pad, and on the
Cube's own pad the printed letters differ from an Xbox pad's. With ABXY Swap
on, A and B, and X and Y, trade places on player 1, in every app and
emulator (hakuX too); players 2 and up are always by position. There is no
per-emulator exception.

**Written on padmerge56 (PR #145, 2026-12-20), not shipped yet:**
the phases 1-9 and 11 code and docs of `player_slots_plan.md` are in
the branch as patch text and host-side files (planner and
PadSlots core, EventHub slot numbering, gammapad's slot devices, gate,
merger, force feedback, identify/Vibrate and slots file, player-1
menu/hotkey filters, the External Controllers screen, Nano's
readers/runners/settings, provisioning including the RetroArch multitap
table, docs and release notes). The AOSP patch applies cleanly to BASE
(`git apply --cached`) and the host tests pass; nothing has been compiled
against AOSP and nothing has run on a device (the host tests build the new
headers and test files and read the rest of the patch as text). Dolphin is config-only by the
owner's decision (no Dolphin patch; build 3 stands, and Wii Remotes 2-4
stay connected while their player is absent - `player_slots_plan.md`
section 15.3). YabaSanshiro 2 patch 0012 is in its series as build 8 (owner
2026-12-20: "Pin Yabba build eight"), but that build is not yet built,
signed or mirrored, so `mods/added-apps.txt` still pins the complete
thimsy7 until build 8 is built with build 7's key and mirrored in
`app-mirror-2`, when thimsy8 is pinned with its real sha256. No AOSP
build or device pass has
verified this yet (phase 12, needs hardware).

gammapad gives every controller a player number. The built-in controls are
always player 1 and can never be given another number. With **Merge
Controllers** on (the default) the first external controller joins them as
player 1; later controllers are players 2, 3, ... up to 16 (a 17th waits).
With Merge off, external controllers are players 2 and up. A new controller
takes the lowest free number and nobody is renumbered when one disconnects;
a controller that comes back in the same boot gets its old number back if it
is free, and a number set by hand lasts until the handheld restarts. Apps see
one virtual controller per player, "Thimsy Player N", vendor and product ID
`045e:0b13` on every slot. The identity is fixed — there is no Virtual Device
Name setting — so every emulator's player binding (RetroArch's reservations,
Dolphin's ports, the descriptor bindings in Flycast, ARMSX2, M64Plus FZ,
Joey64, hakuX and YabaSanshiro 2) is written once and stays right. How many
players each app gets is in `/system/etc/gammapad/players.txt`: RetroArch 8,
the 4-player emulators 4, YabaSanshiro 2 2, and single-player apps player 1
only (set both controllers to Player 1 to play together on one character).

**Quick Menu → Controller → External Controllers** lists the controllers and
their players. Player 1 can give a controller another number there (several
controllers may share a player), press **Vibrate** (Y) on a controller's row
to buzz just that one, and a button pressed on any controller lights its own
row, so a controller with no motor can still be found. Only player 1 drives
Thimsy's menus and hotkeys; each emulator's own hotkey binds and menu buttons
are left exactly as shipped (a menu on Back or Guide opens only for player 1,
because players 2 and up never send those system keys). See HOTKEYS.md,
"Players".

**Controller Enable** is on by default where it was never set; if you turned
it off, it stays off. With it off there are no players and no Merge:
controllers reach apps as they are, apps number them in the order they see
them, and every controller moves in Nano's menus. Thimsy's hotkeys and the
Back hold are still player 1's alone: the handheld's own controls and, with
Merge Controllers on, the first external controller.

Each player device has exactly the axes a real Xbox Wireless Controller
has: the left stick, the right stick (Z/RZ), the two analog triggers and the
d-pad, nothing else. So apps that map a controller by its axis order (SDL
apps such as Oblivion Recompiled, hakuX and Vita3K) find the sticks and
triggers where a real pad has them. The Cube's own sticks are centred where
they rest (where they settle, also after a push), with a small dead zone
(5%), so a stick nobody touches reads exactly zero and sends nothing.

Rumble goes to the player's own controllers: player 1's to the controller in
use (the one whose button was pressed last; Gamepad Settings → Vibration →
Vibration Device on Auto-detect, the default), and each other player's to
every controller on that player that can rumble — the Cube never buzzes for
player 2. A Vibration Device chosen in that menu gets player 1's rumble
instead. Some controllers can't rumble on this kernel: a pad on USB that the
kernel drives as a plain HID device (the EasySMX X05 in USB mode is one) has
no rumble. The same EasySMX paired over Bluetooth in its Xbox mode can.

### Added emulators

These standalone emulators are added and installed on first boot. Each is
unmodified and distributed under its license; the source for each version is
linked below.

| App | Systems | Version | License | Source |
|---|---|---|---|---|
| Dolphin | GameCube, Wii | 2609-382 (development build) at `a33da0457` with two fixes (built from source) | GPL-2.0+ | https://github.com/dolphin-emu/dolphin/tree/a33da0457293a4eafff6f7f2aabd86c739f4b58c |
| ARMSX2 | PlayStation 2 | 2.9.2 | GPL-3.0 | https://github.com/ARMSX2/ARMSX2/tree/2.9.2 |
| Azahar | Nintendo 3DS | 2127.1.1 | GPL-3.0+ | https://github.com/azahar-emu/azahar/tree/2127.1.1 |
| Joey64 | Nintendo 64 (the default; M64Plus FZ stays as a choice) | 0.2.14 | GPL-3.0+ | https://github.com/JoeysRetroHandhelds/Joey64/tree/v0.2.14 |
| WatermelonDS | Nintendo DS | 0.8.0.rc3 | GPL-3.0 | https://github.com/SapphireRhodonite/WatermelonDS/tree/0.8.0.rc3 |
| SeedlessDS | Nintendo DS | 1.0.1 | GPL-3.0+ | https://github.com/SapphireRhodonite/SeedlessDS/tree/1.0.1 |
| hakuX | Xbox | 1.3.0 at `a7cdb5a` with four fixes (built from source) | GPL-3.0+ | https://github.com/rfandango/hakuX/tree/a7cdb5a975e31730d488c47f6f10440b16c1e6f4 |
| YabaSanshiro 2 | Saturn (an alternative to the default Beetle Saturn core; the default on the Linux build) | 1.20.55, the free build (built from source) | GPL-2.0+ | https://www.yabasanshiro.com/download |
| Vita3K | PS Vita | 0.2.1 (build 4277, mirrored) | GPL-2.0 | https://github.com/Vita3K/Vita3K/tree/2f68c1bf0d44753eddc8263b6a4dd23fcd928f22 |
| ScummVM | Adventure games | 2026.3.0 | GPL-3.0+ | https://github.com/scummvm/scummvm/tree/v2026.3.0 |

Azahar 2127.1.1 updates the 2126.2 of earlier builds in place (same package,
same upstream signature): games, saves and settings stay. Since 2127.0 Azahar
keeps its button maps and settings in `config/config.ini` inside its user
folder instead of its Android preferences; it moves the old button maps there
by itself the first time it starts. Thimsy's F-key hotkeys (save, load, fast
forward, close) and the move of ZL/ZR to the trigger axes now write that file
(only empty hotkey settings are filled, and never while Azahar runs), and the
Button Map reads it. Per-game settings (long-press a game in Azahar's list)
are stored beside it in `config/custom` and win over the global ones for that
game, button maps included. 2127.0 also throws away the old shader cache:
the first minutes of each game may stutter again until it is rebuilt. It plays
the new ROM bundles (`.bcci`, `.bcxi`: a game with its updates and DLC in one
file; `.bcia` installs). Nano lists `.bcci` and `.bcxi` games after a fresh
setup; an install updated from an earlier build keeps its old 3DS file list
for now (TODO.md).

YabaSanshiro 2 (package `org.devmiyax.yabasanshioro2`, the free build) is
installed on the Heavy and Medium profiles as an alternative for the Saturn:
Beetle Saturn stays the default (Nano's Saturn chooser lists it as "Yaba
Sanshiro 2 (Standalone)"). Its author publishes no APK to download (the
website offers Google Play, the App Store and the GPL source), so Thimsy
builds it from that source with `tools/yabasanshiro2` (see "YabaSanshiro 2
from source") and mirrors the APK, its source and its licence in this
repo's `app-mirror-2` release. That APK is signed with a throwaway key, not
Thimsy's. Nano gives it the Saturn folders (YabaSanshiro 2's game folders, see
the emulators' ROM folders below), so every game is in its list the first time
it opens. The free app plays only the first three games of its list from its own
screen (the rest show locked; a subscription or the Pro build unlocks them).
Thimsy's build 7 lifts that limit (patch `0011-every-game-in-the-list.sh`, the
owner's decision of 2026-12-17, OWNER_DECISIONS_45.md romseed53-7), so it lists
and plays every game in its list, and its "add a game file" and SMB import have
no limit either. Its other Pro-only features (cloud backup, cheats, adding a
folder or rescanning from its own menu, starting a game from a shortcut by
content URI) are unchanged. Nano starts a game by file path (the app's own
`FileNameEx`), and the app is on the All files access lists. Setup's BIOS
installer copies the Saturn BIOS into its app folder and sets its BIOS setting (BIOS.md, Saturn);
without it the app runs a built-in BIOS that cannot start most games.
An install updated from an earlier build gets the image's build by itself: Nano
replaces an older Thimsy build in place at the home (its data kept, never while
it runs; a launch through Nano during the install waits for it), as Android
does not take a build of the same version as newer (OWNER_DECISIONS_45.md
owner54-7). On the Linux build YabaSanshiro 2, with Thimsy's own Linux
frontend, is the Saturn default on every device for systems added from then on
(a player already chosen is kept); Beetle Saturn stays a choice where it shows.
Its settings, saves and BIOS are in `/storage/.config/yabasanshiro2`
(`docs/linux/DECISIONS.md` CU-YABA2-LINUX-1).

YabaSanshiro 2 has **custom shaders** (since Thimsy build 6, patch
`0010-custom-shader.sh`). In its Settings (and per game in the game's own
settings), Filter has a **Custom shader** choice, and the setting under it,
**Custom shader file**, picks the shader. The choice is saved as the file's
path, globally and per game like the Filter itself (a game keeps its own; a
game without one gets the global one). The list shows the RetroArch shaders
(`.glsl`, `.slang`) and presets (`.glslp`, `.slangp`) in
`/storage/emulated/0/GammaShader`, the folder Nano's Global Shaders uses
(subfolders too; `#include` and relative paths inside presets work), and the
current choice even when it is elsewhere or gone ("not found"). Copy a
RetroArch shader folder there with its presets. Single-pass shaders and
multi-pass presets both work: up to 16 passes, with filter_linear, the
source/viewport/absolute scales, wrap modes, aliases, PassFeedback, the
`#pragma parameter` defaults and the preset's own parameter values. The app
draws them with its OpenGL ES video core (Thimsy's build has no Vulkan core),
`.slang` ones included (turned into OpenGL ES the way the app's built-in CRT
filters are), at the Saturn's own resolution, in the same 4:3 place on the
screen as the app's CRT filters (as large as fits, centred). A shader it can't
run (LUT textures, the previous frames, more than 256 parameters, a file that
is missing or doesn't compile) is refused and the game shows the plain
picture; `adb logcat -s yabause | grep "Thimsy: custom shader"` says why. With
any other filter the shader code doesn't run at all. Not every `.slang`
shader converts: slang is written for Vulkan, which lets whole numbers and
decimals mix freely (`i < params.TAPS`, `1 - x`); OpenGL ES only allows that
where the GPU has the `GL_EXT_shader_implicit_conversions` extension, and the
"built" log line says whether it is on (`int/float mixing on`). Without it
such shaders are refused ("does not compile"). The list shows at most 2000
files, presets first; it is read in the background, so files copied in while
the settings are open show the next time the list is opened. A file changed
under the same name is read again when a game starts or its settings close.

The [MaliSX2](https://github.com/bmdhacks/malisx2/tree/v0.7.1) 0.7.1 Vulkan
driver (MIT) is the default Vulkan driver in ARMSX2 and Dolphin (owner's
choice, 2026-12-06): first-boot setup pre-installs and selects it, with
ARMSX2's Vulkan renderer and Dolphin's Vulkan video backend, so both start
on it. A copy is in `/sdcard/GPU Drivers/`. To switch back, pick the system
driver in ARMSX2's GPU driver settings, or in Dolphin's graphics settings
under GPU Driver (and OpenGL under Video Backend if you want it). Setup
changes only an app's untouched defaults: an ARMSX2 that already has
settings is left as it is, and in Dolphin a driver you installed or picked
(the system driver too) or a video backend you picked stays, in an install
updated from an earlier build and when setup runs again (a switch between
Nano and Android mode). A Dolphin still on its defaults gets MaliSX2 and
Vulkan then. Dolphin gets them only on a Mali GPU (`/dev/mali0`), and not
while its `Config` folder is moved to a microSD card. hakuX starts with
PanVK instead (see below); pick MaliSX2 or import the ZIP in hakuX's
Settings > Graphics > GPU driver.

Thimsy ships MaliSX2 0.7.1 since 2026-12-16 (owner's choice: the latest
release; 0.6.1 before). What it brings
([0.7.0](https://github.com/bmdhacks/malisx2/releases/tag/v0.7.0),
[0.7.1](https://github.com/bmdhacks/malisx2/releases/tag/v0.7.1)): 4x MSAA,
many more Vulkan features (geometry and tessellation shaders, more formats
and dynamic state), ARMSX2 about 3% faster on average at 2x resolution on
the Mali-G57 family (up to 8-10% in some games, none slower in its authors'
16 games; unchanged at native resolution), and a fresh speed profile for
Android. ARMSX2 throws away and rebuilds its pipeline cache once after the
update, so the first moments of the first game may be slower. An install
updated from an earlier build moves to 0.7.1 by itself: when the home starts
after the update, Nano replaces the 0.6.1 files Thimsy put in Dolphin,
ARMSX2 and hakuX (and ARMSX2's 0.4.0 from older builds) with 0.7.1, in
place, so a game that used MaliSX2 still does, and puts `malisx2-0.7.1.zip`
in place of Thimsy's `malisx2-0.6.1.zip` in hakuX's driver list and in
`/sdcard/GPU Drivers/`. Only Thimsy's own files are changed: a driver you
installed yourself, or the system driver you picked, stays. Nothing is done
while the app is open, or while a game is starting or running: it is done the
next time you are back at the home. Nano does not run in Android mode, so an
install kept in Android mode moves to 0.7.1 at its first start in Nano mode.

Dolphin loads custom drivers on Mali GPUs since upstream commit
[`a8fc326a6`](https://github.com/dolphin-emu/dolphin/commit/a8fc326a6b0e9945919b174aed09a9639b5b10a0)
("Vulkan: Allow custom drivers on Mali devices", 2026-10-28). The 2609-382
build Thimsy ships has it (and `847ac88a9f`, custom drivers on any GPU), so
Dolphin can load MaliSX2 on the RG Cube, and
Thimsy's PanVK build from `/sdcard/GPU Drivers/` too (see below). Dolphin
keeps one custom driver: importing PanVK there replaces MaliSX2 (import
`malisx2-0.7.1.zip` from the same folder to get it back). The stable
2609a and 2609b releases don't have it: they load custom drivers on Adreno
GPUs only.

Azahar 2127.0 and later can load a custom Vulkan driver on non-Adreno GPUs
too (upstream #2767; its GPU driver manager shows a warning first). Azahar
starts on MaliSX2 on a Mali GPU (owner's choice, 2026-12-18): setup unpacks
it where Azahar's GPU driver screen puts the driver in use
(`mods/45-azahar-malisx2.sh`, Azahar's post-install hook), only while Azahar
has no driver of its own, and only once, so a driver you pick there, or the
System driver, stays. It is used with Azahar's default Vulkan renderer (Nano's
DS sharp-bilinear option switches Azahar to OpenGL, which uses the system
driver). An Azahar already installed by an earlier build gets it the next
time setup runs (a switch between Nano and Android mode; after a Clear Data
too, at the next setup run). The zip is put in Azahar's driver list
(`/sdcard/azahar/gpu_drivers`, and Nano lists it in another user folder you
picked before each Azahar launch), because Azahar's driver screen closes
Azahar when the driver in use is not in its list. Not checked on a Cube yet.

[PanVK](https://github.com/zenithblue-oss/panvk-kbase-android/tree/panvk-kbase-v26.3.1)
26.3.1 (Mesa 26.3.0-devel, git 795ca7ff3e), Mesa's open Vulkan 1.4 driver for
Mali GPUs (MIT; license texts in `/system/etc/Mesa-PanVK-licenses`), with
[Thimsy's fixes for the RG Cube](https://github.com/KristopherTadlock/panvk-kbase-android/tree/panvk-kbase-v26.3.1-thimsy8)
(test build 8; [PANVK.md](PANVK.md) explains them), is, on the
1.4.4 base, an alternate Vulkan driver for any app, through Android's updatable
graphics driver. Apps
keep the Mali driver until you switch them: enable Developer options, then in
Settings > System > Developer options > Graphics Driver Preferences pick the
app and choose **Game Driver** (or **Enable for all apps**). Apps built into
the system image always keep the Mali driver. A copy of its driver package is
in `/sdcard/GPU Drivers/` for hakuX, Dolphin and other emulators that import
one. The stock 26.3.1 release build shows no picture on the RG Cube (sound
over a black screen): its Android swapchain needs a gralloc mapper the Cube
does not have (only a HIDL one) and a sync_file export the Cube's Mali (JM
kbase) kernel driver lacks. Thimsy's build 8 (`Mesa-PanVK-26.3.1-thimsy8.zip`)
works around both, and it is the build Thimsy ships, in `/sdcard/GPU Drivers/`
and as the Game Driver: hakuX runs games with it at their 30 or 60 fps, and
Dolphin loads it. Setup copies the zip to `/sdcard/GPU Drivers/` only on a
fresh setup, so an install updated from an earlier build may have only the
stock zip there: copy `/system/etc/Mesa-PanVK-26.3.1-thimsy8.zip` there and
import that one.
Treat PanVK as experimental: longer play and the Game Driver slot are not
checked yet. A game can run better or worse than
on the Mali driver; switch the app back to **Default** the same way.

hakuX starts with PanVK (thimsy8) on a Mali GPU, such as the RG Cube's
(owner's choice, 2026-12-06), on both bases. hakuX has no driver setting to
write: first-boot setup unpacks the zip where hakuX's Settings > Graphics >
GPU driver puts the driver in use, and puts PanVK's and MaliSX2's zips in
that screen's list, so MaliSX2 or the System driver is one tap away there.
Setup does this only while hakuX has no driver and no driver package of its
own, and only once: an install updated from an earlier build keeps a driver
you added, and the System driver stays once you pick it. A hakuX still on
its untouched System driver gets PanVK the next time setup runs (a switch
between Nano and Android mode). A device without `/dev/mali0` keeps the
system driver.

hakuX is built from its source at commit `a7cdb5a` (newer than its 1.3.0
release), which adds custom Vulkan drivers on Mali GPUs, with four fixes
(`tools/hakux/patches`), each an upstream commit:

- Halo's campaign loads without running out of low memory
  ([rfandango/hakuX#40](https://github.com/rfandango/hakuX/pull/40));
- retired render targets stay alive until the GPU work that reads them is
  done ([BoxForever `ffc9e29`](https://github.com/Wannamingo/BoxForever/commit/ffc9e29811836b09ec6612af816c262e61cb8ee9));
- trimmed ISOs: disc files are found however deep a directory's table goes
  ([rfandango/hakuX#47](https://github.com/rfandango/hakuX/pull/47));
- contiguous allocations no longer leak pages (SvC Chaos's gray screen)
  ([faux123/hakuX `7464936`](https://github.com/faux123/hakuX/commit/7464936119370dfa79f8b220d2b937ece811e7d1)).

`tools/hakux/patches` also has a fix of Thimsy's own, for the next hakuX
build (`thimsy2`, not built or mirrored yet): a game is no longer closed when
the display changes under it. A monitor has its own density (284 dpi at
1440p), and a new density made hakuX's game screen again, which ended the
game (a game moved to a monitor, or a monitor's new mode).
hakuX is not patched for the hotkeys: save and load state are in its menu
(Back), and the Universal Hotkeys do not offer them for hakuX until a hakuX
release has a key or command for them (OWNER_DECISIONS_45.md, hakuxsave52).

It is the release variant, built by `tools/hakux` (see "hakuX from source"),
signed with this project's key and mirrored in this repo's `app-mirror-1`
release as `hakuX-1.3.0-a7cdb5a-thimsy1.apk`, with its corresponding source
(`-source.tar.xz`: hakuX with the fixes applied, its FEX submodule, its native
dependencies at the revisions the build used, and `tools/hakux`) and
`-build-manifest.json`.

This build is signed with a new key (the one earlier builds were signed with
is lost), and Android updates an app only with an APK signed with the same
key. So a hakuX from an earlier Thimsy build (upstream's 1.3.0 in Thimsy 1.0,
or a test build) is not updated in place by an Update install: hakuX keeps
the old build until it is uninstalled, which deletes its data (back up your
saves with hakuX's own backup first), or until a Full install.

On the 1.2 base (test 40 and every build without `SYSTEM_IMG`), added apps
are installed only by the first-boot setup, which an Update never runs again:
an Update never reinstalls hakuX, whatever its key, and after uninstalling it
the Cube has no hakuX. So after an Update, back up hakuX's saves, uninstall
it, then run `adb shell pm install /system/etc/hakuX-1.3.0-a7cdb5a-thimsy1.apk`;
or do a Full install.

hakuX reads only folders picked in Android's folder picker, so on the 1.4.4
base first-boot setup gives it `ROMs/xbox` on internal storage that way, through
system_server, with settings naming it: hakuX skips its first-start setup.
After that Nano keeps hakuX's games folders to the Xbox system's folders in
Game Settings (in `ROMs` or anywhere else on internal storage, a microSD
card or a USB drive) each time the systems are saved and when the home starts, while
hakuX is closed. A card that is out keeps its folder; folders you add in
hakuX stay, after Nano's. Some places can't be given to hakuX: a whole card,
anything in `Android`, `DCIM`, `Documents`, `Movies`, `Pictures`, `Recordings` or
`Nano Backup` and a network share. If the Xbox system has only
such a folder, hakuX asks for a games folder: move the games, for example to
`ROMs/xbox`.

[Shattered Pixel Dungeon](https://github.com/00-Evan/shattered-pixel-dungeon/tree/v4.0.2)
4.0.2 (GPL-3.0), the full game, unmodified, is installed too, so Android Games
starts with a game. It plays with a controller and fits the square screen.

Edit `mods/added-apps.txt` to change the apps.

[SeedlessDS](https://github.com/SapphireRhodonite/SeedlessDS) 1.0.1
(GPL-3.0-or-later; its core is
[SeedlessDS-Core](https://github.com/SapphireRhodonite/SeedlessDS-Core)) is
installed next to WatermelonDS, which stays the default for Nintendo DS. It
comes from WatermelonDS's developer, and its core is reconstructed from
DraStic r2.6.0.4a; its author allows its free distribution. Choose it for
Nintendo DS or DSi in Nano's Game Systems editor. Nano starts each game in it
by its file path, the universal hotkeys bind its quick save, quick load and
fast forward, and Install Your Own BIOS Files gives it the DS BIOS and a
256 KB firmware from your own dumps.

DraStic, the closed app GammaOS ships, is not included, and neither is the
DS player GammaOS built on its library. A DraStic you install yourself is an
app like any other: it starts from Applications, or as the Nintendo DS
emulator of Nano's Game Systems editor, and Nano gives it no hotkeys, button
map, BIOS files, settings sync or storage access of its own. What the old
player left on a device is not touched: its saves, states and cheats stay in
`drastic-nano` on internal storage (or in the folder you had picked), and a
card keeps `emulator_config/drastic` and `emulator_config/drastic-nano`. If
Move Emulator Files had moved DraStic's folder to the card, DraStic still
points there; after a change of card, pick the folder again in DraStic.

#### DS and 3DS screen layouts

Nano sets the screen layout of WatermelonDS, SeedlessDS and Azahar (3DS) each
time it starts a game in them, so the two screens fill whatever screen you play
on: the Cube's square screen, a monitor at 720p, 1080p, 1440p or 4K, or any
screen size of the other GammaOS devices. Pick the layout in two places:

- **Game Systems > (Nintendo DS or 3DS) > Screen Layout** and **Swap Top and
  Bottom**: for every game of that system. These rows show while the system's
  emulator is WatermelonDS, SeedlessDS or Azahar.
- **Game Options > Screen Layout** and **Swap Top and Bottom**: for one game.
  "System Default" uses the system's choice.

The layouts:

| Layout | What you get |
|---|---|
| Auto (the default) | Big + little, arranged to suit the screen, for the DS and the 3DS alike: side by side on 4:3 and wider screens, stacked on square screens like the Cube's and taller ones. The top screen is the big one. |
| Single Screen | One screen, as big as it fits. Swap shows the touch screen instead. |
| Stacked | The two screens one above the other, at the same scale. |
| Stacked Big + Little | A big screen with a little one under it, centred. |
| Side by Side | The two screens next to each other, at the same scale. |
| Side by Side Big + Little | A big screen with a little one to its right, centred (SeedlessDS: in the bottom right corner). |
| Emulator's Own | Nano writes nothing: the emulator keeps its own layout. |

**Swap Top and Bottom** puts the touch screen first (the big, upper or left
one). The little screen is never smaller than a third of the big one. There is
no gap between the screens and no integer scaling: the screens keep their shape
and use the whole screen. On the Cube, Auto gives a 720x540 top screen with a
240x180 touch screen under it; at 1080p, a 1440x1080 top screen with a 480x360
touch screen beside it. SeedlessDS uses its own side by side layouts, whose big
+ little screens are about 4% smaller (1382x1037 and 461x346 at 1080p).

**During a game: L3 swaps the screens, R3 goes to the next layout** (owner
decision 2026-12-16), in WatermelonDS and Azahar. R3 goes through Single
Screen, Stacked, the big + little layout, and Side by Side (WatermelonDS: both
big + little layouts, Stacked Big + Little then Side by Side Big + Little).
Nano binds the two buttons in each emulator's own controls; a button you
already use there, or a bind you set yourself, is left as it is. What they
leave behind:

- **WatermelonDS** forgets L3's swap when the game closes. R3's layout it
  keeps for that game (its own per-game layout), and that wins over Nano's
  choice for the game from then on: Nano's Screen Layout and Swap Top and
  Bottom, and Auto's change between stacked and side by side when you dock,
  no longer apply to that game. Nano's Game Options then shows "Set in
  WatermelonDS (...)" for it, from the game's next start. To hand the game
  back to Nano, set its layout to "Use global layout" in WatermelonDS's game
  settings.
- **Azahar** keeps both. At the next start Nano takes them as your choice:
  the game's Screen Layout or Swap Top and Bottom if the game has its own in
  Nano, else the Nintendo 3DS system's, and Nano's menu shows it. If you
  changed that game's or the 3DS system's choice in Nano in between, Nano's
  choice wins. A layout picked in Azahar that R3 does not go to (Hybrid,
  Custom) still makes Nano stand back, as below. After L3, R3's big + little
  stop keeps the unswapped proportion until the next start (the little screen
  may be a little smaller than Nano's).
- **SeedlessDS**: L3 swaps the screens and R3 changes between Side by Side and
  Side by Side Big + Little (with Single Screen, R3 does nothing). It keeps
  both, and Nano leaves its layout alone until you pick one in Nano or go back
  with the same button. With Stacked and Stacked Big + Little, so on the
  Cube's own screen by default, the two buttons do nothing: SeedlessDS has no
  such layouts, Nano moves its screens there, and it cannot swap moved screens.
  Use Swap Top and Bottom and Screen Layout in Nano. The same goes when you
  moved the screens yourself in its Edit controls.
- **Dual Screen**: L3 swaps which screen is on the monitor; R3 does nothing
  (one screen on each display whatever the layout).
- **With the hotkey combo on L3 + R3** (it is off by default) they work the
  same, as the button is let go: the emulator never sees the combo. In Azahar, if you
  set its own hotkey Enable button, hold it with L3 or R3.
- **A button you give to something else later** in the emulator's own
  controls (for example Azahar's Home on L3) takes Nano's L3 or R3 bind off
  at the next start, so the button does only what you chose.

A change in Nano's menu applies **the next time the game starts**. Docking or undocking
during a game: WatermelonDS switches to the right size by itself (on Auto, also
between stacked and side by side), Azahar refits the same layout, and
SeedlessDS refits its own side by side layouts and keeps the old screen's
stacked ones until you restart the game.

**Your own layout always wins.** If you change the layout inside the emulator
(WatermelonDS's layout editor or picking another layout, SeedlessDS's Edit
controls or its layout setting, Azahar's layout menu outside R3's layouts), Nano stops
writing that emulator's layout, and Screen Layout shows "Emulator's Own
(changed in ...)". Pick a layout in Nano again to hand it back. A layout you
already had before this update (a WatermelonDS custom layout, SeedlessDS
screen nudges or its own screen layout setting, an Azahar Custom layout) is
kept the same way. A memory card used in another GammaOS device brings that
device's layout with it; Nano recognises its own layouts for other screen sizes
and redoes them for this screen. A game's own
settings inside the emulator (WatermelonDS's per-game layout, SeedlessDS's
per-game settings, Azahar's per-game file) also win.

**Dual Screen** (a monitor plugged in and the Cube's screen on): one console
screen on each display, whatever the layout: the top screen on the monitor (the
main screen, where the game and the controller are), the touch screen on the
Cube. Swap Top and Bottom puts the touch screen on the monitor and the top
screen on the Cube, where touch then does nothing. The overlay and menus on the
Cube never pause the game, and the controller stays on the game. With the
Cube's screen as the main screen, the top screen is on the Cube and the touch
screen on the monitor. A device with two built-in screens gets one console
screen on each. SeedlessDS shows both screens on the main screen in Dual
Screen until a device test confirms it picks the right display
(`persist.gammaos.ds.seedless_dual`, off).

**Sharp pixels.** SeedlessDS uses its built-in sharp bilinear filter (even
pixels without blur, no extra cost). WatermelonDS uses Thimsy's own
sharp-bilinear shader (on unless `persist.gammaos.ds.melon_sharp=0`; its speed
on the Cube is not measured yet). Azahar can use Thimsy's post-processing
shader, which needs OpenGL (`persist.gammaos.ds.azahar_sharp=1`, off: Azahar
starts on Vulkan with MaliSX2).

**Sharp bilinear in the other emulators** (owner's choice, 2026-12-18). Nano
copies Thimsy's border shader (sharp bilinear with a thin near-black edge that tells
Sharpen Pixels where the picture is; since 2026-12-28, before it RetroArch's
sharp-bilinear-simple, which is still there to pick) into
`/storage/emulated/0/GammaShader/thimsy` and sets it, once, where an emulator
takes it: YabaSanshiro 2 (Filter: Custom shader, the `.glslp`) and RetroArch
(global presets in `RetroArch/config`, shaders on). Dolphin (Output Resampling:
Sharp Bilinear), PPSSPP (Sharp Bilinear Upscaler; the border shader on Linux) and Joey64 (Shader: Sharp
pixels) get their own built-in sharp bilinear, as they don't load RetroArch
shaders. Each is set once: a choice you make in the emulator afterwards stays.
Not set: Azahar (OpenGL only, see above), ARMSX2 (pick Bilinear (Sharp) in its
settings), ScummVM, and the emulators without such a filter (Flycast, M64Plus
FZ, hakuX, Vita3K). With Nano's Global Shaders on as well, the picture is
filtered twice; use one or the other (OWNER_DECISIONS_45.md owner54-6).

Limits: On Android SeedlessDS's in-game "Swap screens" and layout buttons, L3
and R3 too, misplace the screens with these layouts (use Swap Top and Bottom in
Nano instead). WatermelonDS layouts
are made for every screen size Thimsy can run at (the device's screen and the
four monitor sizes); at another size WatermelonDS uses its own default layout.
Nano writes WatermelonDS's layouts only for its version 0.8.0.rc3 and
SeedlessDS's only for its version 1.0.1; other versions keep their own.
On 640x480 screens a same-size 3DS side by side is a little smaller than the
3DS's own pixels, so Auto never picks it.

`ds_layouts_plan.md` ("Build 53: screen profiles") has the details and how to
make your own layouts.

### ES-DE

Building with `ESDE_APK=/path/to/ES-DE.apk` adds
[ES-DE](https://es-de.org) as the home app (`mods/37-esde.sh`). ES-DE's Android app is paid
and partly closed source, so its APK isn't in this repository; the build
takes it from that path and checks it's the version the build is set up for
(3.5.0). First-boot setup installs it with storage access, makes it the home
app, and puts its settings and game lists in `/sdcard/ES-DE`:

- the ROMs folder, `/sdcard/ROMs`, and the touch overlay turned off;
- for each system, the build's default emulator: the `D - ` core from
  `mods/retroarch-cores.txt` or the standalone app (`mods/esde-emulators.txt`);
- the pack-in games, with KłełeAtoms launching from its folder and Beneath
  a Steel Sky as the `.scummvm` file ES-DE launches ScummVM games with.

ES-DE's first start still runs its setup screens; choose the default folders
(`ES-DE` and `ROMs` on the internal storage) to use these settings. GammaOS's
Magisk module for an ES-DE theme download error on some devices
(`MAGISK_ES-DE_fix.zip`) is copied to `/sdcard/Download`; install it in
Magisk only if theme downloads fail with "Failed to lock file".

Each emulator's own ROM folders follow the ROMs folder of ES-DE. When ES-DE's
ROM directory changes (picked in ES-DE's settings), a ROMs folder is imported in
Game Systems, or the ES-DE card's systems are imported, Nano adds each system's
folder to the ROM folders of every installed emulator that can play the system
(not only the one chosen to play it): ARMSX2's game
folders, Dolphin's game paths (GameCube and Wii folders), RetroArch's file
browser start folder (the ROMs folder, in its default config and in the one its
launches use on the card), PPSSPP's pinned folders and the folder its Games tab
opens at (while that is one of PPSSPP's own default places), Azahar's game folder, Flycast's game folder
(`Dreamcast.ContentPath` in its `emu.cfg`, only while empty), WatermelonDS's and
SeedlessDS's ROM folders, and YabaSanshiro 2's game folders. The system folders are looked for in ES-DE's ROM directory as well as in Nano's usual places. Opening such an emulator directly lists the games, and
its per-game settings can be changed in the emulator's own menus without adding
folders by hand. Nano only adds: a folder you named in an emulator stays, a
RetroArch or Azahar folder you set is not changed, nothing is added twice, a folder you
remove in an emulator is not added back (Nano keeps a record of what it offered),
an emulator that is running is left until it closes, and a settings file is copied
once to `Nano Backup/emulator-seed/<app>/<its folder, / as _>/` before its first edit. A settings
file that does not exist yet (the emulator never ran) is never created: the
folders go in after its first start, which Nano waits for (it looks again every
half minute for ten minutes after the home starts, then at each home start or
closed game). On a fresh install the system folders do not exist yet, so for an
once to `Nano Backup/emulator-seed/<app>/` before its first edit. A settings
file that does not exist yet (the emulator never ran) is not created for most
emulators: the folders go in after its first start, which Nano waits for (it
looks again every half minute for ten minutes after the home starts, then at
each home start or closed game). Two are different, because they read a missing
file as "nothing set yet": Nano makes SeedlessDS's library file
(`rom_library.xml`, its `folders` list) and YabaSanshiro 2's settings file when
the app has none (never opened, or its data cleared), so their game lists are
there the first time you open them. A file that is there but cannot be read is
never replaced. SeedlessDS gets the DS folders as if picked in its folder picker
(it lists the game files directly in each folder, not in subfolders, and reads
them again each time its library opens); folders you added in the app stay as
they are. YabaSanshiro 2's game folders (its `pref_game_directory` setting) get
the Saturn folders as plain paths (it has All files access; its own default
games folder stays scanned too); before writing them for the first time Nano
also sets its version note (`app_metadata.xml`), because the app resets every
setting at a first start that finds settings and no note. YabaSanshiro 2 scans
its folders itself each time its list opens (it reads each new game's header
once, no download; Thimsy's build 7 has no three-game limit: see YabaSanshiro 2
above). When
Nano makes its settings file, the app's own default games folder
(`Android/media/<package>/games/`, and the card's) is not written into the list
of folders its settings screen shows, as the app would at a normal first start;
it is still scanned (the app always adds it), so no game is missing. On a fresh install the system folders do not exist yet, so for an
installed emulator of its own (ARMSX2, Dolphin, Azahar, WatermelonDS, Joey64, Flycast) Nano
makes the system's folder (`ROMs/ps2`, `ROMs/n64`, in ES-DE's ROMs folder when it
has one) and lists it, so the emulator is set up before the first game is copied
in; a folder you delete is not made again. Joey64's folder list is seeded too.
M64Plus FZ has no folder setting: Nano writes its game library for it instead
(`files/romInfoCache.cfg`, the file its own scan fills), so it opens with every
N64 game listed, named and with its box art, with no scan and no download. The
names are the ones Nano shows (ES-DE's, yours, or the file name without its
tags); the box art is what is already on the device (ES-DE's covers, Nano's
scraped box, ES-DE's mix images), copied into the app. Each ROM is read once on
Nano's background thread at the home (to get the number the app knows the game
by) and remembered, so later runs read only new or changed files; the reading
stops while a game or app is in front and goes on at the home. Games the app
already listed, the time you last played each game, a cover you picked in the
app and a game you removed from its library are left as they are; Nano removes
only games it added whose file is gone. The N64 folders are given to the app as
if picked in its folder picker, and the file is written only while the app is
closed. A game started from Nano and from the app's own list keeps its saves in
the same folder (the one Nano's starts have always used). A library file Nano
cannot read is never written over.
See OWNER_DECISIONS_45.md, romseed, romlib52 and romseed53 (romseed53-7 for
SeedlessDS and YabaSanshiro 2). An emulator reinstalled, or its data cleared, with its settings brought back
from the card is given its listed folders again (WatermelonDS, ARMSX2 and
Dolphin list only folders they hold a grant for; Nano reads what they hold
from Android's own record).

Without `ESDE_APK`, the 1.2 build has no game frontend: the home is
Trebuchet, and games start from RetroArch and the emulator apps.

### 1.4.4 base and the Nano home

Building with `SYSTEM_IMG=/path/to/system.img` uses a GammaOS Next 1.4.4
system image built from GammaOS's source
([GammaOSNextDistribution-14](https://github.com/TheGammaSqueeze/GammaOSNextDistribution-14),
target `arm64_bgN`) in place of the release's 1.2 system. The RG Cube's
vendor, kernel and bootloader stay. The changes above apply to it too, adapted
to 1.4.4's zstd payloads and its app list (`/system/etc/gammaos/apps.list`),
except ES-DE's app: GammaOS Nano is the home. Beneath a Steel Sky's files ship
in `/sdcard/ROMs/scummvm/Beneath a Steel Sky/`, beside its `.scummvm` file
(which holds its ScummVM ID, `sky`), in place of ScummVM's own storage:
first-boot setup adds it to ScummVM's game list by that path, and
RetroArch's ScummVM core, which isn't shipped, reads the same copy once its Online Updater downloads it.

Apply the Thimsy patch series to the source tree before building the
system image: concatenating the parts `patches/thimsy/series` lists, in
order, gives the logical patch (`. tools/nano-tree/patch_series.sh;
thimsy_patch_cat . | git -C <tree> apply -`). It
fixes GammaOS Nano bugs:

- settings that are switches or choices, Performance Mode among them, opened
  as a 0-255 slider that did nothing;
- Nano's settings had no Fan Speed; they get Fan Speed, and Secondary Display
  Apps for devices with a second screen;
- in the ES-DE theme the X, Y, shoulder, trigger and stick-click buttons its
  help bar shows did nothing, or acted on the hidden XMB menu, and Y could not
  take away a favourite imported from ES-DE's game lists;
- Nano's File Transfer (MTP) only worked while a full-screen "MTP Active"
  screen stayed open;
- File Transfer (MTP) stopped answering about an hour after a computer
  connected, and adb over USB went offline with it: Android's app freezer
  froze the process that serves MTP (com.android.mtp's MtpService, in
  `android.process.media`), whose started service counts for only 30 minutes
  and which Nano's minimal boot no longer runs as persistent. Android's USB
  service now keeps MtpService bound while a computer has MTP or PTP set up,
  and lets it go when the cable comes out or the mode changes (no wakelock).
  With USB debugging off, charging only is still MTP to Android (with the
  files locked), so there it stays bound until the cable comes out;
- on the first boot, games could not be started from ES-DE's game lists until
  another app had been opened or the console restarted: ES-DE's launch did not
  clear a leftover search, as the XMB's launches do, so it looked for the game
  in empty search results;
- in Nano mode, with no system bars, apps saw the square screen as portrait
  and took their portrait layouts: Dolphin drew its game in the top half,
  leaving the bottom half for touch controls. A square screen now counts as
  landscape when the device's orientation is landscape, as GammaOS already did
  for the RG Rotate;
- the Wi-Fi and Bluetooth wizards' result screens (Save completed, the
  connection test result, Register completed), in setup and in Settings,
  showed B for OK, but B went back a screen; they now show A, which continues;
- small text in the theme's own fonts (the game list's font, ES-DE's
  default face) was fully hinted, which left its edges stair-stepped; glyphs are now
  light-hinted, snapping only vertically.

It also changes Nano:

- **Quick Menu:** Power, Global Shaders, Notifications, Wi-Fi, Bluetooth,
  Display (Screen Brightness and the External Display submenu, the same as in
  Display Settings), Device (Performance Mode, Fan Speed, RGB, EQ, Quick Resume,
  Deep Sleep Mode and, last, System Information, the same page as in Settings;
  B goes back to Device), Controller (Controller Bindings, ABXY Swap, External
  Controllers, DPAD/Analog Swap, Global Sensitivity and stick inversion) and Kiosk Mode. Kiosk Mode is
  the last row while it is off, and the first, as **Kiosk Mode (ON)**, while it
  is on. While a game or app has focus (one Nano started, or one opened any
  other way, and really running and in front: not an app left running in the
  background behind Nano's home, nor one whose process has died), **Close
  Game** or **Close App** is the first row; the cursor
  lands on the row under it, and it asks first (*Close Game?*, with **No**
  selected), so a stray press never closes anything. Over a running app
  Display also has Screen Orientation. The Quick Menu, the Applications view
  and the button map freeze the game or app under them (Android's cached-app
  freezer, through system_server's `thimsy_app_control`), so it stops using
  the CPU and GPU while the menu is up and carries on where it was when the
  menu closes. Its sound is paused before the freeze and started again after
  the thaw, and checked twice (0.3 s and 1 s later) that it really plays;
  opening the menu again right after closing it pauses the sound that was
  just started, so the game's sound comes back every time. A game whose sound
  cannot be paused this way (AAudio: ARMSX2, Dolphin) keeps its sound stream
  in Android's mixer, playing silence, while it is frozen, so its sound also
  comes back at once. Wi-Fi offers On, Off and Scan, and the row under it
  shows the network you are connected to, with its signal bars. Android's own
  Settings app is in **Settings → System Settings → Android Settings**, and
  GammaRGB and GammaEQ are named RGB and EQ.
- <a id="cpu-quick-menu"></a>**CPU Quick Menu:** when a game holds the GPU so
  the overlay can't draw, `nano-rescue` (a small process with no GPU code)
  shows a plain Quick Menu drawn by the CPU instead, freezes the game, and
  offers Close Game / Close App, Resume, Restart and Power Off (each but
  Resume asks first). It closes the game through system_server, or directly
  when that is stuck too. It draws above everything on the screen that shows
  (the monitor while it is the main screen; in Dual Screen, the Cube's screen
  while Nano's own Quick Menu is there) and moves with it; a monitor or
  dock connecting, which can hold the screen's frames for a second or two, is
  not taken for a lock-up. **Settings → System Settings → CPU Quick Menu**
  turns it on for every Quick Menu press, for testing; the GPU Lock Test app
  (`tools/gpu-lock-test`, not in the image) locks up the GPU on purpose.
  Keys, and the blind A, Right, A close: [HOTKEYS.md](HOTKEYS.md#when-a-game-locks-up-the-graphics-the-cpu-quick-menu).
- **Quick Resume** (Game Settings, and Device in the Quick Menu) is On by
  default (`persist.gammaos.nano.quick_resume`): a game still running when the
  console is shut down or restarted starts again at the next boot. On Thimsy
  for Linux a RetroArch game is saved for this only at the shutdown or
  restart, so RetroArch's own Auto Save State and Auto Load State are off
  there unless you turn them on, and leaving a game writes no state.
- **Settings lists:** a setting's name too long for its row wraps onto a second
  line, and a choice too wide for the side panel is drawn smaller to fit.
  **System Information** (Settings → System Settings, and the last row of
  Quick Menu → Device) shows under System Software what the device runs: the
  release, such as "Thimsy 1.0a test 40", the commit of this repository the
  build was made from, such as "Commit 373a8f8", and the LineageOS version,
  such as "LineageOS 21.0".
- **Anbernic button:** opens the Quick Menu when it is released, on the home
  screen and over a running game (pressing it again, or B, goes back to the
  game). Over a game the game is paused while the Quick Menu is up, by default
  ([HOTKEYS.md](HOTKEYS.md#the-game-pauses-under-the-overlay)). The RG Cube reports it as F10. **Toolbox → Anbernic Button Opens Quick
  Menu** gives the button back to games. On other handhelds the menus name the
  button as it is printed there, such as Mode, Home or Menu, or Back where Back
  doubles as it ([HOTKEYS.md, Devices](HOTKEYS.md#devices)).
- **Universal hotkeys:** in a game, hold the Anbernic button and press R1 to
  save, L1 to load, R2 for fast forward, L2 for rewind, the left face button
  for the next disc of a multi-disc game ([Multi-disc games](#multi-disc-games)),
  or hold it on its own for 3 seconds to quit, in every emulator that can (**Gamepad Settings → Hotkeys** changes the buttons
  and lists what each emulator supports). They work from the first game, also
  right after an install or a Clear Data: Nano binds the keys in the emulator's
  own files before it starts it, and makes the key file, as the emulator would
  with its defaults, where the emulator only makes it later (WatermelonDS,
  SeedlessDS, ARMSX2, M64Plus FZ). [HOTKEYS.md](HOTKEYS.md) describes
  it; `mods/55-hotkeys.sh` installs the emulator profiles from `mods/hotkeys`.
- **Power button:** held for 7 seconds, it shuts the console down, on every
  home. A small service (`nano-powerwatch`) backs that up apart from Android
  and Nano: held 12 seconds with no shutdown started, it asks init for one, and
  a shutdown still running a minute later is ended by powering off from the
  kernel. Only the power chip's own long-press cut-off covers a frozen kernel.
- **Screen timeout:** Nano's menus follow Settings > Display > Screen timeout
  (4 minutes on the Cube by default): left alone, the screen dims about 7
  seconds before the timeout and then sleeps, and a press while it is dimmed
  brightens it again. Navigating never dims it, holding a direction to scroll
  a long list included. Nano's home (the cold-boot home included) runs this
  timer itself, since it reads every button, d-pad, stick and touch itself and
  Android sees none of its d-pad, stick or touch; Android's own timeout waits
  for it (`sys.gammaos.nano.own_timeout`). The resident overlay leaves the
  timeout to Android: the pad input Nano reads counts as activity for Android
  even while its menu hides it from the game behind (InputDispatcher reports
  it, at most once a second; `GammaosDroppedActivity.h`; a stick or trigger
  counts when it moves, so a pad whose triggers rest at -1 does not keep the
  screen on), and Nano holds the screen on while a direction is held to
  scroll (Android sees only its first press). The screen stays on, whatever
  the timeout, in a
  game or app Nano started, a DS game, a video in Nano's player, the setup
  wizard, and while Nano is busy with a file copy over USB (MTP), a scrape, a
  folder copy, a move of emulator files to the card or a system update; the
  timeout counts again from the moment they end
  (`GammaosNanoScreenPin` in PowerManagerService). Music lets the screen
  sleep. A slide close and a Power press still sleep at once. Docked and in
  Dual Screen every screen sleeps together, on the same timeout
  (`NanoIdlePolicy.h`), but only the Cube's own screen dims first: a monitor
  has no backlight Nano can lower, so it goes from its full picture straight
  to black at the timeout (a known gap). Before test 44 the menu never slept.
- **Setup's time zone step:** with an internet connection, the clock is set
  from the internet and the time zone is looked up from the connection's IP
  address (ipapi.co, or ip-api.com if that fails) and selected on the globe,
  to confirm or change. A US time zone defaults to MM/DD/YYYY dates and the
  12-hour clock; elsewhere the defaults stay DD/MM/YYYY and 24-hour.
- **USB:** File Transfer (MTP) is applied each time a computer is connected,
  from boot onwards, and kept up while it stays connected. Android keeps the
  process that serves it from being frozen for as long as the computer has it
  set up.
- **Back at the top level opens the games**, in every Home Theme: Thimsy XMB
  moves to Game, DSi Menu and Minima open Game's list of systems, and ES-DE
  shows its platforms list. Over a running game it returns to the game, and
  with Game hidden in Home Categories it does nothing.
- **ES-DE theme:**
  - The settings screens, the Quick Menu and Applications have the Minima
    theme's look; the game menus keep ES-DE's.
  - Back (or a swipe down) at the platforms list opens the root menu of the
    Minima theme: Quick Menu, Settings, the media categories and Game, which
    leads back to the platforms list, as Back there does. **Thimsy Settings**,
    the last row of the Start menu, opens it too. Over a running game Back at
    the platforms list returns to the game.
  - **Applications** and **Recently Played** are platforms after the game
    systems. Applications opens the grid of installed apps; Recently Played
    lists the games played last, which start with their own system's emulator.
    Each has a switch in Game Systems, after the systems (A or X).
  - **ES-DE Media Folder** (Theme Settings) is ES-DE's game media directory, so
    covers, screenshots and manuals can live on the SD card. Nano's own scraped
    art already can (Boxart Scraper → Boxart Folder).
  - The Start menu gets the focused platform's settings (name, emulator, icon,
    folders, scraper), Game Systems and Boxart Scraper.
  - Select in a game list opens the game's options: Emulator (a different
    emulator for that game), Rename / Edit Title, Set Boxart, Scrape This Game,
    Favorites, Collections, Information and Search Games. The XMB's game option
    menu gets Emulator for This Game too.
  - **Delete Game** (under Rename / Edit Title, in both menus) deletes the
    game's file, and the files a `.cue`, `.gdi`, `.ccd` or `.m3u` uses, after
    asking **Delete Game** or **Delete Game and Media** (cover, fan art,
    screenshots, videos and the rest). It also leaves Favorites, collections,
    Recently Played and, with the ES-DE folder on the card, its gamelist.
  - **Set Boxart** offers the game's own pictures (screenshot, title screen,
    miximage, fan art and the rest) and **Browse Files...** for a PNG or JPEG
    anywhere on the device, the card or a share. The picked cover shows at
    once, in every theme, in place of the theme's scraped cover or miximage.
  - **Search Games** opens the search (the recent games and favorites, the bar
    highlighted) over the game's options, which stay open behind it until a
    result is chosen.
  - **Information** shows where the game's file is, as ES-DE's metadata editor
    does: its path in the system folder and the system, `subfolder/Game.zip
    [SNES]`.
  - **Touch:** swipe left or right to change system, up to open a system's
    games and down to go back. Tap a system to open it; tap a game to pick it
    and tap it again to start it. Drag a game list, the systems or the menu to
    scroll, and let go while moving to fling. A tap outside the menu closes it.
  - The clock shows in the system and game views, and Nano's own menus (the
    Quick Menu, a game's options) show the theme's clock and battery, Wi-Fi and
    Bluetooth icons, the same as the views.
- **Game lists** put favourites first, each part in name order.
- **Scan Folders:** adding a folder to a system asks **This Folder Only** or
  **Include Subfolders** (selected first), and that choice wins over Scan ROM
  Subfolders either way, which covers only the default `ROMs/<system>`
  folders. Folders added before the choice existed, and the folders Auto-add
  Systems from Folder adds, scan their subfolders, as ES-DE does. A folder
  with its subfolders is marked Subfolders in the list. A folder added while
  a scan is running is scanned as soon as that scan finishes.
- **Game information** pages turn a full page at a time with the shoulder
  buttons, the last line of a page repeated at the top of the next.
- **Background Colour** (Theme Settings) gets a Custom option with a colour
  picker.
- **Slide Behaviour** is hidden on devices that cannot slide (the build sets
  `ro.gammaos.nano.no_slide`).
- **Android Games:** Nano starts an entry as the game's own app rather than
  through the helper app, so it follows the game like any other. Any app's
  options in Applications can **Add to Android Games** or **Remove from
  Android Games**. The Boxart Scraper knows the system (ScreenScraper
  searches by the game's name). A game shows its icon until it has a cover,
  and a scraped or chosen cover replaces the icon in ES-DE themes too.
- **Touch** follows what is on screen: every input registers where it is drawn
  and what touching it does (`NanoTouch.h`): rows, entries, buttons, sliders,
  keyboard keys, dialog buttons and the button hints, which press their button
  ("B Back" goes back). Lists scroll with a drag and fling, in every theme and
  player. Before, each screen worked out its own layout again for touch, and
  taps could land on the wrong item. In the ES-DE system view a swipe moves
  one system, with no fling. A two-finger tap opens or closes the Quick Menu,
  as the Anbernic button does, wherever Nano is on screen. Over a game or app
  it does nothing, so a game's two-thumb touch controls never raise the menu
  (`persist.gammaos.nano.two_finger_quickmenu=true` turns it on over apps and
  games). A three-finger tap opens or closes the
  Applications view, as Anbernic + Start does, in Nano's own menus only. Neither
  tap also taps what is under the fingers.
- **Touch on the RG Cube:** its touchscreen is mounted a quarter turn from the
  picture (`ro.input_flinger.primary_touch_orientation=ORIENTATION_90`).
  Android turns touches around for apps, but Nano reads the
  touchscreen directly, so every touch arrived rotated: only the middle of the
  screen worked and vertical drags read as sideways ones. It now turns the
  raw axes back by that mounting, as Android's input reader does, unless the
  device sets Nano's own `osk_touch_*` calibration
  (`persist.gammaos.nano.touch_orientation` overrides it).
- **Dialogs** wrap long text and shrink it to fit, at 640x480 too, in every
  theme; their buttons fit or stack.
- **Nano Keyboard** is the system keyboard in Nano mode. When an app such as
  Brave wants text, it hands the field to Nano, which shows its own on-screen
  keyboard over the app (the one its search uses, driven by the controller),
  starting from the field's text. The app stays undimmed behind it. Start puts the text into the field and
  presses the field's Go, Search or Next; B leaves the field as it was. It lives in the ShaderControl system app;
  Nano selects it at every Nano boot and when setup finishes, trying again for
  half a minute while Android doesn't list it yet (`persist.gammaos.nano.ime=0`
  keeps Android's keyboard), and Boot Android switches back to another
  keyboard.
- **Touch keyboard:** Nano's keyboard opens in one of two forms, by what
  opened it. After a button press it is the controller keyboard (the
  focus-driven grid with its button hints); after a touch, a tap on a field in
  Nano or in an app, it is the touch keyboard: the full width of the screen,
  keys as large as the screen allows with no gaps between them, and the key
  under the finger lit. A button above the keyboard switches between the two,
  and a d-pad or A press on the touch keyboard brings the controller one.
- **ES-DE game lists** (each system's `gamelist.xml`: titles, descriptions,
  dates, favourites) are read on a worker thread. Every system is queued as
  soon as the home has its system list, at idle priority so it only takes CPU
  the boot leaves free; the system on screen moves to the front at normal
  priority. They were read on the drawing thread the first time a system was
  shown, so a large one stalled the screen.
- **Android mode's style overlays:** the 42 icon packs, icon shapes, fonts and
  display cutout simulations are removed (`mods/12-trim-overlays.sh`); Android
  reads every overlay at each boot. The navigation bar modes, the black theme
  and the device configuration overlays stay.
- **Setup:** the first boot's Android setup no longer holds the setup wizard
  on a "Please Wait" screen before Wi-Fi: the wizard goes on, and its Wi-Fi
  scan waits for Android, scanning as soon as it can.
- **Languages:** Nano's prompts, messages and menus, the ES-DE theme
  included, are translated into the 21 languages the Nano
  Keyboard types: Spanish, French, German, Italian, Portuguese, Dutch,
  Russian, Polish, Turkish, Greek, Hebrew, Arabic, Thai, Japanese, Korean,
  Simplified and Traditional Chinese, Danish, Finnish, Swedish and Norwegian
  (bokmål), the last seven new. The translations are keyed by the English
  text (`ps3xmb/i18n/<code>.json`); a file in `/data/system/nano_i18n/`
  overrides the shipped one.
  The microSD card's notices (the Move to microSD prompts and results, the
  card-out and not-brought-back lines) are in all 21; a test fails when a text
  about the card has no translation.
- **Boxart Scraper** is faster. Covers and fan art for every game come first
  and show as each one lands; screenshots, manuals and videos follow, lighter
  media first. Requests reuse their connections. A ScreenScraper account that
  allows several requests at once (its `maxthreads`) gets that many, up to 4;
  without a user account, or when the limit cannot be read, and for
  TheGamesDB, the scraper makes one request at a time. With Overwrite off, a
  game that already has its cover, fan art and every extra medium the scrape
  wants in the ES-DE media folder, and its description or other metadata in
  Nano's index or the ES-DE gamelist, is not looked up, so it uses none of the
  account's daily requests. A game whose metadata is missing is looked up for
  it and keeps the art it has; a cover picked by hand stays its cover. A game
  the service does not know waits 24 hours
  before it is looked up again; Overwrite, another service, a new title, a new
  platform for its system, another file at its name or Scrape This Game looks
  it up at once.
  Extra media the service did not have also waits 24 hours. Both waits
  were 30 days before. The screen timeout does not turn the screen off
  during a scrape (Nano holds it on). A scrape keeps the Cube awake until it
  ends, so it goes on when the power button or the lid turns the screen off.
- **4:3 Cropped** is a new global shader (Nano's Global Shaders, the video
  player's shader choice and the ShaderControl app). It works on the picture a
  standalone emulator draws, not on the whole screen, whatever it shows: turn
  the shader off for a game it doesn't suit. The emulator's picture, where
  Android places it, is scaled from 720 × 720 to 800 × 800 about the centre and
  cropped back to the screen: a 4:3 picture becomes 800 × 600, with 40 pixels
  cut from each side and 60 pixels of black above and below. On a 1080p
  display a 4:3 picture becomes 1600 × 1200, with 60 pixels cut from the top
  and bottom and black at the sides. Every picture is scaled the same way.
  By default the picture is scaled with plain bilinear. Emulators usually scale
  their native frame (for example 320 × 240) to the screen with bilinear
  filtering, which scaling again blurs twice, so Global Shaders > Sharpen
  Pixels (`persist.gammaos.shader.crop.reconstruct=on`) has the shader find
  the original pixel grid on each axis and rebuild the native pixels, then
  scale them with sharp bilinear: each pixel stays sharp, with a one-pixel
  blend at its edges. It recognises bilinear, nearest and sharp bilinear
  scaling from 1.5 to 8 screen pixels per native pixel, steps a little softer
  than one pixel included, and bilinear and nearest from 1.1 to 1.5 (PS2 and
  GameCube at native resolution, 512 or 640 wide, and 480-line pictures), which
  it confirms from a few rows and columns of the picture itself. It follows
  resolution changes within a few frames, and counts a repeated frame once, so
  30 and 20 fps games lock as reliably as 60 fps ones. On an axis where it
  can't find the grid (a downsampled or high resolution 3D picture, a smooth
  3D picture with nothing sharp in it, bob-deinterlaced video, a menu) it uses
  plain bilinear, as an emulator does. A small native picture that Android
  itself enlarges is sharpened on its own pixels. With Sharpen Pixels off
  (`off`, the default) no detection runs at all, and
  `persist.gammaos.shader.crop.debug=1` logs what it locks to in
  `sys.gammaos.shader.crop.state` (for example `x=320/2.250/bilinear
  y=240/2.250/bilinear`, or `x=off y=off` while the filter isn't applied).
  In an emulator that runs Thimsy's own border shader (no emulator does by
  default) the grid isn't searched for but
  read, exactly, from the near-black ring that shader draws round its picture
  (`persist.gammaos.shader.crop.border`, on by default; `off` always
  searches); the state then ends in `border=held`, `border=detail` or
  `border=same-size` (a picture the emulator scaled itself first, as Dolphin
  can: the ring doesn't tell its grid, so it is searched for).
  An on-screen notification drawn into the game's picture (a save-state
  message) may move the grid while it's up; it comes back within a few frames
  once it closes. With a ring it changes nothing. On userdebug builds, as root,
  `sys.gammaos.shader.crop.record=on` records what the detection sees, for
  replay on a PC (`tools/pixel_grid/grid_pull.sh`). Only the game is filtered, with no extra frame copy;
  menus, overlays and touch controls drawn as their own layers, and the
  emulator's own launcher, settings and pause screens, stay as they are
  (except in RetroArch and Joey64, below). The
  filter follows the emulator's game view (an Android SurfaceView); an
  emulator that draws its game straight into its window is left alone unless
  `persist.gammaos.shader.4x3.window.<package>` is set to `1`. To leave an
  app alone, add it to `persist.gammaos.shader.4x3.exclude`
  (comma-separated). RetroArch and Joey64 are filtered too: they draw their game into
  their window, so they count as set for that property: while one of them is
  the launched app its opaque, largest window is filtered, usually the game,
  but also Joey64's library or a full-screen settings or pause screen of its
  own, and RetroArch's own menu is scaled with the game. Use RetroArch's 4:3 or Core Provided aspect ratio with the
  global shader, not one of the presets below, or the game is cropped twice.
  RetroArch also has the same shader
  as a Vulkan slang preset, `rg_cube_4_3_cropped.slangp`, in its shader list
  (Shaders > Load, after the folders). Set RetroArch's Aspect Ratio to Full with it,
  so the shader has the whole screen to draw on. It projects every frame the
  core sends, whatever its size, since cores send frames meant for a 4:3
  screen, often with pixels that aren't square. Its projection is sized from
  RetroArch's output rather than in fixed pixels: 10/9 of the output's largest
  4:3 area, which is 800 × 600 on the panel and 1600 × 1200 at 1080p, so it
  crops the same whatever resolution RetroArch renders at. It gets the core's
  native frame, so it needs no grid detection.
- **8:7 Cropped** is 4:3 Cropped stretched vertically, for games drawn with
  8:7 pixels such as the SNES's: the picture is scaled from 720 × 720 to
  800 × 960 about the centre, so a 4:3 picture becomes 800 × 720, with the
  same 40 pixels cut from each side as 4:3 Cropped and its black bars cut off
  the top and bottom. A 240-line game shown at 720 × 540 is then 2.5 screen
  pixels per native pixel across and 3 down. At 1080p it becomes 1200 × 1080.
  The grid reconstruction,
  `persist.gammaos.shader.4x3.window.<package>` and
  `persist.gammaos.shader.4x3.exclude` are shared with 4:3 Cropped.
  RetroArch's copy is `rg_cube_8_7_cropped.slangp`, also used with Aspect
  Ratio set to Full; it stretches every frame to 800 × 720 (as tall as the
  output's shorter side and 10/9 as wide).
- **Custom shaders on the game's own pixels.** A custom global shader (a
  RetroArch `.slangp`, or a `.glslp` for Custom (GLSL)) now draws on the
  launched game by default, not over the whole screen. The shader finds the
  game's pixel grid, as Sharpen Pixels does, and the preset runs on the
  game's native pixels (for example 320 × 224 for a Genesis game), the way it
  would inside RetroArch, so CRT and LCD presets line up with the game's own
  rows; its output fills the picture's place on the screen. On an axis where
  the grid isn't found it gets the emulator's pixels. Global Shaders > Apply
  To chooses Just Games (`persist.gammaos.shader.custom.target=surface`),
  Whole Screen (`composition`, over everything, as before, where Resolution
  Scale and Scanline Density apply) or the preset's own choice (empty, the
  default): a preset can say where it draws with the key `thimsy_target =
  "composition"`, or a `#pragma thimsy_target composition` line in a pass's
  source. A new preset starts at its own choice, and Reset to Defaults
  returns to it. On the game, Shape (`persist.gammaos.shader.custom.crop`)
  keeps the picture as shown or crops it as 4:3 Cropped or 8:7 Cropped do.
  SurfaceFlinger publishes the target it resolved in
  `sys.gammaos.shader.custom.target_now`.
- **Hotkey Combo** (Gamepad Settings → Hotkeys): Off (default), L3 + R3, or
  Start + Select. Off, no controller button is held back from a game; the
  Anbernic button's hotkeys work either way. In a game a chosen combo works
  like the Anbernic button for hotkeys (L3 + R3 + R1 saves, as R1 is let go),
  but never opens the Quick Menu. The game gets nothing of a hotkey. One of the
  combo's buttons pressed alone reaches it as a short tap when it is let go, so
  a game can't see it held. Both must come from one controller. L3 + R3 is
  offered only where the built-in controller has stick clicks. With it chosen,
  a connected controller that has none gets Start + Select beside it. If you
  used Start + Select before and never opened this setting, choose it here: the
  update turns it off. L1 + R1 + Start + Select, in any order, opens the
  emulator's own menu (RetroArch's too, by its own setting; if you pick L3 + R3
  there, it moves to holding Start while the combo is L3 + R3) and is never a
  hotkey. A game that needs a chosen combo's buttons gets them with another
  combo, Off, or Controller Bindings off (Quick Menu). In Nano's menus Start
  and Select act when released, and both pressed together open or close the
  Quick Menu, whatever the setting; the chosen combo does too. See
  [HOTKEYS.md](HOTKEYS.md).
- **Hold to quit:** holding the Anbernic button, or the hotkey combo, on its
  own for 3 seconds closes the game; any other button pressed during the hold
  cancels it. The optional Quit Game Button is off by default, and Start and
  Select cannot be it (Anbernic + Start opens Applications).
- **Brightness:** hold the Anbernic button and press Volume Up / Down, in
  Nano's menus and in games alike. Select + Volume is now plain volume.
- **Shader on / off:** hold the Anbernic button and press Select to turn the
  display shader on or off, in Nano's menus and in games.
  The selected shader is kept. This replaces Power + Select, which only turned
  it off; Power is plain Power again.
- **Applications:** hold the Anbernic button and press Start to open the
  Applications view, and again (or Start alone) to close it. Over a game the
  overlay rises on it, and closing it, or B, returns to the game. Start and
  Select can no longer be hotkey buttons.
- **Opening Flycast itself:** Applications, Android Games, the overlay's apps
  list and the second screen's list are set up to open the Flycast app by the
  same component its Dreamcast games start (its `MainActivity`), not by asking
  Android for a launcher activity. Every other app is opened as before. This
  aligns the route; the cause of the failure is not yet confirmed and none of it
  has been tried on the Cube (TODO.md "Flycast app").
- **Minima Applications grid:** in the Minima theme, and in the ES-DE theme
  (the ES-DE menu's Applications, Kiosk Mode's Start and Anbernic + Start),
  Applications is a launcher grid: five
  columns of app icons with their names under a search bar that filters as
  you type (Up from the first row, a tap or Select opens the keyboard; Y
  clears it). The d-pad or stick moves around the grid, L1 / R1 turn a page,
  A or a tap starts the app, X or holding a tile opens its options, Y pins
  it, and a drag scrolls, flinging when let go. The XMB and DSi themes keep
  their lists.
- **Back held 3 s always returns to Nano's menu:** from any state: over a game
  or app, with a dialog or keyboard open, in Dual Screen, with Nano's own pop-up,
  keyboard or Quick Menu up. Nano comes to the front and what was over it closes.
  The game or app is stopped (RetroArch saves first) unless Keep
  Running in Background or a running service keeps it, and then it stays running
  behind Nano. If Nano does not come up, the request is repeated and the screens
  recovered. See HOTKEYS.md.
- **Back to the ES-DE home:** when a game or app exits (holding Back or the
  Anbernic button, Close Game / Close App, or the app closing), the
  ES-DE theme returns to its home screen, with any Quick Menu, settings
  screen, Applications or ES-DE menu left open before the launch closed.
- **Search home:** Search (Select, or Search Games in a game's options) opens the
  search full screen with the search bar highlighted and the keyboard closed. While the
  bar is empty it lists the five games played most recently (Recently Played, newest
  first), then your favorites below them (A to Z), each with its system; a game is launched
  from either list like a search result. With more than five recent games a sixth row,
  "See more...", opens a full-screen list of every recently played game, newest first;
  Back from it returns to the search with the cursor on "See more...". A to type (or touch
  the bar), and the first letter replaces the lists with the search results (A to Z within
  Games, Music, Photos, Videos and IPTV); deleting the text brings them back. Down enters
  the list, Up on the first row goes back to the bar, Back closes. The search opens empty;
  the last text is no longer filled in.
- **Back to the searched game:** a game launched from the search returns to its
  own system's game list with that game selected and in view (ES-DE, XMB, DSi and
  Minima), however the game ends (it closes, Back is held, Home), not to the place
  the cursor was before the search. If a rescan removed the game, the system's list
  shows from the top. Launches from a system list, Recently Played, Favorites and
  Collections return to that list as before.
- **Search from a game list:** the search looks the same whether it was opened from the
  platform list or from a game list (in ES-DE, from the game's options, Search Games), with
  the keyboard open too; the game launched from it is the one the menu returns to, also in the
  ES-DE home.
- **Browser controls:** with Brave, or [Fulguris](https://github.com/Slion/Fulguris)
  if it is installed, in front, gammapad turns the controller into a mouse and
  the browser's keyboard shortcuts, and the browser's own controller support
  never sees the pad. They need gammapad running: **Controller Enable**
  (Settings → Gamepad Settings), which is on by default where it was never
  set, and **Controller
  Bindings** (Quick Menu) on. The [button map](#button-map) shows this list
  in a browser, greyed with what to turn on when they are off:

  | Control | Action |
  |---|---|
  | A | Enter |
  | B | Back (closes menus) |
  | X | Refresh |
  | Y | Bookmark the page |
  | L1 / R1 | Previous / next tab |
  | R2 / L2 | Left / right click (hold to drag) |
  | Left stick | Scroll |
  | Right stick | Mouse cursor |
  | D-pad | Arrow keys |
  | L3 / R3 | Close tab / new tab (on the release while L3 + R3 is the hotkey combo) |
  | Start | Address bar (on the release while Start + Select is the hotkey combo) |
  | Select | Bookmarks |

  Every action also works without thumbsticks: Select + L1 / R1 close and
  open tabs, Select + D-pad scrolls, and Select + A turns cursor mode on or
  off. In cursor mode the D-pad moves the cursor (faster the longer it is
  held), A clicks (hold to drag) and X right-clicks; Select + X reloads there
  too. A device that lacks a stick has a layout of its own and starts in cursor
  mode: with one stick, that stick is the cursor and the D-pad scrolls; with
  none, the D-pad is the cursor and L2 / R2 scroll while held. A controller
  connected to it keeps the buttons above. The Anbernic button (with
  its hotkeys), the Back key and the hotkey combo (held together) still work as
  everywhere else, and the
  controls step aside while Nano's overlay or keyboard is up, and mouse mode
  turns off while they run.
  `persist.gammaos.gamepad.browser_pkgs` lists the browsers they apply to
  (comma-separated, a trailing `*` matches by prefix; default
  `com.brave.browser,net.slions.fulguris.*`). Fulguris's bookmark shortcut is
  Ctrl+B rather than Chromium's Ctrl+D, so Y sends that there.
- **Move ES-DE to microSD** (Game Settings): moves the ES-DE folder and
  everything Nano keeps about your games to `ES-DE` on the card, in ES-DE's own
  files: favourites, hidden games, titles, metadata, play counts and play times
  in `gamelists/<system>/gamelist.xml`, with each game's emulator
  (`<altemulator>`) and each system's (`<alternativeEmulator>`), named as
  ES-DE names them; collections in `collections/custom-<name>.cfg` (those
  `es_settings.xml` lists as enabled, as in ES-DE); the ROM folder and the
  scraper settings ES-DE also has (scraper, region, overwrite, media types) in
  `settings/es_settings.xml`; covers and fan art in
  `downloaded_media/<system>/covers|fanart`. A system in a folder ES-DE has no
  system for (a catalog platform such as `coleco`) gets an entry in
  `custom_systems/es_systems.xml` with the ES-DE system's commands. What only
  Nano has goes in `nano/`: its systems list (`systems.json`, without scraper
  accounts), title overrides, the scrape index, and game emulators ES-DE has
  no command for. From then on the card is the only copy, and its `ES-DE`
  folder is a library mainline ES-DE can use: put the card in a device running
  ES-DE (or bring one from there) and both see the same games, favourites,
  collections, emulators and media. Recently Played is the games with the
  latest play times, so a game started from ES-DE shows there too. A Nano
  scrape keeps covers, fan art and metadata already in the folder (ES-DE's,
  for example) unless Overwrite is on, and Clear Boxart deletes only pictures
  Nano downloaded. Systems the card's ES-DE ROM folder has games for and Nano
  does not list yet (Xbox, for one) are added; running the move again on a
  card that already holds ES-DE picks them up too. A file the card already has
  (a gamelist, a collection, `es_settings.xml`) is merged with Nano's, entry by
  entry: the card's entries stay as they are and only what it lacks is added.
- **The ES-DE folder on the card is read again when it changes.** Every two
  seconds Nano looks at its gamelists, collections, `es_settings.xml`, `nano/`
  and the system folders: a change made in ES-DE, on a computer or by another
  device shows in the lists (titles, favourites, hidden games, emulators,
  collections, Recently Played, the systems), and a game added to or deleted
  from a system folder is found by a rescan. Swap the card for another with its
  own `ES-DE` folder (at the same place on the card) and Nano uses that one:
  its games, collections, systems and settings replace the other card's. A
  reinstall with the card in looks as it did before.
- **Move Emulator Files to microSD** (Game Settings): moves the settings of
  every emulator GammaOS ships, and the saves and states kept with them, to
  `emulator_config/<emulator>` on the card and points each emulator there
  (all but WatermelonDS, which has no folder setting; its settings are kept on
  the card as below):
  RetroArch (its `RetroArch` folder, apart from the box-art thumbnails, which
  stay on internal storage; the shaders, overlays, filters and controller
  profiles it keeps in its app folder stay there), PPSSPP, Flycast,
  M64Plus FZ (its game data,
  which it copies in and out around each game), ARMSX2 (its data folder,
  without the BIOS, caches, resources and logs; one on the card in its own
  app folder is merged in, see below) and ScummVM (its saves).
  Vita3K and Azahar are not moved: their whole user folder stays on internal
  storage, as hakuX's hard disk does below (the paragraph after this list). They reach the card by plain folder
  paths, which GammaOS's MediaProvider allows every app. SeedlessDS only takes a
  folder picked in Android's folder picker, so Nano gives it the card's folder
  that way, through system_server. Dolphin (`Config`, `GameSettings`,
  `StateSaves`, `GC`, `Wii`, `Load`, `ResourcePacks`, `ScreenShots`, `GBA`) and hakuX (its save states: `files/native/states`) have no setting
  for these folders, so each moved folder is
  replaced by a link to the card. hakuX's hard disk stays on internal storage
  (`files/native/hdd`, its virtual Xbox disk with C: and the cache drives, the
  EEPROM beside it, and the folders its disk import and backup restore make):
  it is written all the time, which a card does slowly, and a card pulled out
  would damage it. So `native` itself is a real folder, and only `states` in it
  is a link to the card. A hakuX folder an earlier build moved whole to the card
  (`native` was one link) is changed by Setup and Move Emulator Files to microSD:
  the hard disk is copied to internal storage and checked, then `native` becomes
  a real folder with a link for `states`. The copy on the card is left where it
  is and never deleted by Nano: delete `emulator_config/hakux/native/hdd` once
  hakuX runs well. hakuX not started yet, with a hard disk on the card: `native`
  links to the card's folder until the disk is copied in (so a copy left out for
  want of room leaves hakuX on the card's disk, not on a blank one). With the
  card out nothing changes until it is back (the move says so). The
  table of such folders is `emusync::internalOnly` (NanoEmuSync.cpp); Thimsy Base
  has no hakuX. Azahar and Vita3K are the same, but whole: each has one user
  folder it cannot split (Azahar's `CITRA_DIRECTORY`, Android's folder picker's
  choice, holds `nand`, the virtual SD card `sdmc` with the installed titles,
  updates, DLC and saves, `sysdata`, `config` and the rest; Vita3K's `pref-path`
  holds `ux0` with its installed games and saves, and `ur0`, `vd0`, `os0`, `sa0`,
  `pd0`, `vs0` and the other system partitions). All of it stays on internal
  storage when the SD-card option is on: neither Setup nor Move Emulator Files to
  microSD moves it or points the emulator at the card (their entries in the
  table are of the whole kind). Only their small settings files follow the card
  as before (`shared_prefs` for both, Vita3K's `config.yml`). A folder an earlier
  build moved to the card (`emulator_config/azahar`, `emulator_config/vita3k`) is
  brought back by Setup and Move Emulator Files to microSD with the card in:
  each folder is copied to internal storage beside its place (checked file by
  file, and the room on internal storage first; with too little room the
  emulator stays on the card and the move says so), compared with the card's,
  renamed into place, and only then the emulator is pointed at it: Vita3K's
  `pref-path` back at its default `Android/data/org.vita3k.emulator/files/vita`,
  Azahar given `Internal storage/azahar` through the folder picker's grant. A
  folder there that already holds something of the emulator's is never replaced:
  the copy goes to the same name with `-from-microsd` after it, and if that is
  taken too nothing is copied. The emulator then uses the `-from-microsd`
  folder: the move says so and where its own folder is (kept as it was), and
  after a game this is only offered, never done by itself. The copy on the card is left and never deleted by
  Nano; delete it yourself once the emulator runs well. With the card out nothing
  changes until it is back (the move says so). Only an adoption's settings sync
  takes the folder setting (`pref-path`, `CITRA_DIRECTORY`) from the card's copy;
  the syncs after it keep the emulator's own, so nothing switches its folder
  without the move saying so. A big Vita3K folder (games) takes a while: the move
  shows its progress, and after a game only a folder under 64 MB comes back by
  itself (the rest is offered in Move Emulator Files to microSD). An Azahar folder
  you picked on the card yourself (its 3DS games folder, say) stays where it is.
  Apps reach `Android/data` and their own
  folder directly here, not through FUSE, so they follow it. The links name
  the card's own mount (`/mnt/media_rw/<card>`), not `/storage/<card>`:
  Thimsy mounts a card's files with group `sdcard_rw`, and ProcessList gives
  that group only to the emulators Thimsy ships and installs, and only while
  the installed app is signed like the APK Thimsy ships for it. An app
  installed under one of their names with another key (such as a hakuX kept
  from an earlier build, above) gets neither group, so Nano's links for that
  app name `/storage/<card>` instead and it goes through FUSE: Nano checks
  this before every emulator start and rewrites the links when the app
  changes. Other processes hold it
  too: the MTP process, MediaProvider, the external storage provider and, as
  on stock Android, apps allowed to write `Android` folders;
  `sdcard_speed_findings.md` lists them. Through Android's FUSE layer a new file can wait
  seconds while the card writes, and hakuX's game hangs. On the card's own
  mount it takes a few milliseconds. MediaProvider looks again at the
  emulators' folder (`emulator_config`) on a card each time (its names and
  sizes at every look, a file's contents at every open; Dolphin's and hakuX's
  folders read straight from the card), so Files and other apps reading it
  through `/storage` see what the emulators wrote there, and the emulators
  that read through `/storage` keep the page cache while a file is open. A card that is not FAT, exFAT or NTFS,
  or a device that enforces SELinux, keeps links to `/storage/<card>`. GammaOS's
  RetroArch config keeps saves, save states and screenshots next to the ROMs
  (`savefiles_in_content_dir` and the like; anything already in RetroArch's own
  `saves` or `states` folder moves with that folder), and WatermelonDS keeps
  its saves there too, so those stay where they are. SeedlessDS
  does the same by default; set to keep its
  saves and states in its app folder or a folder of their own, they move to
  `emulator_config/seedlessds`, given to it like Azahar's folder. An emulator
  that keeps its files on the card needs the card in to start.
- The move never copies games: PSP disc images in
  PPSSPP's `PSP` folder, ARMSX2's disc images and DS games found among an
  emulator's files stay where they are (Azahar's and Vita3K's installed games are
  in the folders that stay on internal storage). An emulator whose folder is on the
  card already (its 3DS games folder, say) keeps using it there. An emulator
  that cannot move (no room for it on the card, a folder that cannot be read,
  a file that does not copy) is left as it was, and the others still move; the
  move says which one and why. The room check counts only what is copied.
- **Keep Emulator Files on microSD** (Game Settings; turned on by a move or by
  setup) keeps the settings no folder setting reaches on the card too, in
  `emulator_config/<emulator>/app`: each emulator's Android preferences (most
  keep their button maps there), M64Plus FZ's profiles, ScummVM's
  `scummvm.ini`, Vita3K's `config.yml`, WatermelonDS's controller file and
  layouts, hakuX's controller file, SeedlessDS's
  `user` folder, and the RetroArch controller profiles you
  made (not the hundreds it unpacks itself). Nano keeps both copies in step
  when a card is adopted, every 10 seconds at the home screen, and for an
  emulator just before it starts, never writing into one that is running.
  What changed on one side goes to the other, deletions included; changed on
  both, the card's copy wins, so editing a file on the card changes the
  emulator. A file you delete on the card is deleted in the emulator too,
  unless its contents changed there since the last sync: then the emulator's
  copy is kept and comes back on the card. Delete it again once it is back,
  and it goes in the emulator too. A setting that is one file (`scummvm.ini`,
  `layouts.json`), and a folder of settings with nothing left in it, always
  come back. When the card's WatermelonDS layouts win over ones changed in
  WatermelonDS too (or a card it never synced with), the layouts only
  WatermelonDS has are kept. Where the card's version of a layout goes over
  WatermelonDS's, WatermelonDS's copy as it was is saved beside the card's,
  as `layouts.json.bak` (an older `.bak` is never written over: a later copy
  gets a dated name beside it, `layouts.json.bak-<date>`). A card copy WatermelonDS can't read (empty, cut
  short) never goes over its layouts: WatermelonDS's copy goes to the card,
  and the card's is kept as the `.bak`. Any other `.xml`, `.json`, `.ini` or
  `.yml` settings file on the card that is empty stays there and is not used:
  the emulator keeps its own. So does one of Android's preferences files or a
  `.json` file that is cut short or broken by an edit on a PC (a quote or a
  comma missing, or in the preferences a number or a `true`/`false` that isn't
  one). Mend it or delete it, and the two are kept in step again.
  Nano can't tell when a part of `scummvm.ini` or `config.yml` is missing, and
  does not check other files: they go in as they are. Layout backgrounds are not kept: an
  image you picked can only be opened by the WatermelonDS that picked it. After
  a reinstall, or on another device, add each background again and pick it in
  its layout. Dolphin's note of which version unpacked its Sys folder (its
  own GameCube fonts) never comes back from the card: a fresh Dolphin unpacks
  Sys again, one that has its Sys folder keeps its own note through a sync (so
  it does not unpack Sys again), and one left without it by an earlier build
  gets the note dropped before it next starts. A reinstalled emulator or Thimsy gets the card's settings back,
  and an emptied folder on either side is filled again from the other rather
  than emptied on both.
- A card new to this device that comes in at the home screen is adopted: its
  settings are synced, then every emulator is pointed at its folder on the
  card (the card's, when it has one; its files moved there otherwise), as in
  setup, with the move's progress on screen; games wait until it is done. The
  card adopted before is only kept in step. After each game, an emulator that
  ran for the first time and made its files on internal storage has them
  moved to the card and is pointed there too, without a notice, up to 64 MB in
  all; an emulator with more new files is named in a notice once a boot, and
  Move Emulator Files to microSD moves them. A file that
  clashes with the card's keeps its backup, and what fails is not tried again
  until the next boot, nor is a card whose adoption failed. While that move
  runs, only what it touches waits: Android Settings, browsers and other apps
  start from the menu over a game, and an emulator whose files move, or a
  game, shows the move's progress and starts when it ends (Circle stops the
  move). A card slower than it should be is named on that screen. A launch
  right after a boot waits up to 15 s for the card to mount. A new, empty card
  gets this device's files. A card with emulator files that this device never
  synced, while it keeps its own with another card or its emulators already
  have settings, asks first: use the card's, keep this device's and copy them
  to the card (a move as from the menu), or not now. The RG Cube gives every
  card the same name, so a card is also known by its own serial number: with
  another card in the slot than the one adopted, and emulator files on it,
  nothing is synced until you have answered. When the first card comes back after another one was adopted,
  it asks again. A copy of a card made whole on a PC has the same serial and
  counts as the same card. A game started while a
  sync runs has its emulator's settings synced first.
  Settings that name the folders of a card that is out (a copy of the card
  with another volume id, or the card this one replaced) are pointed at this
  card, as are the links Dolphin and hakuX use and the settings files on the
  card. Vita3K's and Azahar's folder, and the link of a hakuX folder an earlier
  build moved whole, only when this card holds their data (their own folders,
  or hakuX's hard disk): else they keep naming the card that is out, and come
  back from it when it is in again. Only the microSD slot's card is adopted, never a USB drive.
- Folders the restored settings name as picked in Android's folder picker are
  given back to hakuX, Azahar, SeedlessDS, WatermelonDS, ScummVM, ARMSX2, Dolphin and Joey64 through
  system_server, which gives these apps any folder but a volume's root, other
  apps' `Android` folders, `DCIM`, `Pictures`, `Movies`, `Recordings`,
  `Documents` and `Nano Backup`.
- Apps with storage access no longer reach other apps' `Android/data`, `obb`
  and `media` folders or `Nano Backup`, and in `DCIM`, `Pictures`, `Movies`,
  `Recordings` and `Documents` they reach only the files they saved there, or
  ones picked for them in Android's picker. This holds on internal storage and
  the microSD card, through file paths, MediaStore, DownloadManager and the
  Files app's document provider. System apps (Files, so sideloading and copying
  OBB files by hand still work) and apps you give All files access yourself are
  exempt; the emulators Thimsy gives that access to are not. After updating,
  apps lose photo-picker picks and folders picked inside those folders or at a
  volume's root once, and must be given them again; app stores need All files
  access to install OBB files.
- After the move, every game Nano starts in RetroArch, from the home screen or
  from the menu over a game, uses the card's
  `emulator_config/retroarch/retroarch.cfg`; with the card out, RetroArch falls
  back to its default config (`Android/data/com.retroarch.aarch64/files/retroarch.cfg`).
  Earlier builds gave games started from the home screen the default config, so
  RetroArch settings changed in those games after a move stay in that file:
  nothing is copied over the card's config.
- The first RetroArch start after the move no longer says it failed to save to
  its folder, resets its settings and leaves Back doing nothing: the move
  rewrote RetroArch's default config as root, readable by root alone. The
  rewrite keeps each config's owner and mode, and Nano gives a config left that
  way by an earlier build back to RetroArch.
- RetroArch falls back to its internal folders whenever it can't read the config
  it is given, and saves them into that config when it closes. After a move Nano
  checks both configs at every boot, and after every game until a RetroArch
  session has saved them still pointing at the card, and points any such folder
  back at the card. A path counts in every spelling Android has for the folder
  (`/sdcard`, `/storage/self/primary`, `/data/media/0`, any letter case). The
  move also rewrites the per-core overrides, core options, shader presets and
  playlists in the folder. It reads each config back, and if either still names
  the old folders, RetroArch's part of the move is called off: its files stay
  on internal storage, what was copied to the card for it is removed, and the
  other emulators still move.
- Running **Move Emulator Files to microSD** again repairs a card moved by an
  earlier build: both configs are pointed at the card, and files RetroArch made
  again in its internal folder join the card's (the card's copy of a file wins,
  as in any move).
- Flycast's `emu.cfg` and ARMSX2's `PCSX2-Android.ini` and `inis/PCSX2.ini`
  folders set by full path follow the move. ARMSX2's BIOS stays in its app
  folder, where ARMSX2 itself points it.
- ARMSX2 keeps all of its data in one folder, `emulator_config/armsx2` on the
  card (its settings, `armsx2-settings.json`, game settings, input profiles,
  memory cards, states, covers, cheats, patches, shaders, textures and
  resources). Started with a card in and no folder chosen, ARMSX2 makes its own
  folder on the card instead (`Android/data/com.armsx2/files`), which Android
  deletes with the app and which holds the newest settings. Move Emulator Files,
  and the look Nano takes after each game, merge that folder into
  `emulator_config/armsx2` (the newer file of each pair wins; the file it
  replaces goes to Nano Backup), point ARMSX2 at it and leave the old folder
  untouched, to delete when you are sure. Its BIOS, caches and logs stay out.
- The universal hotkeys are bound where the emulators look after the move:
  PPSSPP's `controls.ini` on its memory stick, Flycast's mappings in its new home,
  and Dolphin's `Hotkeys.ini` on the card itself rather than through the link to it.
  RetroArch's go into both its configs, the card's and the default one.
- Both moves ask first, show their progress and never overwrite what is already
  on the card (an ES-DE gamelist, collection or settings file there only gets
  the entries it lacks). Internal copies of files the card already had go to
  `Internal storage/Nano Backup`, and you choose: keep them there as a backup,
  delete them, or overwrite the card's copies with them.
- **Setup with a microSD card:** after the emulators are installed, setup
  offers **Keep ES-DE on the microSD card** and **Keep emulator files on the
  microSD card** (both Off unless turned on; ES-DE is On when the card already
  has an `ES-DE` folder, and setup says so). An option that is on runs its
  move straight away, without questions, with its progress on screen: files the
  card already has are kept (a gamelist or collection gets the entries it
  lacks), and the internal copies are deleted. Every emulator is pointed at
  the card, with its settings from the card first when it has them (a
  reinstall gets them back); ES-DE moves only when it has files. With nothing in the internal
  ES-DE folder and an `ES-DE` folder already on the card, Thimsy uses that
  one. It uses the card's `ES-DE` folder also when the ES-DE move does not go
  through (no room, say), whatever the emulator move does; what setup put in
  the internal ES-DE folder stays there. With no `ES-DE` folder on the card,
  the move is tried again at the home screen each time the card comes in.
  If that move fails once the card has an `ES-DE` folder, Thimsy uses the
  folder as it is. If you cancel it, nothing changes and it is not tried
  again; Move ES-DE to microSD in the menu still does it.
  A device set up with an older build, with emulator files kept on the card,
  uses the card's `ES-DE` folder as it is when Nano kept its data there
  (`ES-DE/nano/systems.json`); nothing is moved. Without a card, setup skips
  these steps and the BIOS step.
- **A damaged file on the card is set aside, never written over.** A file the
  ES-DE move reads but cannot use (a gamelist, a file in `ES-DE/nano`) is
  renamed `<name>.damaged-<date>` beside itself, and the move goes on. A file
  it cannot read at all is kept as it is, and the move stops. A scrape index
  that is damaged is set aside the same way when Nano loads it, and a new one
  is started; it fills again as games are scraped. A damaged file of the titles
  you gave games (`names.json`) is set aside too, and your next title starts a
  new one.
- **BIOS dialog** (the last setup step with a card in, and **Install Your Own
  BIOS Files** in Game Settings at any time): Thimsy includes no BIOS files,
  and the dialog says so first; it copies files you have dumped from your own
  consoles. In setup the step is marked optional (most systems work without
  BIOS files) and points to Game Settings for later. It lists the files the
  emulators need (required, then needed for some games), then the ones that
  only improve compatibility or add features, each with its system, emulators,
  file name and SHA-1. The version shown is the one for the system language's
  region; **Alternates** on a row lists the other versions with their SHA-1.
  **this list** opens All Supported Files: everything the installer accepts, by
  system, with how each file is recognised and how to include it. **Select
  Folder** opens a folder browser (on the card's `bios` folder when there is
  one); every file in the chosen folder is recognised by its contents, whatever
  its name, and copied where each emulator looks for it, with progress and a
  short report (installed, already installed, kept because a different file was
  there, not recognised; a folder with nothing recognised says so and that you
  need to provide your own). **Skip** looks at nothing. Controller (d-pad or
  stick to move, A, B, L1/R1 to page) and touch (tap, drag, fling) both work.
  BIOS files installed before follow a later Move Emulator Files to microSD,
  and after it Dolphin's files go to its folder on the card. A GameCube
  `IPL.bin` Redump never verified is taken by its header (and called
  unverified), a file with a known name but unknown contents is named in the
  report, and hakuX gets your own Xbox dashboard (a zip or folder holding
  `xboxdash.xbe` and its `xboxdashdata` folder, or those loose in the BIOS
  folder; from a folder only the dashboard's own parts) on its C: drive when
  it has none.
- [BIOS.md](BIOS.md) lists every supported BIOS and firmware file, where each
  one is installed, and how it is matched.
- **Storage access:** every emulator GammaOS ships is granted its storage
  permissions at boot and when it is installed, all-files access included for
  the ones that ask for it (Azahar, ARMSX2, Vita3K), so none of them prompts.
  A game on a microSD card whose folders are spelled with other capitals
  than Nano's (the card's `Roms/GameCube` for `ROMs/gamecube`) starts from
  Nano too: Nano hands the emulator the game in the card's own spelling, and
  Android's storage provider no longer refuses a game as "not a descendant" of
  its folder when the two are spelled differently. Before, Dolphin said the
  game "is an invalid GCM/ISO file" until its folder was picked in Dolphin,
  and only Dolphin's own game list worked. No folder needs to be picked in
  Dolphin or any other emulator.
- **Background scraping:** a box-art scrape runs in its own small service
  (`gammaos-nano-scrape`), so it carries on while you browse, start a game and
  come back, from either Nano home. Circle closes the progress window and the
  scrape keeps going; Square cancels it. "Scraping X/Y" shows left of the
  Wi-Fi and battery icons while it runs, and a banner says when it is done.
  Starting another scrape while one runs asks whether to add it to the queue;
  queued scrapes run in turn and add their games to the count ("Scraping
  10/100" becomes "Scraping 10/200"). Square cancels the running scrape and
  everything queued. The service runs at low CPU and disk priority, gives way to
  a game when memory runs short, and uses one connection on devices with about
  1 GB of RAM.
- **Controller Bindings** (Quick Menu) set to Off gives games the hotkey
  combo's buttons until a restart: the combo's hotkeys and hold to quit (DS
  games included), the browser controls and mouse mode with its combo stop.
  The Anbernic button still opens the Quick Menu, and its hotkeys, its hold to
  quit and Back still work. Turning it off shows "Games get" and the combo
  ("Games get L3 + R3"); with Hotkey Combo Off its text names no combo.
  It is On again after a restart (`sys.gammaos.bindings.enabled`).
- **Setup:** Wi-Fi comes before the time zone. With an internet connection,
  setup sets the clock from the internet, finds the time zone from the
  connection and picks the date and time formats that go with it, then shows
  them on a **Date and Time** screen to confirm; the zone can be changed on the
  globe (returning to that screen) and either format changed there. A Wi-Fi
  connection still coming up gets up to 5 seconds before setup gives up on it.
  With Wi-Fi off, setup goes to the globe as before.
- **Setup's Continue:** the microSD card step, Date and Time, the end of the
  installing step, the end of the moves to the microSD card and the BIOS
  step's report show Continue in the footer at the bottom, where the Wi-Fi
  and globe pages show their buttons, with the Cube's A and B (or the
  PlayStation glyphs, following Button Prompts); a tap on a hint presses that
  button. A continues on each of them, and Start does too. There is no
  Continue row: on the microSD card step and Date and Time, Left/Right or a
  tap change the selected option, and on Date and Time's Time Zone they open
  the globe. On the BIOS step's report B goes back to the BIOS list, to
  install from another folder. The BIOS list itself keeps its Select Folder
  and Skip buttons.
- **Quick Menu Bluetooth:** choosing On keeps the chooser open on Pair Device,
  and the paired devices appear as the radio comes up, the connected ones
  first and marked; Off closes it. A device you disconnect keeps its row:
  select it and choose Connect.
- **Kiosk Mode:** Start opens and closes Applications instead of the ES-DE
  menu. The Quick Menu stays the way out: turning Toolbox → *Anbernic Button
  Opens Quick Menu* off turns Kiosk Mode off, turning Kiosk Mode on turns that
  switch back on, and Kiosk Mode counts as off while the switch is off. Back
  at the ES-DE platforms list opens no root menu.
- **A Home button as the function button** (the KT Pocket KT-R1, ZPG A1
  Unicorn, AYANEO Pocket Micro and unknown devices): a tap opens the Quick
  Menu and a 3 s hold goes Home, over a game, in Nano's menus and in the DS
  emulator, with Universal Hotkeys on or off. Android can't give Home to an
  app, so Toolbox's *Anbernic Button Opens Quick Menu* shows a fixed On there.
- **ES-DE boot:** the ES-DE home shows as soon as it is ready, after a few
  black frames that hide its theme art while it decodes.
- **ES-DE menu → Applications** no longer locks the console up when it starts
  an app from the boot home: it hands off like every other launch instead of
  starting the app behind the home, which kept the screen and the controls.
- **The first game after boot:** the Anbernic button opens the Quick Menu and
  holding Back returns to the game list it was launched from (for a game launched
  from the search, the list of the game's own system, with the game selected). The overlay home,
  which starts at that first launch, reset the hand-off signal
  (`service.bootanim.exit`) the framework reads as "the app has taken over", and
  it now restores the system and game the launch came from.
- **ES-DE menu:** B at the top of the menu closes it.
- **Charging while off:** the battery showed "?" for the whole charge. The
  charger looks for the battery once, when it starts, and started before the
  vendor's module loader had loaded the battery driver; on the RG Cube it now
  waits for it, 10 s at most (`init.rc` in the Nano patch). `scripts/build.sh`
  refuses a `SYSTEM_IMG` without that wait (`scripts/check_charger_rc.py`).
  The charger also looks for the battery again on every update until it finds
  one, and replaces a "?" it already drew with the level (`system/core/healthd`
  in the Nano patch; `scripts/check_charger_binary.py` refuses a charger
  without it). The kernel's random seed is no longer loaded in charging mode,
  whose 2 s wait for it used to give the battery driver its head start.

1.4.4 adds GammaOS Nano, a console-style home. The build makes the device
boot into it from the first boot, where Nano's setup wizard runs first-boot
setup; **Boot Android** in the power menu switches to normal Android (with
its own launcher, Trebuchet), and **Boot Nano** back. `mods/50-nano.sh` sets it up:

- the home theme is Nano's ES-DE theme engine, with
  [Colorful (Simplified)](https://github.com/anthonycaccese/colorful-simplified-es-de)
  with its Colorful (Dark) color scheme and the Theme Aspect Ratio on
  Automatic, which picks the theme's layout for the screen's shape (1:1 on
  the Cube's square screen);
- the theme's fonts are open ones: its commercial Gilroy is replaced by
  [Urbanist](https://github.com/coreyhu/Urbanist), whose letter sizes and
  line height match it, and Akrobat, in the theme and as ES-DE's default face
  in Nano, by [Barlow](https://github.com/jpt/barlow) Semi Condensed, both
  under the SIL Open Font License and downloaded at build time with their
  licenses. Its Quake picture, a Quake Champions render, is replaced by a
  Thimsy OS console picture, its pictures for Ports and Applications by
  drawings, and console pictures are added for the catalog
  systems the theme has no art for, all made from freely licensed photos
  (`mods/console-pictures`; [ATTRIBUTION.md](ATTRIBUTION.md) credits each
  photo). These changes are noted in the theme's README;
- the settings screens (Thimsy Settings and the Quick Menu) have the Minima
  theme's look on a Midnight background (**Theme Settings → Background
  Colour** changes the colour);
- the menu sounds are off (**Theme Settings → Navigation Sounds** turns them
  on);
- the stick LEDs are on and follow the screen's colour (RGB);
- the performance mode is Max Performance;
- Slide Behaviour is hidden, as the RG Cube cannot slide;
- its game systems are the ones in `mods/nano-systems.txt`, with this
  build's default emulators: the `D - ` cores from `mods/retroarch-cores.txt`
  (which Nano runs itself) and the standalone apps. ScummVM is the one
  system Nano doesn't scan from its ROM folders: a ScummVM game is a folder
  of data files (disc images, resources), so Nano lists the games in
  ScummVM's own game list and starts the ScummVM app on the one chosen.
  Games are added and removed in ScummVM (Add Game, or Mass Add on
  `ROMs/scummvm`) and appear in Nano shortly after. PS Vita games start
  from Vita3K, because its player needs each game's title ID.

The boot mode, theme, sounds, LEDs and performance mode are `build.prop`
defaults, so changes made in Nano stick.

Nano's first start takes its game systems from the build's list
(`/system/etc/gammaos/nano_systems.json`), not from Nano's own table, which
names cores this build doesn't ship (Nestopia for NES, Gambatte for Game Boy).
A list saved from that table by an earlier build is repaired once the user is
unlocked: a built-in system still on such a core gets the build's core (its
Recently Played entries too), and the build's systems missing from the list
then come back. A system Nano made from its emulator catalog whose emulator
can't run here (an app that isn't installed, a core RetroArch doesn't have)
gets the first one in the emulator picker that does. **Reset to Default** on
a built-in system (Game Systems) restores the build's entry.

Nano also gets an **Android Games** system listing the installed Android
games: the apps that declare themselves games, apart from the emulators and
tools setup installs. A small helper app built into the image
(`tools/android-games`) keeps one `.app` file per game in
`/sdcard/ROMs/androidgames`, updated at boot and when an app is installed or
removed, and starts the game when Nano opens its file. A game's file goes when
its app is uninstalled; a file for an app that was never installed here, such as
one from a backup, stays. Picked while its app is not installed or is disabled,
it says so and a running game stays open. The helper keeps each game's app
icon in its own files
(`/sdcard/Android/data/org.thimsy.androidgames/files/icons`), and Nano shows
that icon where box art goes for a game that has no picture, wherever the ES-DE
folder is. A picture of yours or a scraped one always shows instead: the icon
is not the game's art, so it is never scraped over, moved, copied or backed up.
Earlier builds saved the icons in `/sdcard/ES-DE/downloaded_media/androidgames`;
the helper removes the ones it wrote there, once, and leaves every other file.
The ES-DE app itself no longer shows them.
Nano shows new games after its next scan (at boot, or **Rescan Games**).
Building it needs a JDK 17 (`javac`, `keytool`), the Android build tools
`aapt2`, `d8`, `zipalign` and `apksigner`, and `ANDROID_JAR` set to an API 34
`android.jar`; a GammaOS source tree has all of them after a build.

### Wii controls in Dolphin (wiictl53)

Dolphin on Android binds no Wii Remote button out of the box, so Wii games
ignored the controller and the button map showed a bare drawing. Thimsy now
sets the Wii Remote up for you (host-tested only, not yet tried on the Cube):

- **Every Wii game** gets the Wii Remote and Nunchuk on the built-in controller
  when Wii Remote 1 binds nothing (the Cube's state today): Wii A on the bottom
  face button, B (the remote's trigger) on R2 and the right face button, 1 and 2
  on the left and top face buttons, the Nunchuk's C on L1 and Z on L2 (as on the
  Nunchuk), the Nunchuk stick on the left stick, the D-pad on the D-pad, − on
  Select and + on Start. The pointer is on the right stick (R3 puts it back in
  the middle; it stays on screen while the stick rests), R1 shakes the remote
  and L3 shakes the Nunchuk. **Home is Select held, then R3** (the game sees −
  first). A Wii Remote 1 you mapped yourself is never touched.
- **The 33 games of the first table have a layout chosen for each** (`mods/dolphin-wii/games.json`): the
  Classic Controller (by position as on a SNES pad: A right, B bottom, X top,
  Y left; ZL/ZR on L2/R2) for the games that support it, such as Mario Kart Wii,
  Xenoblade and Monster Hunter Tri; the remote held sideways (1 bottom, 2 right)
  for Donkey Kong Country Returns, Kirby and Pokémon Battle Revolution; and
  special layouts for New Super Mario Bros. Wii, Super Paper Mario (sideways;
  hold R2 to point at the screen with the right stick, for Tippi), both Mario
  Galaxy games, both Zeldas, the Metroid games (Prime 3 fires missiles with the
  right face button and jumps with R1), the Star Wars and Spider-Man games, Tomb
  Raider, Silent Hill and Mario Super Sluggers. A Classic Controller
  game also has the GameCube pad unplugged for that game only, so no press
  counts twice. Skyward Sword's layout is experimental (the sword can misfire).
- **117 more games with multiplayer** are in the same table (2026-12-23), chosen
  from their manuals and guides, none tried in the game yet. 87 get a layout:
  the Classic Controller for Super Smash Bros. Brawl, the wrestling, football
  and fighting games and others; the remote held sideways for Kirby's Epic Yarn,
  Mario Sports Mix, Punch-Out!! and others. The other 30 (the LEGO games, light
  gun games and others) play on the Nunchuk layout above. Every player gets the
  same layout on their own controller, except in **both Super Mario Galaxy
  games**: players 2 to 4 are the Co-Star there, with the star on either stick,
  hidden until they first press something. In **Mario Party 8, Mario Party 9 and
  Wii Party** L3 turns the remote sideways and back, each player for themself;
  R2 with the right stick swings it. Some of their minigames need gestures a pad
  cannot make, and Wii Party's House Party games, which hide, pass or lay out the
  real remotes, do not work as intended. L3 also turns the remote for the drag
  races of Need for Speed: ProStreet.
- **ABXY Swap** moves player 1's face buttons for Wii games as for every other emulator (players 2 and up are always by position).
  Thimsy's hotkeys (the Anbernic button's chords) are not used by any layout, so
  the Quick Menu is always reachable.
- **How:** Thimsy writes its profiles into Dolphin's
  `Config/Profiles/Wiimote/Thimsy <name>.ini` and a small file per game,
  `GameSettings/<3-letter game id>.ini`, which Dolphin loads when the game
  starts (it shows "Loading game specific input profile"). Also on the microSD
  card after **Move Emulator Files to microSD**. While Dolphin is open only the
  profiles and the per-game files are written (Dolphin reads them when a game
  starts); Wii Remote 1 waits until Dolphin is closed. Never over a file you
  made: a profile or game file you change or save in Dolphin is yours from then
  on, and one you delete is not written again. A profile that cannot be
  written now (a card error) is tried again and never costs its games their
  files. Your own per-game settings (`GameSettings/<6-letter id>.ini`) always win.
- **Setting:** Settings → Gamepad Settings → Buttons → **Wii Layouts** (on by
  default). Off removes Thimsy's per-game files (Dolphin's own settings then
  apply to every game); on writes them again. Wii Remote 1's layout and the
  profiles stay either way.
- **Known limits:** all four Wii Remotes always look connected to a game, with
  or without a controller behind them. While a game's layout is loaded Dolphin
  reads the Balance Board as empty for that session. Opening Dolphin's
  controller settings during such a game saves that game's layouts as Wii
  Remotes 1 to 4 **and clears the Balance Board for good** (map it again if you
  use it). Thimsy puts the Nunchuk layout back on Wii Remote 1 (not 2 to 4) the
  next time it runs, but only after a game Nano launched and only that game's
  layout; any other change of Wii Remote 1's buttons, a Thimsy layout you chose
  there included, makes it yours from then on. Its rumble, battery and
  motion-sensor settings are yours all the time. Saving a
  per-game setting in Dolphin copies Thimsy's line for that game into the
  game's 6-letter file; Thimsy takes that copy out again when Wii Layouts is
  off or the profile it names is deleted. Motion the Cube cannot make (it has
  no motion sensor) is done with buttons and the right stick.
- **Button map:** over a Wii game it shows the drawing that matches the layout
  (Wii Remote and Nunchuk, the remote alone upright or sideways, or the Classic
  Controller), the motions as rows (Pointer, Shake, Swing, Tilt, Nunchuk shake,
  and so on), and the game's layout name. A GameCube pad you plugged in for a
  Wii game in Dolphin gets a view of its own (the view button goes through the
  drawing, the GameCube pad, then the table). Over a Dolphin you started from
  its own game list (the game is not known) it shows Wii Remote 1, with the
  GameCube pad as the second view, or the GameCube pad alone when Wii Remote 1
  binds nothing. The game is read from the disc's header (ISO, RVZ, WIA, WBFS,
  CISO, GCZ, or an .m3u's first disc).

### Button map

Anbernic + the bottom face button (printed B) shows how the controller in your
hands maps onto the console being emulated: the console's controller drawing,
each button labelled with the button that presses it, or a two-column table,
then the hotkeys (the universal chords and the emulator's own).

- **Where:** over a running game or app, and in Nano's own menus (XMB, DSi,
  ES-DE and Minima). In the menus it is the focused system's emulator, a
  game's own emulator (Game Options → Emulator) or a Recently Played entry's
  (nothing at the DSi or Minima category list, or with a dialog or a settings
  screen up); Start + Select, or the hotkey combo, + the Button Map Button
  opens it there too. Over a game only one of Nano's overlays is up at a
  time: with the Quick Menu, Applications, the keyboard or a pop-up up over a
  game the chord does nothing (close that first), and with the map up the
  Quick Menu and Applications chords do nothing either. Over a game it is the
  emulator in front: the
  RetroArch core Nano launched, or the one RetroArch's own history names when
  content was loaded inside RetroArch. Over a game or app the chord needs the
  Anbernic button to be Nano's (Toolbox → Anbernic Button Opens Quick Menu
  on). On Android Games
  (the system and its games), in Settings and in most apps it does nothing; in a
  browser, or on a browser's entry in Applications, it shows the
  [browser controls](#144-base-and-the-nano-home), greyed with a line saying
  what to turn on when Controller Enable or Controller Bindings is off (the map
  never turns gammapad on).
- **The game is paused** under the map, with its input held back, as under
  the Quick Menu, and resumes when the map closes; opened from the Quick Menu
  it stays paused until the menu closes too
  ([HOTKEYS.md](HOTKEYS.md#the-game-pauses-under-the-overlay)).
- **Reading it:** the labels are the printed names of the pad in hand (on the
  RG Cube A right, B bottom, X top, Y left), whatever **ABXY Swap** says.
  The map reads each emulator's own binding files
  (RetroArch's binds, autoconfig and remaps; PPSSPP, Dolphin, Azahar, Flycast,
  ARMSX2, Vita3K, WatermelonDS, M64Plus FZ, Joey64, ScummVM, SeedlessDS and
  hakuX), and says when it shows the emulator's defaults or when the
  emulator has nothing mapped yet (Dolphin and Azahar out of the box). Not
  mapped still shows the controller's buttons, dimmed with "—", and where to
  map them ("Map it in Dolphin > Settings > Wii Input").
  Dolphin's files are read on the microSD card too, after **Move Emulator
  Files to microSD**. An emulator app it has no reader for shows the console's
  drawing with "No reader for" and the app; over a game, only when Nano
  started that app.
- **Moving around:** the D-pad or left stick moves a row (left / right change
  section), L1 / R1 turn a page, the footer's Table button (Y) switches
  between the drawing and the table, and its Close button (B), Back,
  Start or the chord again closes it. A mouse wheel scrolls. On the touchscreen a drag scrolls
  (flinging when let go), a swipe left or right changes section, and a tap
  outside the panel closes it.
- **Per-game labels (wiibmap53):** the map has an "In game" column (and the
  drawing's labels say it after the keys, "A · Jump") with what each control
  does in the game you are playing. Thimsy fills it in for arcade games (each
  game's own button names; the console column then shows the panel's button,
  "1" to "6", "Coin") and for the Wii games in Thimsy's table (Shake "Spin",
  Pointer "Star Pointer" in Super Mario Galaxy; a motion whose parts do
  different things gets a row each, "Swing forward | R3 | Thrust"). Wii actions
  are shown only while the game uses Thimsy's kind of layout for it (another
  extension or the remote held another way: a line says so). Any game can get
  your own labels, which win over Thimsy's: press the top face button (North,
  X on the RG Cube) in the map, or choose **Button Map** in the Quick Menu over
  a game (one overlay at a time: the Quick Menu closes and the map shows over
  the game alone) and press it there, or **Game Options → Button Labels** on a game in
  the menus. In that edit mode A types a label (at most 24 characters), the top
  button puts Thimsy's back, Select resets every label of the game (it asks
  first, on No), and B leaves. Labels are kept per game (every disc of a game,
  every region of a Wii or GameCube game, and every arcade core share them;
  renaming a ROM file starts it afresh; a file named `EBOOT.PBP` or `disc.gdi`
  goes by its folder's name) in `/data/system/nano_button_labels.json`,
  or with the library moved to the card in its `ES-DE/nano/button_labels.json`
  (while the card is out they can't be changed).
- **Layout:** a centred panel on 16:9 and wider screens (an HDMI TV), the full
  width on the others (the 1:1 panel, 4:3).
- **Setting:** **Button Map Button** (Gamepad Settings → Hotkeys) picks the
  button (by position) or turns the chord off. It never shares a button with a
  universal hotkey: picking a hotkey's button swaps the two.
- **Arcade games (build 44):** over FinalBurn Neo, MAME (`mamearcade`) and
  MAME 2003-Plus the map shows each game's own buttons where they are and
  what they are called, from per-game tables made at build time from the
  shipped cores' sources and MAME's game list (`mods/buttonmap-arcade`,
  `tools/arcade-inputs`): Street Fighter's punches and kicks, FinalBurn Neo's
  "3x Punch" and Neo Geo AB / CD / ABC / BCD buttons, the Neo Geo row on the
  Neo Geo drawing, OutRun's gas, brake and gear, Robotron's fire on the right
  stick, a game with no buttons. Under FinalBurn Neo the map follows the
  port's Device Type (Classic, Modern, 6-Button Panel). The badge says where
  the layout comes from ("FinalBurn Neo's layout for this game", "MAME button
  profile", "Button profiles off (core option)", or "Generic (game not in
  Thimsy's list)" for a zip the list does not know), and "Made for an earlier
  version of this core" when a core updated in RetroArch no longer matches
  the table. Frequent button names are translated; the rest stay in English.
  FinalBurn Neo's data ships under FinalBurn Neo's licence
  (`LICENSE.fbneo.txt` beside it, and in NOTICE).
- **MAME's per-game button profiles are on (build 44).** A new install's
  `RetroArch/config/MAME/MAME.opt` turns on the MAME core's "Buttons
  profiles" option: Street Fighter and 46 other fighting games get punches on
  Y X L1 and kicks on B A R1 (as in FinalBurn Neo), Neo Geo games the NEOGEO
  mini layout (A Y, B B, C X, D A), Mortal Kombat and Tekken their own. On an
  install updated from an earlier build, where RetroArch already wrote
  "disabled" into `MAME.opt`, Nano changes that to "enabled" **once**
  (also in the copy on the microSD card), never while RetroArch runs and
  never in a per-game or folder `.opt`; it records that in
  `/data/system/nano_pads_owned.json`, so turning the option off again in
  RetroArch (Quick Menu → Core Options) stays off.
- **Arcade panels (build 44).** The map draws each arcade game on its own
  panel: a stick with one to six buttons, the Neo Geo row, twin sticks, a
  spinner, a trackball, a light gun, a wheel with pedals and a gear lever, or a
  flight stick with its throttle; mahjong and gambling games get the table.
  Under the badge it says what the game needs ("4-way stick", "Spinner: left
  stick", "Aim: right stick", "Needs a keyboard"), how to insert a coin
  ("Insert a coin with Select, then press Start", with the pad's own button
  names), and, with a second pad connected, that each pad is its own player.
  Over FinalBurn Neo the hotkeys show its service menu (its Diagnostic Input
  option, Hold Start by default). MAME's own input settings (changed in MAME's
  menu, `saves/MAME/mame/cfg/<game>.cfg`) are read and shown ("MAME input
  settings: sf2.cfg"); MAME 2003-Plus's own settings file is not.
- **Thimsy's arcade remaps (build 44).** Just before it starts RetroArch with
  an arcade core, Nano writes a small remap file for the games the cores lay
  out differently, so a game plays the same under both: FinalBurn Neo's Neo
  Geo games get the NEOGEO mini pad (A Y, B B, C X, D A), MAME's Samurai
  Shodown and Last Blade sets the same, MAME 2003-Plus's fighters its 6-Button
  layout and its Neo Geo games MAME's layout (its Mortal Kombat games already
  play like MAME's). It runs before every RetroArch launch from Nano: the
  menu, the recent list, the in-game menu (once the game it was opened over
  has closed) and Quick Resume at boot. It never writes over a remap of
  yours (game, folder or core), removes its own file once you save a folder
  or core remap, never touches a file you changed, and writes nothing while
  RetroArch runs. A device type you set yourself (in RetroArch's settings or
  a core, folder or game override) wins over Thimsy's FinalBurn Neo and MAME
  2003-Plus device types, and over its button remaps where that type has the
  buttons in other places; Fight pad, which you pick in Nano, is still written.
  RetroArch saves the remap in use again whenever a game closes; that copy,
  with nothing of yours changed, is still Thimsy's, also after Move Emulator
  Files takes RetroArch's folder to the microSD card and back. The map says "Thimsy's
  layout for this game" or "From your remap file". **Gamepad Settings →
  Buttons → Neo Geo Layout** (NEOGEO mini or Classic) picks the Neo Geo
  layout; **Game Options → Arcade Layout** picks it per game: Auto, Core
  default, or Fight pad under FinalBurn Neo and MAME 2003-Plus (libretro MAME
  has no fight pad device, so it offers Auto and Core default). There is no
  setting that removes all of Thimsy's remaps at once; Core default removes
  one game's.
- **Descriptive arcade button names (build 44).** The arcade tables give the
  same action the same name: under MAME, MAME's Street Fighter names (Jab,
  Strong, Fierce Punch; Short, Forward, Roundhouse Kick) now read Weak,
  Medium, Strong Punch and Kick, the words FinalBurn Neo's map already uses,
  so "Strong Punch" is the same button under either core, and spellings of
  the same button (Gas, Accel, Gas Switch: Accelerator; Shifter: Gear Shift;
  Turbo Button: Turbo) are merged. MAME 2003-Plus keeps Jab / Strong / Fierce,
  because RetroArch shows that core's own names, which use them; the analog
  pedals keep their own names (Accelerate, Gas Pedal, Brake Pedal), all
  translated. Placeholder names ("All Attacks (Fake)") and board tags
  ("mainpcb:") are gone. 154 frequent names (gears, pedals, High / Low Punch
  and Kick, Turbo, Thrust, Hyperspace, Smart Bomb ...) are translated, up
  from 54.
- **More games named on the Button Map (build 44).** Capcom's CPS-1 and
  CPS-2 games under MAME (Super Street Fighter II Turbo, the Street Fighter
  Alphas, the Marvel and Darkstalkers games, Final Fight, Cadillacs and
  Dinosaurs, The Punisher, 1944 ...) now show FinalBurn Neo's button names,
  and under MAME 2003-Plus the beat-em-ups and shoot-em-ups among them; only
  where both emulators read each button from the same input, checked game by
  game. About 100 popular games no emulator names get names written by
  Thimsy: every King of Fighters, Garou, Samurai Shodown, Last Blade, Fatal
  Fury 2, Art of Fighting and Metal Slug (Shoot, Jump, Grenade), the Konami
  beat-em-ups (Attack, Jump), Double Dragon II, Golden Axe, Gauntlet, Bubble
  Bobble, Snow Bros, 1942, 1943, R-Type, Raiden, DonPachi, Donkey Kong,
  Galaga and more, in each core's own button order. A line under the badge
  says "Button names from FinalBurn Neo" or "Button names written by
  Thimsy". Of the 65 popular games with buttons on the list these names
  were written for, MAME now names 62 (13 before), FinalBurn Neo 59 (32),
  MAME 2003-Plus 45 (12).
- **RetroArch's Controls menu (build 44).** RetroArch's Quick Menu → Controls
  shows each button's name as the running core reports it: FinalBurn Neo's
  and MAME 2003-Plus's own names (MAME 2003-Plus's can differ from the map's;
  for the Street Fighter names the two agree), and for MAME "A", "B", "X" for
  every game. The game's names are on the Button Map. A Thimsy-built wrapper
  core that would give RetroArch the map's names for MAME is kept in
  `tools/arcade-core-wrap` as an option; the image does not ship it.

### Multi-disc games

A game on several discs is listed once, as its `.m3u` playlist: **Group
Multi-Disc (.m3u)** (on by default) hides the disc files the playlist names.

- **Which disc:** starting an `.m3u` (or `.m3u8`) whose playlist names two or
  more discs asks which disc to start, in every theme, with the disc played
  last selected, so A goes straight on. A playlist that names one disc, or
  none, starts as before. Quick Resume and the Recently Played
  text list start the game without asking. The list looks like the theme's
  own lists (XMB, DSi, Minima, ES-DE), has rows a fingertip tall and apart:
  a tap starts that disc, a drag scrolls the list.
- **Resume points:** RetroArch's auto save state (the resume point, when
  Auto Load State is on) remembers the disc it was made on. If you pick
  another disc, that disc starts fresh and the old resume point is kept
  beside it as `<name>.nano-disc<N>.state.auto` (never deleted, hidden from
  the game list); picking its disc again puts it back and resumes it. One
  resume point is kept for each disc. Memory card saves are not touched.
  Quick Resume and Recently Played keep resuming what is there.
  Nano reads which disc a resume point is on from the resume point itself
  when the core stores the disc's file name there; otherwise the disc Nano
  recorded at its last pick decides, and one with no recorded disc either is
  set aside and the disc starts fresh, never resumed.
- **RetroArch** (a core that opens `.m3u`, such as Beetle PSX HW, PCSX
  ReARMed or Beetle Saturn) still gets the `.m3u`, so the game can change
  disc. Nano writes RetroArch's disc index file beside it before the launch
  (`<playlist name>.ldci`, with the chosen disc), and RetroArch's Change to
  Last Used Disc, on as shipped, starts the core on that disc.
- **Emulators that can't open `.m3u`** (Flycast, ARMSX2, YabaSanshiro 2, the Opera
  core, any emulator whose file types leave `.m3u` out) and every
  standalone emulator get the chosen disc's own file. Nano remembers the
  choice for the next launch.
- **Next disc in a game:** Anbernic + the left face button (printed Y on the
  RG Cube, by position, so ABXY Swap doesn't move it) changes to the next
  disc; on the last disc it stays there. In RetroArch it opens the virtual
  disc tray, picks the next disc and closes the tray (the Page Up and Page
  Down keys Nano binds in `retroarch.cfg`). **Disc Swap Button** (Gamepad
  Settings → Hotkeys) moves it to another face button or turns it off.
  Standalone emulators show it as Not available under Emulator Support:
  change discs from their own menus.
  [HOTKEYS.md, Disc swap](HOTKEYS.md#disc-swap) has the details.

### Pack-in games

The bundled ROM pack is replaced with one game per platform, each with an
explicit grant to redistribute it and no third-party characters or names.
Each game is installed with its license notice. See
[PACK-IN-GAMES.txt](PACK-IN-GAMES.txt) for the games, their licenses, and the
upstream games that were removed and why; `mods/bundled-roms.txt` is the list
the build uses. Each game also comes with its description and details, box
art, a screenshot, its title screen and a marquee where there is one
(`mods/pack-in-media.txt`), for the ES-DE theme and Nano's other themes. The
box art is drawn for this project in each console's style and some
screenshots are captured from the games; `tools/pack-in-art` has the scripts.

## Building

On Linux with `curl`, 7-Zip (`7zz` or `7z`), `xz`, `zstd`, `unzip`, `e2fsck` and
`resize2fs`, `setfattr`, `flock`, `cc`, `python3`, `sudo` (to loop-mount the system
image), `debugfs`, erofs-utils' `fsck.erofs` and `mkfs.erofs` (1.7 or later),
AOSP's `unpack_bootimg`, `lz4`, `avbtool` and `secilc` on `PATH`, `MKBOOTIMG`
naming AOSP's `mkbootimg` (or `mkbootimg.py`), `AVB_KEY` naming AOSP's
`external/avb/test/data/testkey_rsa4096.pem`, the libraries of the tests
(`scripts/ci_host_libraries.sh` installs them on Ubuntu) and about 40 GB free (or, on
any OS, with Docker: Building with Docker, below):

```sh
scripts/build.sh
```

This downloads the official release, applies each script in `mods/` to its
system partition, and writes `out/RG_Cube_Thimsy_OS_v1.0.pac`
(`..._v1.0a.pac` with `SYSTEM_IMG`, and `..._v1.0_ES-DE.pac` with `ESDE_APK`).
The last line names the package, its version, release and commit.

- First all of Android's tests run (Tests, below), about 20 minutes on four
  processors. When one fails, or a library they need is missing, the build stops
  there: it writes no package, and `out/` keeps what an earlier build left. They do
  not run again while no file changes. `SKIP_TESTS=1` builds without them.
- `THIMSY_RELEASE` names the build within its version, for example
  `THIMSY_RELEASE="test 40"` (with Docker, `-e THIMSY_RELEASE="test 40"`). It
  is stored as `ro.thimsy.release`, and with `SYSTEM_IMG` (1.4.4) Nano shows
  it after the version ("Thimsy 1.0a test 40") in System Information
  (Settings, or Quick Menu > Device); on the 1.2 base it is only in `build.prop`
  (`getprop ro.thimsy.release`). Up to 40 letters, digits, dots, hyphens and
  underscores, in words split by single spaces; without it the build shows
  only the version.
- The commit the build is made from is stored as `ro.thimsy.commit` (with
  `-dirty` when tracked files have uncommitted changes, `mods/`, `scripts/` or
  one of the `tools/` folders the build uses has a file git doesn't know, or
  `REFRESH_CORES=1` is set), shown in
  System Information with `SYSTEM_IMG` and only in `build.prop` on the 1.2 base.
  `THIMSY_COMMIT` sets it instead; a checkout without git leaves it out. When
  those folders change while the build still reads them (a branch switched, a
  file edited), the build stops.
- The build puts the dock fix (External monitors, below) in the dtbo of both
  slots (`DTBO` and `DTBO_B`); `DOCK_FIX=1` is the default, and `DOCK_FIX=0`
  keeps the stock dtbo. The patched image must be, byte for byte, the one
  approved for the RG Cube (`tested_sha256` in `scripts/patch_dtbo.py`), or
  the build stops. That image is TH2 (`c87ece8c...`), which runs on an RG
  Cube in test 42: the dock fix of DK1 (`1b727faa...`, with fix A) and the
  charge temperature steps (Charging, below). Test 40 and 41 shipped an
  earlier image, `94c0f3d4...`, without fix A, which booted on a Cube but
  with a powered dock gave neither USB host nor picture. The step also needs
  `fdtoverlay` on `PATH` (the Docker image has it).
- The build puts the charging fix (Charging, below) in the charger manager in
  `vendor_dlkm`; `CHARGE_FIX=1` is the default with `SYSTEM_IMG`, and
  `CHARGE_FIX=0` keeps the stock module (the default without `SYSTEM_IMG`:
  CM12 has run only with the 1.4.4 system). The stock module's sha256 is checked, and the patched module
  must be, byte for byte, the one tested on the RG Cube in test 42
  (`TESTED_SHA256` in `scripts/sprd_cm.py`), or the build stops.
- The build puts the composer fix (The vendor composer, under External
  monitors, below) in `vendor_a`; `COMPOSER_FIX=1` is the default with
  `SYSTEM_IMG` (SLEEP and CT4K), `COMPOSER_FIX=ct4k` applies CT4K alone, and
  `COMPOSER_FIX=0` keeps the stock composer (the default without
  `SYSTEM_IMG`: the composer fix has run only with the 1.4.4 system). The stock composer's sha256 is checked, and the patched
  one must be, byte for byte, a composer that ran on the RG Cube in test 42
  (`SLEEP_CT4K_SHA256` or `CT4K_SHA256` in `scripts/patch_vendor.py`), or the
  build stops.
- A build with `DOCK_FIX`, `CHARGE_FIX` or `COMPOSER_FIX` at another value than
  its default says so in its name and in Settings, for example
  `..._v1.0a_DOCK0.pac` or `..._v1.0a_COMPOSERCT4K.pac`, so it never replaces the
  release's.
- `REFRESH_MODES=1` (with `SYSTEM_IMG` only) puts a test copy of the
  DisplayPort driver in `vendor_dlkm`: the release's module plus 1080p50 and
  1080p100, each offered only to a monitor whose EDID lists it
  (`REFRESH` and `REFRESH_SHA256` in `scripts/sprd_drm.py`). It has not run on
  an RG Cube yet: it is for the device test in refresh_matching_plan.md
  (phase 2). Such a build is named `..._v1.0a_REFRESH.pac`, and Nano's System
  Information (Settings, or Quick Menu > Device) shows "REFRESH" after the
  release. `REFRESH_MODES=0` keeps the
  release's module. Unset, the default, follows `REFRESH` (off). Nothing switches to these modes by itself yet; `cmd display
  gammaos-monitor-mode try 1920 1080 50` tries one.
- `EDID_1440=0` (with `SYSTEM_IMG`) gives the DisplayPort driver's 2560x1440
  the mode table's own timing again (59.93 Hz, 297 MHz: build 43's module,
  `TABLE1440_SHA256` in `scripts/sprd_drm.py`; `2afb8274...` with build 53's
  fix G, `47ad1bd2...` before it). Unset, the
  default, follows `EDID1440`, which is on by default in build 44
  (`3576c5d6...` with fix G, `a26a8f82...` before it): a 2560x1440 at 59 to 61 Hz that the monitor's EDID lists is
  used instead, when the Cube can drive it. It was not stable on the owner's
  RG Cube with the KTC H27S17 (2026-12-16; TODO.md, 1440p timing), where the
  table's timing had been. It is the default, so the
  build keeps the release's name, with or without `EDID_1440=0`.
  With `REFRESH_MODES=1` the pins are `REFRESH_SHA256` and
  `REFRESH_TABLE1440_SHA256`. The build log names the module it must write.
- `PR_SWAP=1` (with `SYSTEM_IMG` and `DOCK_FIX=1` only) adds the
  power-role swap to the dock fix in dtbo (`--pr-swap` in
  `scripts/patch_dtbo.py`, stage 1c of usb_c_dock_plan.md), and Nano then
  asks a dock the Cube powers to power the Cube instead, once per plug-in
  (USB-C docks, under External monitors). It has not run on an RG Cube
  yet. The dtbo must be byte for byte the image `prswap_sha256` pins
  (`5fd10900...`). The build is named
  `..._v1.0a_PRSWAP.pac`, so it never replaces the release's, and Nano's
  System Information shows "PRSWAP" after the release. `PR_SWAP=0`, the
  default, leaves it out.
- `sudo` asks for its password once, at the start, and the build keeps it
  valid until it ends (it refreshes it every minute in the background). A
  build left unattended past a password prompt it can't answer, for example
  one started without a terminal, needs `NOPASSWD` for the build user in
  sudoers instead.
- One build at a time uses `work/`; a second one stops at once. A build also
  stops when an earlier one left its image mounted or on a loop device.
- The release's PAC is checked against its own CRCs the first time it is used
  (`pactool.py verify`), and its sha256 is recorded next to it; later builds
  check that.
- `SYSTEM_IMG` must have the sha256 the `manifest.txt` beside it gives (where
  there is one, as in `out/aosp/`) and be as long as its filesystem: a damaged
  or cut-off copy stops the build. So does one whose `manifest.txt` names another
  version of the Thimsy patch than the checkout's.
- A finished package that can't take its name, because a program still has the
  last `.pac` open for example, stays in `out/` as `<name>.pac.partial`; the
  build says so, and it only needs renaming.
- The RetroArch cores, their info files and the PPSSPP core's
  assets are the libretro buildbot nightlies pinned, by sha256, in
  `mods/retroarch-cores.lock`. `scripts/refresh_cores.sh` (or the build with
  `REFRESH_CORES=1`) downloads the current ones into `work/cache` and rewrites
  the lock. The buildbot keeps only its latest nightly, so a build without
  those cached files fails once a core is rebuilt there, until the lock is
  refreshed. `ALLOW_BUNDLED_CORES=1` lets a core, or the info files, that can't
  be downloaded as pinned keep the base image's copy instead of failing.
- The Button Map's arcade tables (`mods/buttonmap-arcade`) are checked
  against the arcade cores the build ships (`scripts/check_arcade_tables.py`
  from `mods/10-update-emulators.sh`, on the 1.4.4 base, which installs
  them): a table made for another core zip than the lock pins, or for
  another `.so` size, fails the build. After `REFRESH_CORES=1` (or
  `scripts/refresh_cores.sh`, which lists them) regenerate the tables that
  changed with `tools/arcade-inputs`, or build with `ALLOW_STALE=1`, which
  ships them with a warning. An arcade core kept from the base under
  `ALLOW_BUNDLED_CORES=1` is never the lock's build: its size only warns.
- The libretro buildbot keeps only its latest build of each core, so a machine
  without the locked nightlies in its cache can't download them again.
  `scripts/shipped_cores.sh` takes the unpacked cores from a Thimsy image that
  shipped them (its `/system/etc/retroarch.tar.zst`) into the cache, each
  checked against `mods/retroarch-cores-shipped.lock`, and the build uses
  them while the lock still names the same nightlies.
- The Android Games helper is signed with `work/cache/nano/android-games.keystore`.
  When it is missing the build stops; `NEW_KEYSTORE=1` creates a new key,
  which devices with the old one won't take as an update.
- The PanVK driver package is signed with `work/cache/panvk/panvk-driver.keystore`,
  the same way (`scripts/build_panvk_driver.sh`).

The tools it uses:

- `scripts/pactool.py` lists, extracts, and replaces images in the Unisoc
  `.pac` firmware package, checks and recomputes its CRCs, and sets the
  product version and alias that flash tools such as ResearchDownload show.
- `scripts/lptool.py` lists, extracts, and replaces logical partitions
  (`system_a`, `vendor_a`, ...) in the raw `super_full.img`.
- `tools/crc16arc.c` is the CRC-16/ARC helper `pactool.py fixcrc` and
  `verify` use.
- `scripts/sprd_drm.py` is the patch to the vendor kernel's DisplayPort driver
  (`sprd-drm.ko`). `scripts/patch_vendor_dlkm.py` applies it to the copy the
  kernel loads at boot, in the compressed EROFS `vendor_dlkm` partition, which
  it rebuilds (`scripts/erofs_image.py`) with every file's owner, mode and
  SELinux label, the original UUID and build time, and no filesystem feature
  the original lacks. `scripts/patch_vendor_boot.py` applies it to the copy
  recovery loads, in `vendor_boot`, then repacks that image and signs it again
  with the AOSP test key it was signed with. The same two scripts change the
  order the kernel modules load in (Boot time, below). With `SYSTEM_IMG`,
  `build.sh` sets `THIMSY_DP_ALL_MODES=1`, and the `vendor_dlkm` copy also
  offers a fixed table of modes (TV 720p60, 1080p60 and 1080p120, one
  2560x1440 at about 60 Hz, TV 4K at 30 Hz and TV 4K at 60 Hz as YCbCr
  4:2:0, each only when the monitor lists it, with 1080p60 the only
  preferred mode) and sets the display clock again on a mode change
  (External monitors, below); recovery's copy never does. Both copies get
  the rest: the interrupt guard, the hot-plug fix, fix E, fix F and fix G
  (build 53: an unplug while DisplayPort is off is reported, and DisplayPort
  audio refuses while the controller is unpowered). Each copy
  must be, byte for byte, the module `RELEASE_SHA256` in
  `scripts/sprd_drm.py` pins (MOD-Y1-E with fixes F and G and EDID1440,
  `3576c5d6...`, for `vendor_dlkm` with `SYSTEM_IMG`; the plain module,
  `2af6bc5d...`, for recovery and for `vendor_dlkm` without it; before fix G
  they were `a26a8f82...` and `ffa6102f...`), or the build
  stops. `EDID_1440=0` gives `vendor_dlkm` build 43's 2560x1440 timing instead
  (`2afb8274...`, `TABLE1440_SHA256`, `47ad1bd2...` before fix G: 2560x1440
  always at the table's 59.93 Hz timing).
- `scripts/sprd_cm.py` is the patch to the vendor charger manager
  (`sprd-charger-manager.ko`, Charging, below). `scripts/patch_vendor_dlkm.py`
  applies it (CM12: PDHUB and PD10W) to the `vendor_dlkm` copy, which boot
  and off-mode charging load, and checks that the image's `sprd_tcpm.ko` is
  the one whose port fields PD10W reads; `--stock-charger` (`CHARGE_FIX=0`)
  skips both. Recovery's copy in `vendor_boot` stays stock. The vendor
  modules carry no signature, and the patch changes code words only, so the
  module's size, `vermagic` and symbol versions stay as they were, and the
  module lists load it after `sprd_tcpm.ko` and `sprd_battery_info.ko` as
  before.
- `scripts/sprd_hwc.py` is the patch to the vendor composer
  (`/vendor/lib64/hw/hwcomposer.unisoc.so`, The vendor composer, below).
  `scripts/patch_vendor.py` applies it to `vendor_a`, an ext4 image. The
  patch changes code words only, so the library keeps its size, and
  `scripts/ext4_image.py` writes the changed 4 KiB blocks over the file's
  own blocks in the image: its inode, owner, mode, times and SELinux label
  (`vendor_file`) and every other byte of `vendor_a` stay as they were. It
  refuses an image with shared (deduplicated) blocks, a file with holes or
  unwritten extents where it changes, or an image `e2fsck -fn` doesn't pass,
  before or after, and it reads the file back and compares the whole image
  with the original afterwards. The 32-bit copy in `/vendor/lib/hw` isn't
  used by the 64-bit composer service and stays stock.
- `scripts/patch_dtbo.py` makes the dock fix in the RG Cube's board overlay,
  entry 2 of the `dtbo` image (`patch`), and checks a patched image (`check`):
  every change is there and nothing asks for more than 5 V or offers more
  than 5 V 1 A. `patch --tested` (the build's) also adds the charge
  temperature steps (`thermal2`, Charging, below) and requires the approved
  image; `patch` alone leaves the stock steps (DK1, for testing), and
  `--jeita thermal2` adds them to a test image. `check` says whether the
  steps are the approved ones. Given `vendor_boot` too, and with
  `fdtoverlay` on `PATH`, it applies the overlay to the base device tree as
  the bootloader does and checks the result; `DOCK_FIX=1` builds do that
  with the build's own `vendor_boot`, and the Docker image has
  `fdtoverlay`. The patch itself
  works on the image, in Python: no `dtc`. It finds the nodes by what they
  are, checks each value before changing it, and refuses an image it doesn't
  know, or one changed only in part.
  `scripts/avb_footer.py` reads an image's AVB footer and signs a patched
  image the same way (salt, properties, algorithm, rollback index);
  `patch_dtbo.py` first re-signs the unpatched image and requires the
  original back, byte for byte.
- `scripts/odm_sepolicy.py` compiles the SELinux policy for the new system,
  exactly as init would, and stores it on the odm partition with the system's
  policy hashes. Anbernic's odm carries the policy for the 1.2 system, so
  without this init compiled the policy at every boot, about a second before
  anything else could start.
- With `SYSTEM_IMG`, `scripts/check_charger_rc.py`,
  `scripts/check_charger_binary.py` and
  `scripts/check_buttonmap_assets.py` read the image (with `debugfs`) before
  the long steps and stop the build when its `init.rc` starts the off-mode
  charger before waiting for the RG Cube's battery, when its charger looks
  for the battery only once, or when it lacks the files
  Nano's button map reads (`/system/etc/nano_xmb/buttonmap` and the controller
  drawings).

### Building with Docker

On Windows, macOS or Linux, Docker supplies every tool above. It must be
Docker Desktop, or Docker Engine running as root: rootless Docker and Podman
can't loop-mount the system image. Clone this branch (on Windows, git keeps
its scripts' LF line endings: `git clone -b nano-144
https://github.com/KristopherTadlock/thimsy-os.git`), then in the checkout:

```sh
docker compose run --rm build
```

The first run builds the image, which takes a few minutes; after pulling a
change to `.devcontainer/` or `tools/hakux/`, rebuild it with `docker compose
build` (or add `--build` to `run`). Docker needs about 40 GB free on its own
disk (Docker Desktop: Settings, Resources). Settings go with `-e`, before
`build`, and any other command after it:

```sh
docker compose run --rm -e REFRESH_CORES=1 build
docker compose run --rm build tests/run.sh all
docker compose run --rm build installer/tests/run-all.sh   # the installer's tests
docker compose run --rm build bash                         # a shell in the build environment
```

- The image also has the installer's tools (Rust, Flutter and their Linux
  libraries); [`installer/README.md`](installer/README.md) has its commands.

- The `.pac` is written to `out/` in the checkout. Downloads and disk images
  stay in the Docker volume `thimsy-os-nano-work`, and
  `docker volume rm thimsy-os-nano-work` frees that space; the next build
  downloads everything again.
- `docker compose run --rm build` builds Thimsy 1.0, on the 1.2 base: the
  Nano home, the Android Games helper and PanVK as the system's alternate
  driver come only with `SYSTEM_IMG` (1.4.4), so it signs no apps and needs
  no keystore (`scripts/build_144.sh` does; Building on the 1.4.4 base,
  below). PanVK's
  driver package is still copied to `/sdcard/GPU Drivers/`. A monitor's
  Output Resolution (External monitors, below) and Nano's build rows (the
  `THIMSY_RELEASE` name and the commit) also come only with 1.4.4; a Docker
  build still stores both in `build.prop`. The dock fix in dtbo (`DOCK_FIX`)
  is on the vendor side, so Docker builds carry it too.
- The container runs privileged and as root, since the build loop-mounts the
  system image. When a command ends, the files it created in the checkout are
  given back to the checkout's owner. On Linux the empty `work/` folder Docker
  makes for the volume stays root's: `sudo rmdir work` before building without
  Docker. Files made from VS Code's Dev Container are root's too.
- `ESDE_APK` must name a file inside the checkout (for example
  `-e ESDE_APK=out/ES-DE.apk`): it is the only host folder the container sees.
- Docker can't compile the 1.4.4 system, so `docker compose run --rm build`
  alone keeps the 1.2 release's system. `scripts/build_144.sh` compiles it
  outside Docker and then runs the Docker build with it (Building on the
  1.4.4 base, below).
- A Windows checkout made before the scripts' line endings were fixed (or one
  that switched here from a branch without `.gitattributes`) keeps its CRLF
  scripts, which fail in Linux (`/usr/bin/env: 'bash\r': No such file or
  directory`, or `$'\r': command not found`). With your changes committed or
  stashed, `git rm -r -q --cached .` and then `git reset --hard` check them
  out again with LF.
- In VS Code, **Dev Containers: Reopen in Container** opens the checkout in
  the same environment (`.devcontainer/`), sharing the same `work/` volume.

### Building on the 1.4.4 base

The Nano home, Thimsy's boot picture and boot animation, and a system
without Google's apps come only with a GammaOS Next 1.4.4 system compiled
from GammaOS's source with the Thimsy patch series (`patches/thimsy/`, 1.4.4 base
and the Nano home, above). A Docker build on its own keeps the 1.2
release's system instead: GammaOS's home, logos and animation, and Google's
apps. `scripts/build_144.sh` makes a 1.4.4 build in one command:

```sh
THIMSY_RELEASE="test 41" scripts/build_144.sh
```

It runs all of Android's tests first, before the compile that takes hours, and
stops when one fails.

1. `scripts/aosp/system.sh` fetches GammaOS's source at the 1.4.4 base
   commit (`0bc531e2d`, BACKPORTS.md) if it isn't there yet, resets it there,
   applies the patch and builds `lineage_arm64_bgN` the way GammaOS builds a
   release (`buildbot_unified.sh treble 64GN nosync`, uncompressed APEXes).
   Every run makes the tree's files exactly the base with the patch, so an
   edit made in the tree by hand and not yet in the patch is undone rather
   than built; it rewrites only the files that differ, so a build after a
   small patch change is incremental. A folder that holds anything else and is
   no git checkout is refused and left as it is, and only one compile at a time
   uses the tree: a second one stops at once. It
   then exports the system image, the host tools `nano-bootlogo` and
   `nano-fontpack` (with their libraries) and the logo's SVG and font, with a `manifest.txt` of the base
   commit and the patch's and image's sha256s.
2. The export is copied to `out/aosp/`.
3. `scripts/build.sh` runs in Docker with `SYSTEM_IMG` and those files, as
   any Docker build does, and writes `out/RG_Cube_Thimsy_OS_v1.0a.pac`. It
   refuses an `out/aosp/` built from another version of the patch.
   `THIMSY_RELEASE`, `THIMSY_COMMIT`, `DOCK_FIX`, `CHARGE_FIX`,
   `COMPOSER_FIX`, `REFRESH_MODES`, `EDID_1440`, `PR_SWAP`, `SKIP_TESTS`,
   `THIMSY_TESTS_HERE`, `NEW_KEYSTORE`, `REFRESH_CORES`, `ALLOW_BUNDLED_CORES` and `ALLOW_STALE`
   pass through
   (`ESDE_APK` is for the 1.2 base only).

`--system-only` stops after step 2, and runs no test: it makes no package.
`--pac-only` starts at step 3, which then runs them. The
first compile downloads about 20 GB, checks out about 120 GB, writes about
150 GB more and takes hours; later ones rebuild only what the patch changed.
`THIMSY_AOSP_JOBS` lowers the compile's parallel jobs (one per physical core
by default): it needs about 2 GB of memory per job, and builds in 16 GB of
RAM only with plenty of swap. `THIMSY_AOSP_NINJA_ONLY=1` resumes a compile
that stopped (a crash, a restart of the PC, or stopped by hand) without Soong's and Kati's
analysis, which takes about two hours and more memory than any other step on
a 16 GB host: it runs `ninja` on the last build's plan. It works only when
that plan's analysis finished on the tree as it is now: the script refuses
when the patch or the tree changed after it, or when the last build stopped
before its analysis finished.

Step 3 signs the Android Games helper and PanVK's driver package, so the
Docker volume needs their keystores, `work/cache/nano/android-games.keystore`
and `work/cache/panvk/panvk-driver.keystore` (Building, above); without them
it stops. Copy them in once from a folder in the checkout, for example with
both files in `keys/` (git ignores it):

```sh
docker compose run --rm build bash -c 'install -D -m 600 keys/android-games.keystore work/cache/nano/android-games.keystore && install -D -m 600 keys/panvk-driver.keystore work/cache/panvk/panvk-driver.keystore'
```

`NEW_KEYSTORE=1` makes new keys instead, which devices with the old ones
won't take as an update.

The tree must be on a case-sensitive Linux filesystem. On Linux, set
`AOSP_DIR` to its folder, or to an empty or new one to fetch it into; run `sudo scripts/aosp/setup_host.sh` once on an
Ubuntu 22.04 host for the packages and a user to build as. On Windows,
`build_144.sh` (from Git Bash) compiles in a WSL distro kept for it,
`thimsy-aosp`, in `/aosp/gammaos` as user `builder`
(`THIMSY_AOSP_DISTRO`, `AOSP_DIR` and `THIMSY_AOSP_USER` change them). Set
it up once from PowerShell in the checkout, with the distro's disk on a drive
with about 400 GB free (here `D:`):

```powershell
docker pull ubuntu:22.04
docker create --name thimsy-rootfs ubuntu:22.04
docker export thimsy-rootfs -o $env:TEMP\ubuntu-22.04.tar
docker rm thimsy-rootfs
wsl --import thimsy-aosp D:\WSL\thimsy-aosp $env:TEMP\ubuntu-22.04.tar --version 2
wsl -d thimsy-aosp -u root -- bash scripts/aosp/setup_host.sh
```

WSL's memory is set in `%USERPROFILE%\.wslconfig` (`[wsl2]`, then `memory=`
and `swap=`), shared with Docker Desktop; `wsl --shutdown` applies a change.
With 16 GB of RAM, `memory=13GB` and `swap=40GB` are enough; with 32 GB or
more, give WSL most of it.

### hakuX from source

`tools/hakux` builds the hakuX APK in `mods/added-apps.txt` in Docker, with
the fixes in `tools/hakux/patches`:

```sh
docker compose run --rm hakux
```

It checks out [hakuX](https://github.com/rfandango/hakuX) at the commit
`tools/hakux/build.sh` names, applies the patches in `tools/hakux/patches`
(`series` gives each one's source), fetches the native dependencies at the
revisions hakuX's `android/README.md` names (but `nv2a_vsh_cpu` at xemu's
`1115255`: hakuX's `561fe80` is in no published repository), runs hakuX's
host tests, and writes to `out/hakux/`:

- `hakuX-<version>-<commit>-thimsy<N>-unsigned.apk`, the release build;
- `...-testkey.apk`, the same signed with a throwaway key, never to ship. It
  installs only on a device without Thimsy's hakuX: uninstall that first,
  which deletes hakuX's data (settings and saves);
- `...-source.tar.xz`: the source it was built from (hakuX with the patches
  applied, its FEX submodule, the native dependencies and `tools/hakux` as git
  has it), which the GPL requires alongside the APK. Unpacked in a checkout of
  the Thimsy commit that made it, it builds again, fetching no source (Gradle
  still downloads its dependencies the first time):
  `docker compose run --rm -e SOURCE_DIR=<its folder> hakux`. The mirrored
  build's tarball is rebuilt this way, and its `-build-manifest.json` has the
  hashes to compare with;
- `...-build-manifest.json`: every source revision, patch, tool and output
  sha256.

Building it accepts Google's Android SDK License Agreement: the image runs
`sdkmanager --licenses`. `-e KEY_PROPERTIES=<key.properties in the checkout>`
signs the release with that key instead, as
`hakuX-<version>-<commit>-thimsy<N>.apk` (with no unsigned or test-key copy).
Keep the key and its `key.properties` outside `tools/hakux` (the source
tarball packs that folder, and the build refuses a key there); `.gitignore`
keeps `keys/`, `key.properties` and keystores out of git. To ship a build:

1. Sign it with the project's key in `keys/` (`keys/hakux-release.jks`, its
   certificate's SHA-256 `589739e3c8c0e58cd57d8a27ce18abe781d32cdfc2d3ca05ff289210fe9752a1`):
   `docker compose run --rm -e KEY_PROPERTIES=keys/key.properties hakux`.
   Installed copies update only from an APK signed with the key they were
   signed with, so the build stops when the APK has another certificate. Back
   up the keystore and `keys/key.properties` outside the checkout: losing them
   means the next build can't update installed copies, as happened to the key
   before this one.
2. Upload the APK, its `-source.tar.xz`, its `-build-manifest.json` and
   hakuX's license (its `LICENSE` and `COPYING` one after the other, as
   `hakuX-LICENSE.txt` in `app-mirror-1`) to a mirror release. The names carry the build, so they don't replace the
   current build's files.
3. In `mods/added-apps.txt`, update hakuX's line (file name, `url`, `sha256`;
   `source=` stays hakuX's tree at its commit, and the tarball sits beside the
   APK as now) and the comment above it. `tests/unit/test_hakux.py` checks the
   line against `tools/hakux/build.sh` (commit and `THIMSY_BUILD`).
4. Update the emulator table and the hakuX paragraph above, and the APK name
   in `tests/e2e/test_offline_mods.py`. Bump `THIMSY_BUILD` in
   `tools/hakux/build.sh` before the next patch set.

### YabaSanshiro 2 from source

`tools/yabasanshiro2` builds the YabaSanshiro 2 APK in `mods/added-apps.txt`
in Docker, the way `tools/hakux` builds hakuX:

```sh
docker compose run --rm yabasanshiro2
```

devMiyax publishes YabaSanshiro 2 only on Google Play and the App Store,
plus its GPL source for the Android and iOS apps at
https://www.yabasanshiro.com/download. `tools/yabasanshiro2/build.sh` fetches
that source tarball (`yabasanshiro-src-1.20.55.tar.gz`, checked against its
sha256), unpacks it in a new folder, applies the edits in
`tools/yabasanshiro2/patches` (`series` says why each is needed), and builds
the free build (package `org.devmiyax.yabasanshioro2`, Gradle's `release`
variant, minified; the paid Pro build, `.pro`, is never built or mirrored) in
the container: the project's own CMake build for the native core (arm64-v8a
only, the devMiyax SH-2 dynarec), then its Gradle build with Gradle 8.13, AGP
8.12.3 and Java 17. The source leaves out its two submodules, so `oboe`
(1.10.0) and `rcheevos` (v12.5.0) come from their repositories at pinned
commits, and the project's CMake downloads libchdr (a pinned commit of
devmiyax/libchdr) and libpng 1.6.37 (sha256-pinned); the mirrored build's
`-build-manifest.json` lists all of it. The build runs nothing downloaded
that is not an Android SDK/NDK tool (`sdkmanager`, checked), Gradle (checked
against Gradle's published sha256) or the project's own build files; the
distribution's `gradle-wrapper.jar` is not the jar Gradle publishes for 8.13,
so it is never run.

The distribution has its keys removed (the Firebase, ad and OAuth values are
the placeholder `REPLACE_WITH_YOUR_OWN_VALUE`), so this build has no cloud
sign-in, cloud saves, ads or purchases; the emulator itself needs none of
them. The ads SDK refuses the placeholder app ID as the app starts (thimsy1
died before its first screen), so `patches/0004` gives it an ID of the right
form that belongs to no account; with no Google Play services no ad loads. It writes to `out/yabasanshiro2/`:

- `YabaSanshiro2-<version>-thimsy<N>.apk`, signed with a **throwaway debug
  key** made inside the container (`work/yabasanshiro2/debugkey.jks`), not
  Thimsy's. To ship it under Thimsy's key, re-sign it as the owner
  (`apksigner sign --ks keys/<keystore> ...`): that changes its sha256, which
  `mods/added-apps.txt` pins, and an installed copy from the first key can't
  be updated by it (uninstall first, which deletes its data);
- `...-source.tar.xz`: the source it was built from (the distribution as
  patched, `oboe`, `rcheevos`, the licence texts and `tools/yabasanshiro2`),
  which the GPL requires alongside the APK. Unpacked in a checkout of the
  Thimsy commit that made it, it builds again (`docker compose run --rm -e
  SOURCE_DIR=<its folder> yabasanshiro2`; libchdr, libpng and Gradle's
  dependencies are still downloaded). The thimsy1 tarball was made before
  `mirror-cmake-deps.sh` was added to the folder, so its `tools/yabasanshiro2`
  lacks only that file and `build.sh`'s check that the folders match stops;
  copy the checkout's `mirror-cmake-deps.sh` into the unpacked
  `tools/yabasanshiro2` first (review50). `...-cmake-deps-source.tar.xz` holds the
  source of those two downloads (libchdr at the commit the project's CMake pins,
  libpng 1.6.37 with its pinned sha256; written by
  `tools/yabasanshiro2/mirror-cmake-deps.sh`), so the mirror keeps the source of
  everything linked in. The rebuilt APK has the same native
  core, code and files as the mirrored one except `resources.arsc`, which
  differs from build to build, so the APK itself is not byte-identical and
  the mirrored file's sha256 (in the manifest) is the one that counts;
- `...-build-manifest.json`: every source revision, patch, tool and output
  sha256, and what the APK declares;
- `YabaSanshiro2-LICENSE.txt` (the distribution's GPL texts) and `SHA256SUMS`.

To mirror a build: upload those files to a release of this repo (`app-mirror-2`
has thimsy1 to thimsy7; its `SHA256SUMS` lists only thimsy1 and thimsy2 so far, add each new build's lines to it), then put the APK's file name, `url` and `sha256` in its line in
`mods/added-apps.txt` (`source=` is the mirrored source tarball) and bump
`THIMSY_BUILD` in `tools/yabasanshiro2/build.sh` before the next patch set.

### Dolphin from source

Thimsy ships Dolphin built from source by `tools/dolphin` (owner's decision,
2026-12-16, OWNER_DECISIONS_45.md dolphinsrc53), in Docker, for arm64-v8a only.

```sh
docker compose run --rm dolphin                                                   # test build (Dolphin Debug)
docker compose run --rm -e VARIANT=release -e KEY_PROPERTIES=keys/<file> dolphin   # the build Thimsy ships
```

It checks out [Dolphin](https://github.com/dolphin-emu/dolphin) at the
commit `tools/dolphin/build.sh` names (`a33da0457`, 2609-382, master on
2026-12-14, the newest development build on 2026-12-16), with its
submodules but the Windows-only ones and the libraries Dolphin's CMake
would otherwise download while it configures (cubeb, and mGBA since
`8a4bd4bc21`), and applies the patches in `tools/dolphin/patches`:

- 0001, a build fix: Dolphin's CMake dropped a compile option when the
  source path starts with `/w`, as `/workspaces` does;
- 0002, crash fix: Dolphin crashed (a null pointer in its native code) when
  the screen turned off while a game was still starting: Android asks the
  app to save its state then, and Dolphin saved a game state before the
  game had started. It now saves one only for a running or paused game;
- 0003, fast forward with VSync on: fast forward turned Dolphin's VSync
  off and on, which rebuilds the Vulkan swap chain and crashed on every
  Vulkan driver. VSync now stays as set, and while the speed limit is off
  Dolphin shows a frame only once the game's frame time at full speed plus
  5% has passed (at least 17.5 ms, at most 50 ms), drawing the others
  without showing them, so fast forward runs as fast as before.
  Nothing changes with VSync off (Thimsy's setting for now) or at normal
  speed. Thimsy can turn Dolphin's VSync on later (GFX.ini `[Hardware]
  VSync = True`) once this is checked on the Cube.

Dolphin's new Emulation Menu hotkey is not added (Thimsy does not support
it). The patches are applied without a commit, so the app's versionName
stays `2609-382`; the emulator's own version (About, logs) reads
`2609-382-dirty`. `build.sh` pins that version (`DOLPHIN_VERSION`) and stops
if git gives another. The script copies Dolphin's `Data/Sys` into the app's
assets before Gradle runs (Dolphin's CMake does it only while it configures,
after Gradle has merged the assets on a clean checkout, so the first test
build had no Sys folder and its GameCube games no fonts), and its check
fails an APK without `assets/Sys`. Each run deletes the last run's files in
`out/dolphin/` and writes (`<commit>` is 9 characters, as `a33da0457`):

- `dolphin-<version>-<commit>-thimsy<N>-debug.apk` (the default): Dolphin's
  own debug build type. It installs as `org.dolphinemu.dolphinemu.debug`
  ("Dolphin Debug"), beside the installed Dolphin, with its own data, so the
  two can be compared. Its native code (the emulator) is optimised as the
  release's is; Android runs a debug app's Java code less optimised, so its
  menus can be a little slower. Gradle signs it with its debug key, which
  stays in the work volume, never in git;
- with `VARIANT=release`, `org.dolphinemu.dolphinemu`: signed with the key
  `KEY_PROPERTIES` names as `dolphin-<version>-<commit>-thimsy<N>.apk`
  (the copy Thimsy ships), else unsigned plus a `-testkey.apk` signed with a
  throwaway key, only for trying on a Cube;
- `...-source.tar.xz`: the source it was built from;
- `...-build-manifest.json`: every source revision, the libraries fetched,
  the APK's package, versions and signer, the tool versions and the output
  sha256s.

Thimsy's Dolphin is signed with its own release key, made on 2026-12-16
(owner: "use our own key"; certificate SHA-256
`1f7911be9580bde27d1214b593ebfad308b94d73dc7037b07fccc3b5e131d037`, alias
`thimsy-dolphin`). It is kept outside git with its `key.properties` and
backed up by the owner. Every later Dolphin build must be signed with this
same key, or it will not update installed copies. To build: copy the key and
its properties into a plain clone's `keys/` (gitignored; a git worktree does
not work, as the source tarball step reads the checkout with git inside the
container), run the release build with `KEY_PROPERTIES` (the build refuses a
key inside `tools/dolphin`, and an APK whose certificate is not the one
above), then delete the copy. 2609-382 thimsy3 is in
`app-mirror-2`.

Earlier Thimsy builds shipped upstream's 2609-197, signed with Dolphin's
own key, and Android does not update an app from an APK signed with another
key. So setup replaces that Dolphin (`mods/45-replace-dolphin.sh`, set out in
`mods/dolphin-replace.hook`): while Dolphin is not running, it copies
Dolphin's app folder and its `Android/data` folder (settings, `Hotkeys.ini`,
`GFX.ini`, game settings, saves, states, the MaliSX2 driver, and the links
Move Emulator Files made to the card, kept as links) to `/data/thimsy_replace`,
uninstalls Dolphin, installs Thimsy's and puts everything back with the new
install's owner and SELinux labels. It needs room on internal storage for
the copy (plus 256 MB), else Dolphin is left as it is. A run cut off
anywhere is finished by the next setup run; the copy is deleted only once
everything is back. If Dolphin was used in between, nothing in its
`Android/data` folder (saves, states, settings) is overwritten: when the
uninstall had deleted nothing yet, Dolphin goes on with its newer data;
otherwise all of the data from before comes back and the newer folder is kept
in `/data/thimsy_replace/org.dolphinemu.dolphinemu.new-<time>`. Android's own
records for the app are not kept: a
folder picked by hand in Dolphin must be picked again (Nano gives back the
folders it set up), and so must permissions given by hand. Setup runs on a
fresh install and when switching between Nano and Android mode, not after
an Update install (TODO.md, "Dolphin from source"). A Dolphin with
Thimsy's key is updated in place.

Sources, Gradle's cache and the native build stay in `work/dolphin` (the
`thimsy-os-nano-work` volume). `THIMSY_JOBS` (12) and `THIMSY_LINK_JOBS` (2)
cap the native build's jobs.

To ship a new build:

1. Put the fixes in `tools/dolphin/patches` and list them in `series`, as for
   hakuX (each one upstream commit, or `thimsy:` for Thimsy's own). Bump
   `THIMSY_BUILD` in `tools/dolphin/build.sh` with each new patch set; for a
   new commit set `DOLPHIN_COMMIT` and `DOLPHIN_VERSION`.
2. Try the test build or the `-testkey` release on a Cube, then build the
   release with `KEY_PROPERTIES` and Thimsy's Dolphin key (above).
3. Mirror the signed APK with its `-source.tar.xz` and `-build-manifest.json`
   in an `app-mirror-<n>` release, and fill Dolphin's line in
   `mods/added-apps.txt` (the file name build.sh gives, the release in `url=`
   and `source=`, and `sha256=`; a line still `TO-FILL-AFTER-BUILD` fails
   `tests/unit/test_dolphin.py` and stops the image build). For a new commit,
   check it first: it must have upstream `a8fc326a6` (custom drivers on
   Mali), the driver folder `files/GPUDrivers/Extracted`, and the
   `Config/GFX.ini` `[Settings] DriverLibName` and `Config/Dolphin.ini`
   `[Core] GFXBackend` settings that `mods/45-dolphin-malisx2.sh` writes.
   Then add `"<full commit>": "<version>"` to `DOLPHIN_MALI_DRIVERS` in
   `tests/unit/test_data_lint.py`, and change the version in Dolphin's
   Emulators table row (`| <version> (development build)...`) and in the
   sentence "The <version> build Thimsy ships has it" in this README. The
   lint fails for a Dolphin commit not listed there, and checks both README
   strings.

With a Dolphin clone at the pinned commit, `THIMSY_DOLPHIN_SRC=<clone>
tests/run.sh` also checks that the patch series applies to it.

The source tarball does not build again by itself yet: Dolphin takes its
version from git, and the tarball has no `.git`. It carries
`DOLPHIN_VERSION` (what git said) for the patch that will read it.

### Tests

```sh
tests/run.sh          # quick
tests/run.sh slow     # the slow ones (a PAC past 4 GiB, the mods that need the build cache,
                      # the heavy padmerge56 builds and parses, the per-event benchmark)
tests/run.sh all      # run this once before publishing a build that changes player slots
THIMSY_TEST_CACHE=work/cache tests/run.sh slow   # adds the mods that need downloads, from a copy of the cache

tests/run.sh image-android   # every test the Android image needs, none that is only the Linux image's
tests/run.sh image-linux     # every test the Linux image needs, none that is only the Android image's
tests/run.sh image-both      # every test, each once: a release of both
```

The last three are the whole of an image's tests: on Linux or in WSL, with the libraries of
`scripts/ci_host_libraries.sh`, or in the build's container (Building with Docker), which has them all. A library
that is missing fails them, and so does a test skipped for a reason that is not in `tests/skips.txt`: none passes
for one that ran. `THIMSY_TEST_JOBS=4 THIMSY_CXX_JOBS=4` runs four at a time where no
Android build shares the machine. On a slow disk, `THIMSY_TEST_TMP=/dev/shm/thimsy` keeps the
files Nano's unit programs write in memory. They run everything even when a part fails, and name what failed last. A test
is both images' unless `tests/images.txt` gives it to one: name a new test there only when the code it tests is
in one image alone. GitHub runs `image-both` on each pull request into `linux-next` and each push to it, in
jobs side by side; Actions, Host tests, Run workflow runs one image's (`gh workflow run host-tests.yml --ref
<branch> -f image=android`).

Every build starts with its image's (`tests/before_build.sh`), and one that fails stops it before it makes or
replaces anything: `scripts/build.sh` and `scripts/build_144.sh` with Android's, `linux/build.sh` with the Linux
image's, and `scripts/build_both.sh` once with both's:

```sh
scripts/build_both.sh thimsy_v8_2 thimsy_rk3566_hw   # the Linux targets, then Android (build_144.sh); on Linux or in WSL
```

On four processors Android's take about 20 minutes, and the Linux image's or both's 45 to 65 (measured on GitHub).
`out/.tests-passed` says on which files they passed, so a second build of the same files runs none again.
A build also accepts GitHub's pass: where the checkout has no uncommitted change and a push to `linux-next` with
exactly its files passed there, it says which run that was and tests nothing here but Android's few that GitHub
skips (they need root, `avbtool` or the vendor's files under `out/`). A branch's own run does not count, since it tests the merge: build after the merge, once `linux-next`'s
run has passed. `THIMSY_TESTS_HERE=1` runs them here anyway, on this machine's kernel.
Only `SKIP_TESTS=1` (Android's builds) leaves them out.

The tests use only Python's standard library (`python3 -I -m unittest discover
-s tests -t .` runs the quick ones). `tests/unit` covers the scripts in
`scripts/` and lints the data in `mods/`; `tests/e2e` runs the mods on fake
system trees as root in a user namespace (`unshare -Ur`, with `sudo` and
`setfattr` shimmed and no network), alone and all in the build's order, twice, to
check a second run changes nothing, packs a tree through ext4, a super image and
a PAC and reads it back, and runs first-boot `setup.sh` with the mods' steps in a chroot with fake
Android commands: GammaOS's script where its tree is (`~/gammaos-src/gammaos`, or
`AOSP=<tree>`), else a small stand-in of ours (`tests/fixtures/setup_nano.sh`),
which leaves out only the tests of GammaOS's own parts. `tests/fixtures` builds
the images they use. The ext4 tests need `mke2fs`, `debugfs`, `dumpe2fs` and
`e2fsck` (on `PATH` or in the AOSP host build); the mod and `setup.sh` tests
need user namespaces. Nano's host unit tests for the USB-C port and the
monitor's modes are built from the patch with `g++`
(`tests/unit/test_nano_units.py`, with a small stand-in for GoogleTest), and
the display arrangement's Java check from the patch with `javac`. The menu's
screen timeout (`tests/unit/test_screen_timeout.py`) builds its two host gtests
and its Java check the same way. Tests skip when what they need is missing; with
`THIMSY_NEED_USERNS=1` (as on GitHub) the mod and `setup.sh` tests fail instead,
with `THIMSY_NEED_JAVA=1` the Java checks do, and with `THIMSY_NEED_FONTS=1` the
text width checks (`tests/unit/test_text_fit.py`; `scripts/ci_fonts.sh`). In the
C++ suites `THIMSY_NEED_FFMPEG=1` does the same for the media tests (`media_test`,
`media_apps_ffmpeg_test`), which need FFmpeg 6.1 or later with its encoders, and
`THIMSY_NEED_SHARE_SERVERS=1` for the WebDAV and FTP requests' test, which starts
Apache and ProFTPD on 127.0.0.1 (`linux/src/thimsy-sharefs/tests/servers`).

Some tests read an AOSP tree: the NanoHotkeys engine fixture (it links
NanoJson), the daemon compile, the policy and Settings Java, Nano host programs
whose files the patch only changes, `git apply` of the patch on BASE. Without a
tree (`AOSP=<tree>` or `~/gammaos-src`) they skip, and `tests/run.sh` says so.
`THIMSY_TEST_AOSP=1 tests/run.sh` makes a small tree first from an AOSP git
repository (`/aosp/gammaos`, or `AOSP_GIT=<checkout of GammaOSNextDistribution-14>`):
BASE plus the patch, cut down to what the tests read, in seconds
(`python3 scripts/make_test_aosp_tree.py` makes it alone and prints its path;
`--check` only tests that the patch applies to BASE); those tests then run, which
adds minutes to quick. `THIMSY_REQUIRE_AOSP=1` (or `CI`) makes the tests whose
evidence needs a tree fail instead of skip, so a green run cannot rest on
grep-only evidence (`THIMSY_REQUIRE_AOSP=1` also makes the tree, and stops when it
cannot). The host test of YabaSanshiro 2's patches 0011
and 0012 on the real source needs it unpacked:
`THIMSY_YABA_SRC=<the yabasanshiro-1.20.55 folder> tests/run.sh`
(`tools/yabasanshiro2/build.sh` has the tarball's url and sha256). The padmerge56
branch also has `scripts/check_patch_preserves.py`, which checks that the
regenerated patch still carries what nano-144 added since the two parted.

### Boot time

- **Apps compiled after setup:** setup installs the apps without dexopt (it would
  add seconds per APK), and Android's background compile only runs when the
  console is idle and charging. `thimsy-dexopt.sh` runs once, a minute after the
  first boot after setup, at background priority: emulators and games are
  compiled in full (`speed`), every other installed app gets `verify`. It sets
  `persist.thimsy.dexopt_done` when every app compiled, and runs again at the
  next boot otherwise.
- No launch fade: a launch hands off to the game or app at once in every theme
  (the 0.26 s fade and the DSi tile-lift effect are removed).
- The startup sound is decoded while Android is still starting, then waits for
  AudioService, so the home and its sound come about 0.4 s sooner.
- AppStandbyController asks for the network score service, which the minimal
  boot doesn't start, only when it is published: asking for a missing service
  logged a WTF with a stack trace for every installed app as boot completed.
- The image's ART code is compiled for the userfaultfd garbage collector
  (`PRODUCT_ENABLE_UFFD_GC := true`), the one Android 14 uses on the RG Cube's
  kernel. Compiled for the other one, it was thrown away and compiled again on
  the device before the first boot could start, about 23 s of black screen.
- `phh-prop-handler.sh` restarts audioserver for the Bluetooth audio setting
  only when the audio setup actually changes. It re-applied the saved value at
  every boot and restarted audio just after it started; init holds a restart
  back 5 s, and system_server waited about 2 s for it.
- No boot intro: Nano's cold-boot animation, its photosensitivity notice and
  its jingle are removed in every theme, so the home, or the setup wizard on a
  new device, shows as soon as it is ready. The intro ran 13–17 s over a
  system that was ready sooner. Its sounds and images are no longer installed.
- **Boot screen:** from power-on the screen shows "Thimsy", the logo and
  "Loading..." on midnight blue (#1a1a2e, Nano's "Midnight" background
  colour). The bootloader shows it until Android can draw (the BootLogo
  partition's boot picture, `scripts/bootlogo.py`); Nano then draws the same
  picture with a line saying what the device is doing ("Starting Android",
  "Loading your theme", ...) and closes it as soon as the home can be drawn.
  Both are drawn by the same code (`bootscreen/NanoBootArt.cpp` in the Nano
  patch, and its host tool `nano-bootlogo` for the bootloader's picture), from
  the vector logo and Android's Roboto, at the screen's own size, so they look
  the same and stay sharp on any screen, 640x480 included. The charging
  pictures and the fastboot logo are Anbernic's.
- **Settings > Handheld settings** (full Android) shows the Thimsy logo as its icon, in place of
  GammaOS's cube "G". `tools/branding/make_vector_icon.py` draws it from the same vector logo:
  `python3 tools/branding/make_vector_icon.py installer/app/tool/thimsy.svg
  packages/apps/Settings/res/drawable/ic_gammaos_toolbox.xml` (the file keeps its old name).
- **Android's boot animation**, shown when the console boots into full
  Android, is the Thimsy logo fading in on the same midnight blue, in place
  of GammaOS's cube (`mods/58-bootanimation.sh`). It is drawn from the vector
  logo by `tools/bootanimation/make_bootanimation.py`:

  ```sh
  python3 tools/bootanimation/make_bootanimation.py \
      "$AOSP/frameworks/base/cmds/gammaos-nano/bootscreen/thimsy.svg" \
      mods/bootanimation/bootanimation.zip "$AOSP/vendor/lineage/bootanimation"
  ```

  The last argument also writes the animation into an AOSP tree
  (`bootanimation.tar` and `desc.txt`). Lineage's makefile does not rebuild
  the zip when they change, so delete
  `out/target/product/tdgsi_arm64_ab/obj/BOOTANIMATION/bootanimation.zip`
  first. The mod puts the animation in the image either way, since the patch
  can only carry text.
- **Bootloader wait:** the RG Cube's bootloader is unlocked (Thimsy needs
  that), so at every boot it waits about 10.5 s on the boot picture, checking
  the power button every 100 ms, before it starts Android. The bootloader is
  signed, so that can't be changed, and nothing of Thimsy's runs yet. Tapping
  power once pauses the wait and tapping it again ends it at once; one tap
  alone leaves it paused until the next. The boot picture itself shows only
  the Thimsy title and logo, and fastboot mode shows the same picture instead
  of Anbernic's logo.
- The boot screen redraws at full rate until the home has settled under it
  (then at 10 fps while it waits only for the startup sound). The ES-DE home's
  idle pacing (one redraw a second when nothing moves) applied to it too, so
  the 8 frames it waits for under the home took about 7 s.
- The ES-DE theme's pictures are decoded on four worker threads, at the size
  they are drawn, and only uploaded on the drawing thread. They were decoded
  there one batch per frame, at full size (1080x1080 for each system picture
  of Colorful (Simplified)).
- **Boot sound:** with the ES-DE theme and Startup Sound on (its own setting,
  on by default, apart from the navigation sounds, which are off), the first 2 s
  of Pixabay's "Computer Startup Sound Effect" (Pixabay Content License) play
  as the boot screen gives way to the home. `mods/57-boot-sound.sh` downloads
  it at build time, checks its SHA-256 and installs it; the repository does
  not carry it. Sound can only play once Android's audio is up, so the boot
  screen stays up until it is (a minute at most, if audio never starts) and
  the sound plays as it goes: the home shows about 3–5 s later than without
  it. A game cannot start any sooner either way, since boot only
  completes after audio is up.
- The kernel's random generator: the RG Cube's hardware generator does not feed
  it, so anything wanting random numbers early waited about 2 s for it, and the
  vendor's BoringSSL self tests held up init that long at every boot.
  `nano-seedrng` credits it at early-init with a seed the previous boot saved
  on `/metadata` (deleted as it is read, a fresh one saved once the device is
  up); on a device whose generator is ready it does nothing.
- The LED driver (`cust-leds.ko`) takes a second to start. It was loaded in the
  first stage, where nothing else can run; it now loads in a process of its
  own beside the vendor's module loader (`init.rc` in the Nano patch,
  `scripts/patch_vendor_boot.py`, `scripts/patch_vendor_dlkm.py`). A build
  without `SYSTEM_IMG` keeps the stock system, which lacks that, so the driver
  loads at the end of the module list instead.
- The RG Cube's board lists two touchscreen drivers, FocalTech and Goodix, on
  the same I2C bus and the same reset and interrupt pins (it ships with either
  panel). FocalTech loaded first and spent 1.3 s retrying a chip that is not
  there before it gave the pins up, and the Goodix touch, the controls and the
  charger waited behind it. Goodix now loads first: the fitted panel's driver
  takes the pins and the other one fails at once. They can't load at the same
  time, since both reset the same pin.
- The background module list started with the Wi-Fi/Bluetooth base, which
  pulls in the PCIe driver, and that waits a second for a link the RG Cube
  does not have (nothing is on its PCIe). The display and GPU drivers, the
  controls, touch and audio waited behind it; the radios and PCIe now load
  last.
- SurfaceFlinger, and Nano with it, waited about 1.7 s for the display
  composer, which started with the other vendor services: the early start
  list did not know the RG Cube's name for it, `vendor.hwcomposer-2-4`. On the
  RG Cube, the early start waits for the display and GPU drivers' device nodes
  first, and starts the power HAL with it: the composer waits for that before
  it answers, and the vendor starts it only once `/data` is up, about 2 s later.
- A restart or power-off waited 3 s for services that don't exit when asked:
  `wificond`, and the vendor's GNSS daemon (`gpsd`), which ignores the request.
  Both are now stopped outright. init's own messages during a restart also go
  to pmsg, which pstore keeps across it, so the shutdown can be timed from
  `/sys/fs/pstore` on the next boot (the kernel log does not survive it);
  `nano-seedrng` logs the time from the start of a restart to the next kernel
  starting.
- Nano sets up the USB mode (MTP and the rest) in the background once
  system_server's USB service is up, with a cable in. Before that its helper,
  a Java process, could only fail and retry while the system was starting.

### Charging

The vendor charger manager picks its charge current from the USB charger type
the port detects (BC1.2) alone, whatever USB PD has agreed with the source.
Behind a USB-C dock the Cube saw the dock's hub as a computer port and charged
at 0.5 A (about 0.2 A into the battery), and a 5 V 3 A USB PD charger counted
as an unknown charger, 1.05 A (about 0.95 A into the battery). The charging fix
(`scripts/sprd_cm.py`, `CHARGE_FIX=1`, Building above) changes two things:

- behind a USB PD hub or video adapter (one that says so over USB PD) a
  computer-port type charges at the unknown-charger 1.05 A;
- an unknown charger type with a USB PD contract of exactly 5 V 3 A (the most
  the Cube asks for) charges at the wall-charger 2.0 A.

Test 42 ships the module exactly as it ran on an RG Cube: with a 5 V 3 A PD
charger about 1.7 A went into the battery (about 6.6 W; an estimated 8.8 W at
the port, as the Cube can't measure its input current), and unplugging and
replugging that charger kept it; through a powered dock about 0.6-0.75 A
(about 0.6 A in the runs with test 42's display driver; an estimated 4.6 W
at the port at 0.75 A). Replugging the dock's charger is a known issue
(External monitors, below). Never more than 5 V. Known limits, accepted for
test 42:

- a hub or video adapter offering less than 1 A at 5 V is still asked for
  about 1 A;
- a 3 A charger that lowers its offer while plugged in (a multi-port charger
  when a second device is plugged in, a power bank) is still asked for about
  2 A until the Cube is unplugged;
- both also apply to charging while off, and nothing in Nano lowers them;
- recovery keeps the stock charger manager.

Please report a computer's USB port (it should still charge at 0.5 A), a
multi-port charger shared with another device, and a hub or adapter rated
below 1 A, with `cat /sys/class/power_supply/battery/current_now` and
`dmesg | grep -iE 'chg_lmt|target current|chgr type'` while charging.

#### Charge temperature steps

New in test 42, in the dtbo (`DOCK_FIX=1`, Building above): the battery
charges more slowly as it warms. Stock, it charged at the full rate up to
52 C, then dropped straight to 0.7 A. Now it steps down earlier, by the
battery's own temperature sensor:

- below 45 C: the full rate (2.0 A on a wall charger or a 5 V 3 A charger,
  1.5 A on a computer's charging port);
- 45 to 49 C: at most 1.5 A;
- 49 to 52 C: at most 1.0 A;
- 52 to 60 C: 0.7 A, and it stops at 4.1 V (as stock);
- 60 C and above: charging stops (as stock), and below 0 C it stops too.

On the way down it steps back up a little lower: to 1.0 A below 49 C, to
1.5 A below 46 C, and to the full rate below 42 C. A dock (an unknown
charger type) keeps its own 1.05 A up to 49 C and asks for 1.0 A from
49 C. The chip sets both as 0.99 A, so a dock charges the same up to
52 C. The cold side is stock: 0.7 A from 0 C until the battery reaches
18 C. The sensor is read every 15 s and a step takes two readings in a
row, so a step comes 15 to 30 s after the temperature. A computer's USB
2.0 port is not changed. `DOCK_FIX=0` keeps the stock steps. The Cube's
charger chip sets 1.5 A as 1.49 A, and 1.05 A and 1.0 A as 0.99 A.

Please report a warm charge on a 5 V 3 A charger: from 45 C the kernel log
should show `target current = 1500000`, from 49 C `1000000`, and from 52 C
`700000` with `4100000`. Check with
`dmesg | grep -iE 'jeita|target current'` (it shows `jeita_size:6`) and
`cat /sys/class/power_supply/battery/temp` (in tenths of a degree).

### External monitors

Plugging a monitor into the 1.2 vendor kernel crashed the console, and it kept
rebooting while the monitor stayed attached. On plug-in, the vendor composer
sets the largest mode the monitor lists. For a 3840x2160 mode the driver
reads the screen buffer's format, but that first commit has no buffer, so the
kernel panicked. 4K at 60 Hz also needs more than the two DisplayPort lanes the
Cube trains over USB-C. The driver also discarded the monitor's preferred mode
(it only ever preferred TV 1080p60), so a 1440p monitor that also accepts 4K got 4K.

The patched driver (`scripts/sprd_drm.py`):

- offers only modes up to the bandwidth of 4K at 30 Hz (a 297 MHz pixel
  clock): on the 1.2 base whatever the monitor lists up to that (1440p at
  60 Hz, 1080p at 120 Hz and everything below), on the 1.4.4 base only the
  mode table below, 4K at 30 Hz included; the one mode above it is 4K at
  60 Hz (594 MHz, 1.4.4 base), which it sends as YCbCr 4:2:0 (below) at half
  the link load of RGB;
- offers only modes the DisplayPort link it trained can carry. Two lanes at
  HBR2, what the Cube's hubs and dongles have trained so far, carry all of
  the above; a hub or adapter that trains only HBR carries up to about
  180 MHz (1080p at 60 Hz, not 1440p). Before, such a mode was set anyway
  and gave no picture;
- offers 3840x2160 only on the 1.4.4 base, and only as TV 4K at 30 Hz and
  TV 4K at 60 Hz in 4:2:0, each when the monitor lists it (4K60 also only
  when the monitor takes 4:2:0 for it); nothing else 3840 or more wide, and
  nothing that wide on the 1.2 base. At 3840x2160 the display controller
  runs in its bypass mode, two pixels per clock, as it does for 1440p (before
  test 42 that mode had a history of crashes, and the 1.4.4 test 41 started a
  monitor without TV 1080p60 in it); TVs also list the cinema size 4096x2160,
  which is squashed on a 16:9 screen and never offered;
- keeps TV 1080p60 the only preferred mode, as the vendor driver does, so the
  composer sets 1080p at 60 Hz as soon as a monitor connects. The vendor
  composer lists only the modes the driver marks preferred or user-defined.
  On the 1.4.4 base every mode that passes is user-defined, so Android sees
  them all and Thimsy picks one (Output Resolution, below). On the 1.2 base
  only the monitor's own preferred mode becomes user-defined instead of being
  dropped (the list is then the monitor's own mode, 1080p60 and 640x480): the
  stock framework would switch between more modes on its own, and every
  switch blanks the monitor;
- on the 1.4.4 base, offers a fixed table of modes, whatever timings the
  monitor lists, each only when the monitor lists something like it: TV
  720p60 (always), TV 1080p60 (when it lists 1080p or more at any rate, or
  has no EDID), TV 1080p120, one 2560x1440 at about 60 Hz, TV 4K at 30 Hz
  and TV 4K at 60 Hz as YCbCr 4:2:0. Every table timing runs the pixel clock
  at the one rate that has given a picture (a 2560x1440 from the EDID may
  not, below), and a monitor's
  own timings (its reduced-blanking 1080p at 138.5 MHz, say) are dropped.
  The 2560x1440 (EDID1440, the build 44 test): when the monitor lists a
  2560x1440 at 59 to 61 Hz that the Cube can drive (at most 297 MHz), that
  timing is the one 2560x1440 mode, so the monitor gets the timing it asked
  for; else the table's own 2560x1440 at 59.93 Hz (297 MHz), as before. The
  KTC H27S17 showed a picture at the table's timing and a Dell AW3423DW
  didn't; both list 2560x1440 at 59.95 Hz (241.5 MHz), whose pixel PLL
  rate has never given a picture on a Cube (display_modes_plan.md section
  10).
  `EDID_1440=0` at build time keeps the table's timing. So a monitor that
  lists 1080p or more starts at TV 1080p60, the mode Auto holds it at, and
  nothing changes its mode while it connects. This replaces test 41's start
  at the monitor's own 1080p at 60 Hz, which on real monitors picked rates
  the pixel PLL can't make;
- on the 1.4.4 base, sets the display clock, size and timing again on every
  mode change. The vendor driver set them only for the mode a monitor
  connected in, so after a switch (Auto's 1080p, a mode chosen in Output
  Resolution) the monitor had no signal, went to sleep and dropped the
  connection, and the composer connected it again, about every 35 s;
- on the 1.4.4 base, scans 2560x1440 out of the one layer the display
  controller's bypass mode shows, and sets the DisplayPort controller to two
  pixels per clock in bypass, so 1440p at 60 Hz shows a correct, stable
  picture (test 42 MOD-Q; before, it gave a locked signal and a black
  screen);
- ignores DisplayPort's interrupt while DisplayPort is off, in the handler
  and in its thread (which then reports the monitor unplugged without
  touching the controller), and masks its Type-C interrupt before it turns
  off. After an unplug the driver reached the switched-off controller and the
  kernel panicked: in the handler when the USB 3 port's shutdown raised that
  interrupt, and in the thread when a dock was unplugged with the Cube's
  screen asleep;
- masks DisplayPort's interrupt while its picture is off with the monitor
  still attached (a sleep, with the composer's SLEEP below) and unmasks it at
  wake, once the picture is back (fix E); an unplug or plug meanwhile is
  taken then. Before, such a sleep made the interrupt fire endlessly (`irq
  76: nobody cared`), and hot-plug was dead until a reboot;
- waits for DisplayPort's interrupt thread before it turns DisplayPort off
  at an unplug (fix F, build 43). A dock pulled about a second after it was
  plugged in, while the thread was still setting up the link, switched the
  controller off under it, and the kernel panicked;
- powers DisplayPort up when a dock's first hot-plug signal also carries an
  interrupt (IRQ_HPD). It took only a plain hot-plug signal before, so a
  dongle or dock that sent the two together never showed a picture;
- treats a missing buffer as RGB instead of crashing.

The build ships test 42's driver, MOD-Y1-E (`6eefac58...`), with fix F
(`47ad1bd2...`) and, for the build 44 test, EDID1440 (`a26a8f82...`; the
build switch `EDID_1440=0` leaves it out). On an RG Cube the same driver without fix E (MOD-Y1) showed
4K at 60 Hz 4:2:0 with correct colours (T3, below), and with fix E a sleep
and wake with a monitor attached at 1080p60 (eleven times), an unplug and a
replug while asleep all came back right, with no interrupt storm. 4K at 30
Hz, 4K at 60 Hz, 1080p at 120 Hz and 1440p haven't been run again with fix
E yet. Fix F hasn't run on an RG Cube yet (TODO.md, Build 43 owner bug
fixes); `IRQ_LOCK = False` and `DP_GONE = False` in `scripts/sprd_drm.py`,
with `EDID_1440=0`, build MOD-Y1-E again. EDID1440's 2560x1440 was not stable on the owner's RG Cube
with the KTC H27S17 (2026-12-16; TODO.md, 1440p timing).
Build 53 adds fix G to every copy (`3576c5d6...` and recovery's `2af6bc5d...`;
OWNER_DECISIONS_45.md dock53-3): a dock pulled while the screens sleep left the
driver's state "connected" (no interrupt could tell it), so the platform kept
the monitor and its sound, and a game that started sound later crashed the
kernel. Now that unplug is reported as an awake one is, and DisplayPort audio
refuses while the controller is unpowered. Not run on an RG Cube yet.
Recovery gets its own copy without the extra modes (`ffa6102f...` before fix
G: the interrupt guard, the hot-plug fix, fix E and fix F). It replaces test 41's
recovery copy (`4c2b7eb7...`, before the guard and fix E) and hasn't run on
an RG Cube yet.

**The vendor composer.** The composer fix (`scripts/sprd_hwc.py`,
`COMPOSER_FIX=1`, Building above) patches the vendor's composer,
`/vendor/lib64/hw/hwcomposer.unisoc.so`, which the composer service
(`vendor.hwcomposer-2-4`) loads:

- **SLEEP:** Android's sleep now turns a monitor off and its wake turns it
  back on. The vendor composer took the external display's power mode and
  did nothing, so a docked Cube went to sleep with the monitor still lit.
- **CT4K:** at a mode exactly 3840 wide the vendor composer keeps only
  layers 3840 wide, and it judged the screen SurfaceFlinger composes (the
  client target) by a crop it never gets, so it dropped it and every frame
  failed. That screen is now kept when it is 3840 wide; every other layer
  is judged as before. The 4K at 60 Hz 4:2:0 output needs it.

Both ran on an RG Cube in test 42, the build ships exactly those bytes:
SLEEP and CT4K together turned a TV off at sleep and on again at wake, and
CT4K alone showed 4K at 60 Hz 4:2:0 with correct colours (T3). With SLEEP,
a sleep with a monitor attached first made the DisplayPort interrupt fire
endlessly (`irq 76: nobody cared`); the driver's fix E (above) stops that. `COMPOSER_FIX=ct4k` builds the T3 composer, without SLEEP.

`vendor_a` changes in two 4 KiB blocks (one with `ct4k`), nothing else in
it. Verified boot doesn't stop that: `vbmeta_vendor` lists a dm-verity
hash tree for vendor, but the Cube's first-stage `fstab` (in `vendor_boot`)
mounts every partition in `super` without `avb=`, so none of them is
verified at boot (this build already replaces `system`, `vendor_dlkm` and
`odm` the same way), and the stock `vendor_a` doesn't match that hash tree
either (it describes a 681 MB image; the filesystem is 983 MB and fills the
partition). The bootloader checks only `boot`, `vendor_boot` and `dtbo`
and the vbmeta signatures, none of which this touches. SELinux is
unchanged: the file keeps its `vendor_file` label.

To check it on a Cube, from `adb shell` as root:
`sha256sum /vendor/lib64/hw/hwcomposer.unisoc.so` (`86ea7072...` for the
default, `dce32571...` for `ct4k`, `f3e18910...` stock), `ls -Z` on it
(`u:object_r:vendor_file:s0`), and `cat /proc/$(pidof
android.hardware.graphics.composer@2.4-service)/maps | grep hwcomposer`,
which should name that path. With SLEEP, a docked sleep should turn the
monitor off and a wake turn it on, `grep dw_dptx /proc/interrupts` should
not keep climbing while the Cube sleeps, and `dmesg | grep -i 'nobody
cared'` should print nothing.

Each screen is independent and draws at its own resolution and refresh rate;
nothing is mirrored or scaled. In Docked mode, the default (Settings > Display
Settings > External Display), only one screen is on at a time: with a monitor
plugged in, the monitor is Android's main display and drives everything (apps,
games, Nano, the keyboard) and the Cube's screen is switched off; unplugged, the
Cube's screen is the main display again and turns back on. A monitor connected
at boot is meant to be the screen from the start. Booting with one attached
made the system restart over and over in test 42 (fixed in build 43, not yet
tried on a Cube; see known issues, below). Nothing is chosen or saved, so a monitor
unplugged without warning (or a flat battery) can't leave the Cube's screen at
the monitor's size, as the old External as Primary mode could. A build before
this one that left the screen resized is put right at the next boot without a
monitor. The monitor keeps rotation 0 whatever apps ask for, and the touchscreen
does nothing while it is the screen. Nothing above the display assumes 1080p:
Nano and the system size everything from the monitor's mode, and Android's
density is 213 dpi at 1080 lines, scaled by the mode's shorter side.

**Output Resolution** (External Display, and the Quick Menu's Display copy)
shows while a monitor is connected. It is one list, each entry a resolution
at one refresh rate, with no separate refresh rate setting: Auto, then those
of **4K60 (4:2:0)**, **4K30**, **2560 x 1440**, **1080p 120Hz**,
**1920 x 1080** and **1280 x 720** that the monitor and the driver offer, in
that order (2560 x 1440, 1920 x 1080 and 1280 x 720 at 60 Hz; a rate within
1 Hz counts, so 59.94 Hz is 60). The driver offers only one 2560 x 1440: the
monitor's own timing when its EDID lists one the Cube can drive (59.95 Hz on
the KTC H27S17 and the Dell AW3423DW), else the driver's 59.93 Hz; Android
sees both as 60 Hz, so Auto and a kept choice are the same either way. Each
mode is listed once: Auto's row names what Auto runs, and that entry is not
listed again, so a 1440p monitor shows "Auto (2560 x 1440)" and no other
2560 x 1440 row. In Dual Screen 4K30 isn't listed (below). Auto, the default, runs the
monitor at its own resolution: the size of the first detailed timing in its
EDID (read from `/sys/class/drm/card0-DP-1/edid` when it connects, and used
only when the EDID's maker and product code are the monitor's; the RG Cube's
composer never reports those, so there, since build 53, the EDID is used when
the size Auto would pick from it is one the monitor offers, else ignored), at the rate
nearest 60 Hz that the Cube offers at that size, 50 Hz or more. Auto's row
names what Auto picks. When Auto does not run the monitor's own size (a 4K
TV, below), the entry at that size says "(native)". A kept mode that is
Auto's shows as Auto; choosing Auto there forgets it and keeps the picture. A native
4K monitor or TV (3840 or 4096 x 2160) gets 1920 x 1080 at 60 Hz instead: it
scales evenly into 4K and games keep their speed; 4K60 (4:2:0) and 4K30 stay
in the list. A panel wider than 16:9 counts as 16:9 at its own height:
3440 x 1440 and 5120 x 1440 run at 2560 x 1440, 2560 x 1080 at 1920 x 1080,
and 5120 x 2160 (4K once cropped) at 1920 x 1080. Most ultrawides then show
black bars at the sides, or stretch the picture, as their own aspect setting
says. When the Cube has no mode at that size (a 1366 x 768 or 1920 x 1200
panel) or the EDID can't be read, Auto runs the
monitor at the mode nearest 1080p at 60 Hz, in this order: 1080p at 60 Hz
(the rate nearest 60 within 5 Hz), else 1080p at 50 Hz, else 1080p at
120 Hz, else 1080p at another rate of 50 Hz or more (75 Hz, say), else the
next lower resolution at 60 Hz (720p), else the next higher at 60 or 50 Hz,
nearest first (1440p at 60, 1440p at 50, then 4K60), else any other mode at
50 Hz or more (lower resolutions before higher), and only then a mode under
50 Hz: 1080p, then lower, then higher, so 4K30 comes last. Auto applies at a
monitor's first connect and whenever its kept mode is no longer offered; a
kept mode the monitor still offers wins. A mode kept with the Refresh Rate
setting of earlier builds is kept like any other: 1080p at 120 Hz shows as
1080p 120Hz, and a kept mode that is none of the entries (1080p at 50 Hz,
say) still runs, shows as "1920 x 1080 at 50 Hz" and is listed in its place
(the cursor starts on it, so pressing X there changes nothing) until another
is chosen. Keep This Resolution? names modes the same way. On the 1.4.4 base the patched driver offers 720p at 60 Hz always,
1080p at 60 Hz whenever the monitor lists 1080p or more at any rate, and
1080p at 120 Hz, 1440p and the 4K modes only when the monitor lists them
(`scripts/sprd_drm.py`), so on an RG Cube Auto's fallback is 1080p at 60 Hz for any
monitor or TV that lists 1080p or more, and 720p for one that doesn't.
A new choice shows at once and
**Keep This Resolution?** counts down from about 15 s (what is left of the
system's 15 s once the monitor has switched, less a second, so it closes just
before the system reverts), with the cursor on Revert; for its first moment
it takes no answer, so the press that chose the mode
can't keep it. B, closing it and the countdown all go back to the mode
before. The system reverts by itself too (after 15 s, or at once when the
monitor isn't at the new mode within 3 s), so a monitor that shows nothing
comes back without the Cube's screen, even if Nano stops. Android holds the
mode, so neither an app nor a game's frame rate can switch the monitor to
another one.
- **Modes wider than 1920** (2560 x 1440, 4K30 and 4K60 (4:2:0)) run the
  Cube's second display controller in bypass, where it shows one layer only.
  So on such a monitor the GPU draws every window into one picture, in
  Mirror, Docked and Dual Screen, for every app, from the frame the mode
  starts. In test 42 a game with a second layer (hakuX's game over its own
  window) hung the Cube at 1440p until it rebooted. 1920 x 1080 and lower
  keep the display controller's own composition.
- **Kept modes** are remembered per monitor model (the maker, product, year
  and name it reports, or, on the RG Cube, whose composer reports none, the
  same four read from its EDID since build 53; two monitors of the same model
  share one), and come
  back at the next connect unless the link no longer carries them (another
  hub, say), when that connection uses Auto. A monitor that reports none of
  that and has no usable EDID keeps its mode until it is unplugged. If the system crashes or hangs
  before a kept mode set at connect has been on for 20 s, the next start uses
  Auto and forgets that mode, so a mode that crashes the Cube doesn't come
  back at every docked boot. Unplugging the monitor in that time keeps the
  mode, and so does a normal restart or power off (from Android, Nano or adb).
  A crash of the audio service (test 42's crash at a docked boot) doesn't
  count either: the Cube logs it and keeps the mode. Another crash of the
  system outside the display code is let off twice in a row; a third in a
  row drops the mode as above.
  Holding the power button to switch it off in that time drops the mode at
  once, as a hang does, unless the system had just crashed outside the
  display code: then that crash's rule applies.
  The same holds for Auto at a monitor's own resolution: if the system
  crashes before that mode has been on for 20 s, that monitor's Auto uses
  the mode nearest 1080p at 60 Hz from then on (Forget Monitor Resolutions
  keeps this; choose its own resolution by hand to have it again).
- **Forget Monitor Resolutions** puts every monitor back at Auto. For a
  monitor that shows no picture at its kept mode: unplug it, choose this on
  the Cube's screen, and plug it in again.
- **Over a running game** the rows are dimmed and say "Close the game to
  change the resolution": a new size can restart an emulator, and any change
  blanks the monitor for a second or more.
- **In Dual Screen** the monitor paces both screens, so modes below 50 Hz are
  not offered there, and a kept one is not used (Auto instead; it still
  applies in Docked and Mirror). With the Cube's screen as main screen the
  Cube's screen paces instead.
- **Not offered:** anything 3840 or more wide but TV 4K at 30 Hz and 4K at
  60 Hz 4:2:0 (the driver drops it: cinema 4096x2160, say); nothing smaller
  than 640x480.
- In test 42 every mode the driver offers showed a picture on an RG Cube
  with the driver before fix E: on a 1440p monitor 720p, 1080p at 60 and
  120 Hz and 1440p at 60 Hz, with Auto, Dual Screen and Mirror (B7), and on
  a 4K TV through an HDMI-only adapter 4K at 30 Hz (K1) and 4K at 60 Hz
  4:2:0 (T3). With fix E (the shipped driver) only 1080p at 60 Hz has run so
  far. A mode that shows nothing reverts as above. Higher modes take more
  power and heat, and a rate above 60 Hz may make some emulators run fast or
  judder.
- **Booting with a monitor attached** made the system restart over and over
  in test 42 (system_server, an AudioService crash) on 1.4.4 builds. Build 43
  fixes that crash, but the fix hasn't been tried on a Cube yet. If a docked
  boot still restarts over and over, unplug the monitor at the monitor end
  before booting or rebooting, and plug it in once the home screen is up.
- **Known issues (test 42):** at 4K 30 Hz, pop-ups, the on-screen keyboard and some game overlays may not
  show (Nano's own menus and the Keep dialog do); 4K at 60 Hz doesn't have
  this problem.
- `cmd display gammaos-monitor-mode list|try W H HZ|keep|revert|auto|forget`
  (as root or from `adb shell`) does the same from a shell; `list` shows the
  mode held and why, and the modes offered.

**4K at 60 Hz** (1.4.4 base) runs as YCbCr 4:2:0: full-colour RGB 4K60
needs more than the two DisplayPort lanes the Cube trains over USB-C, and
its display controller has no RGB-to-YUV converter. At a 3840x2160 monitor
mode of 48 Hz or more, SurfaceFlinger composes every layer (the UI, the
game, the keyboard, the Keep dialog) into one NV12 frame on the GPU, BT.709
limited range, and hands the composer that frame as its client target
(`ThimsyYuv420` in CompositionEngine and `gammaYuv420Mode` in
`SurfaceFlinger.cpp`, from the patch); the DisplayPort driver sends it as
4:2:0. Two build.prop defaults turn it on (`mods/52-monitor-4k.sh`):
`ro.gammaos.display.uhd` lists a monitor's 3840-wide modes in Output
Resolution, and `ro.gammaos.display.y420` enables the NV12 frame. Nothing
changes for a monitor or TV without 3840x2160, or while the driver offers no
such mode: every other mode, the Cube's own screen, and a converter that
can't start keep the ordinary RGB composition, and a 4K mode that shows
nothing reverts as above. It needs the driver's 3840x2160 modes
(`scripts/sprd_drm.py`, UHD and Y420) and a composer that passes a 3840-wide
client target (`scripts/sprd_hwc.py`, CT4K), so the build sets the two
properties only when the driver it patches has Y420 and `COMPOSER_FIX` is not
`0` (`THIMSY_MONITOR_4K` in `scripts/build.sh`). The driver the build ships
has both (MOD-Y1-E), so a 1.4.4 build with the default `COMPOSER_FIX=1` turns
4K on. On an RG Cube (test 42, T3, a
Hisense TV through an HDMI-only adapter) Nano, the Quick Menu and RetroArch
ran smoothly at 3840x2160 60 Hz with correct colours; a long session and
switching to and from 4K60 in the menu weren't tried yet.
`persist.gammaos.y420.present=off` turns the NV12 frame off, for diagnosis
only (4K60 then shows no correct picture), `persist.gammaos.y420.fastpath=false`
always composes rather than converting a lone full-screen layer straight to
NV12, and `dumpsys SurfaceFlinger` shows `thimsyYuv420=ClientTarget` for the
monitor while it is on.

**Audio Output** (External Display) is for a monitor without speakers:
Monitor, the default, plays the sound on the monitor or TV as before; Built-in
Speakers keeps it on the Cube (its speakers, or headphones or Bluetooth when
connected). It is kept (`persist.gammaos.display.audio`), so it holds through
reboots and every later connect, and a change while a monitor is connected
moves the sound within a second. The system never registers the monitor's
audio device while it is Built-in Speakers (`monitor_audio_option.md`).

On the 1.2 base (a build without `SYSTEM_IMG`) a monitor comes up at 1080p
at 60 Hz as before, and there is no Output Resolution or Audio Output: Android's own
framework has only the up to three modes the composer lists. Of all this,
only the driver's changes above apply there (the link check, the width limit,
the interrupt guard, the hot-plug fix, fixes E, F and G, the plain module
`2af6bc5d...`, which hasn't run on an RG Cube with the 1.2 system). The
composer fix (SLEEP; CT4K has no effect there) and the charging fix are left
out by default; `COMPOSER_FIX=1` or `CHARGE_FIX=1` puts them in, a
combination never run on an RG Cube.

In Dual Screen mode both screens stay on. With the monitor as main screen
(the default), games run on the monitor and Nano's menus show on the Cube's
screen. Main Screen (below) changes that. The controller never has focus on
the second screen, whichever it is: buttons, sticks and keyboards go to the
main screen only, and the second screen is for touch.
Unplugging the dock while the device sleeps is the same as unplugging it awake: Nano works the screens
out from the displays that are there when it wakes, ignores a monitor that is gone but still listed,
and is a single screen again, with its menus and the controller on the Cube's screen, until the dock
is back.
- **Where apps open:** on the monitor, or on the Cube's screen while a game
  runs on the monitor. An app's options in Applications offer **Open on
  Monitor** and **Open on Built-in Screen**, and Nano remembers the choice for
  that app (Search opens it there too).
- **Moving an app to the other screen:** Quick Menu > **Move to Other
  Screen** moves the app in front on the main screen to the other screen, and
  Quick Menu > Second Screen App > **Move to Main Screen** moves the other
  screen's app to the main screen. Android moves the app as it is: it keeps
  running, with its page, its place and its sign-ins. The new screen's size
  is a change like a rotation: an app that doesn't handle it is recreated
  with its saved state, as after a rotation.
  If the screen it goes to has an app, the two swap. The app on the main
  screen gets the controller; the app on the other screen is for touch. It
  works with either screen as main screen. Games stay on the main screen:
  over a game both rows say "Games stay on the main screen" (Main Screen,
  below, moves a game with its screen). A game on the Cube's screen can
  still come to the main screen. There is no button chord for it (Anbernic
  + left is the Disc Swap Button). If Android refuses a move, Nano says why:
  "Games stay on the main screen", "Nothing to move", "This app can't change
  screens", "Close the game's second screen first" (an emulator's second
  screen is there), or "Wait a moment, then try again" (the screens are
  being arranged, or Keep This Main Screen? or Keep This Resolution? is
  open).
  The first app you open after a restart (from the home Nano starts at
  boot) can't be moved as it is: with the other screen free it starts again
  there, and with an app on the other screen Nano says "Close the other
  screen's app first". From that boot home itself (rather than the menu over
  an app), Move to Main Screen still starts the app again on the main
  screen, as before.
- **Who gets the controller:** the main screen (the monitor by default). The
  game on the main screen holds the controller for as long as it runs:
  nothing done on the other screen takes it, not even for a moment. A touch
  there, an app opening or closing there, or a popup there only changes that
  screen's own focus; the controller's buttons and sticks (Back included) go
  to the main screen's game whichever screen you touched last. Only a new
  app on the main screen, a change of the main screen (Main Screen, below)
  moves it. There is no setting that gives the controller to the other
  screen. Outside Dual Screen (the Cube's screen
  alone, Mirror, Docked) Android's own rules apply, unchanged. The
  other screen is for touch: its app has its own focus and its keyboard shows
  there, so you can use a browser there while the game keeps every button
  press. The Quick Menu and Applications are touch-only on the second screen
  while a game runs on the main screen: the game keeps running and keeps the
  controller (it isn't paused or frozen), and Nano doesn't read the buttons
  for the menu. The Anbernic button still opens the Quick Menu (Anbernic +
  Start opens Applications); a tap on the menu reaches only the menu, not the
  app under it. Close the game from the menu, or hold Back 3 s, to get Nano's
  own controller menus back. Plugging a monitor in never opens the Quick Menu
  by itself. An app on the Cube's screen can't pull the game over to it, and
  an app started in the background with no screen of its own opens on the
  Cube's screen, not over the game. A text
  field in an app on the second screen (the browser's address bar) opens
  Android's own touch keyboard there, not Nano's keyboard. That app is for
  touch only: to use it with the controller, move it to the main screen
  (Quick Menu > Second Screen App > Move to Main Screen; the two apps swap;
  for the home or an app on the main screen, not a game). A USB or Bluetooth keyboard counts as the controller for
  now: its keys go to the main screen's game too, so type into the other
  screen's app with the on-screen keyboard. A button pressed while the main
  screen's game is starting waits for it, and touches on the other screen
  wait behind that press (at most about 5 seconds). Anbernic + the **Switch Screen Button** (Hotkeys, the top
  button by default) is kept for Swap Screens: for now the main screen only
  glows at its edges, and Nano's menus say "Swap Screens comes later". Main
  Screen (below) swaps the screens from the menu.
- **Keyboard:** one screen at a time has the keyboard. It is the screen you
  last touched (or clicked with a mouse), the screen where an app last came
  to the front. Tap a text
  field in the Cube's app and the keyboard opens there, while the game on
  the monitor keeps the controller. A game or app that comes to the front on
  the other screen takes the keyboard; tap the field again to get it back.
  (In test 43 the apps on both screens took the keyboard from each other
  without end. Both slowed down, the game's input came up to a minute late,
  and the Cube's app froze.)
- **Main Screen** (Settings > Display Settings > External Display, and the
  Quick Menu's copy; shown only in Dual Screen with a monitor in): **Monitor**
  (the default) or **Built-in Screen**. The main screen is Android's display 0:
  games, Nano's home and the controller are there. Built-in Screen swaps the
  screens: the game moves to the Cube's screen without restarting, and the
  app on the Cube's screen moves to the monitor. It runs as a trial: Keep This
  Main Screen? shows on the Cube's screen, and after 15 s the monitor is the
  main screen again unless you choose Keep. Monitor swaps back at once.
  A game that is running is held still (suspended, as under a menu) from the
  moment the swap is asked for until the screens have settled (about 3 s after
  the swap), then it runs again through the Keep This Main Screen? countdown.
  It is held still again just before the screens swap back under it (about a
  second and a half before the countdown ends, or as soon as you choose Revert or press
  B) and for about 6 s after, but not after Keep, so it never sees its screen
  change while it is drawing (PPSSPP crashed doing that). If the swap is
  refused the game runs again at once. The second screen's backdrop follows the screen it
  is on: after a swap it fills the monitor, not a square corner of it.
  - With the Cube's screen main, Nano works there as on a handheld, with
    touch. The monitor is the second screen: it shows only the app moved
    there (black with none), has no touch and no mouse pointer, and Nano
    draws nothing on it. Its app is for touch only (the controller never
    goes there), and Quick Menu > Second Screen App (Back, Close, Move to
    Main Screen) works for it. Apps open on the Cube's screen then; Open on
    Monitor and Open on Built-in Screen apply while the monitor is main.
  - With the Cube's screen main, the roles are the same as with the monitor
    main, with the screens exchanged: the game, Nano's home and the controller
    are on the Cube's screen (with its touch), and the monitor is the second
    screen. The monitor has no touchscreen, so it is operated only by a
    mouse. Nano shows its backdrop (the wave or your wallpaper) on it while
    nothing else is there, also after a game closes. With a mouse connected,
    the Quick Menu, Applications and the power-hold menu over a game go to
    the monitor, touch-only, and the game is not paused (it keeps the
    controller). With no mouse they stay on the Cube's screen and pause the
    game, exactly as on a single screen, and the controller drives them (it
    never has focus on the monitor).
    Pop-ups, the home's menus and settings stay on the Cube's screen. Apps
    and Android Settings open on the monitor only when you chose Open on
    Monitor for them, mouse or not: Android's own mouse pointer stays on the
    Cube's screen, so nothing could operate an app on the monitor (only
    Nano's menus, which draw their own cursor, follow the mouse there).
    Quick Menu > Second Screen App (Back, Close, Move to Main Screen) works
    for it. Open on Monitor and Open on Built-in Screen
    mean what they say with either screen main. With a mouse on the monitor,
    the pointer is Nano's cursor there while a menu is up; Android's own
    pointer for apps on the monitor is not proven.
  - A swap is refused while a game Nano started would restart on the new
    screen (an app in Android Games whose manifest doesn't say it is a
    game), while an emulator shows its second screen (Azahar, WatermelonDS), during Keep This Resolution?, and for 3 s
    after a swap, a plug-in or a switch to Dual Screen.
    Output Resolution is refused until the monitor is main again.
  - The choice is kept across reboots and plug-ins: with Built-in Screen
    kept, a monitor plugged in becomes the second screen, nothing moves, and
    Nano says "The built-in screen is the main screen". Leaving Dual Screen
    or unplugging puts the game on display 0 as before (on the monitor in
    Docked); the app on the monitor closes.
- **No Controller Focus** (removed 2026-12-10): the controller (pads, the
  built-in controls, keyboards) never goes to the second screen, whichever
  screen that is, and nothing is "focused" there for it. An old Controller
  Focus setting is cleared the first time Nano starts, and does nothing
  before that. Nano's own menus follow the same rule: over a game on the main
  screen the Quick Menu and Applications are touch-only on the second
  screen (above); with nothing running on the main screen (the home), and for
  the controller view, they show on the main screen, where the buttons work.
  The one exception is the dock notice (the dock needs its own charger), which
  still shows on the Cube's screen and also closes with Cross or Circle.
- **Keys:** the Anbernic button always opens the menu over the game, and Back
  goes to the game, never to the second screen's app. Quick Menu > Second Screen App > Back goes back in the
  Cube's app; Close closes it.
- **Switching over a game:** a switch to Dual Screen (from Docked, Mirror or
  the Cube's screen alone) and a monitor plugged in during Dual Screen no
  longer close the game. From Docked it keeps running on the monitor with its
  controller. A game that moves to the other screen gets that screen's size;
  one that can't change size starts again, as before. A switch made from the
  Quick Menu leaves Nano's menus on the Cube's screen; a monitor plugged in
  during a game no longer opens the Quick Menu by itself (review 49), so the
  Cube's screen can stay dark until you press the Anbernic button. It takes about 0.7 s to come on, and the monitor's picture
  holds for that time. Switching back to Docked holds it for about 0.4 s. If
  a game closes while the Quick Menu is open, Back stays on Nano's home
  instead of showing the game's last frame. At 120 Hz the monitor still
  paces both screens; whether 120 Hz or 60 Hz is smoother in Dual Screen is
  not known yet (TODO.md, Dual Screen switch over a game, step 10).
- **A monitor with nothing on it** turns black after 2 s. Before, it kept its
  last frame: with the Cube's screen main and no app on the monitor, or when
  a game closed while Nano's menu was on the Cube's screen. A game's start
  still keeps the last frame for its first second.
- **A monitor that shows nothing at all** (the composer refuses its frames,
  or its frames never reach the screen) is switched off and on, as a sleep
  and a wake do. This happens at most twice, 10 s apart, and
  not in the first seconds after a mode change, a plug-in or a power-on.
  Test 43 once left the monitor black after Dual Screen to Docked until the
  dock was plugged in again. The log says "GammaOS: monitor ... shows
  nothing".
- **Unplugging:** with the monitor as main screen, the monitor's game or app
  comes back to the Cube's screen with the controller. An app on the Cube's
  screen closes, so it doesn't land over the game. With the Cube's screen
  main, nothing moves and the monitor's app closes (Main Screen above).

Over USB-C, whichever side supplies power is the USB host, and only the host
can start DisplayPort. A monitor's port is dual role like the Cube's: the first
plug after a boot the Cube supplied power and the picture came up, but plugged
in again the monitor supplied power, never negotiated (USB PD), and stayed dark
until a reboot. When the Cube takes power from something that did not
negotiate, Nano now makes the port source-only for a moment (`port_type` of
the port under `/sys/class/typec` that negotiates USB PD, found by what it
can do, since its number changes with the dock fix below; `NanoTypec.cpp`).
A monitor then takes power, shows its DisplayPort alternate mode and keeps
the Cube as the source; anything else that took power is given the source
role back, and a charger or computer port that cannot take power gets the
port back in dual role after 5 seconds. Once per plug-in, never with a
computer connected over USB or below 10% battery. A dock is left alone: one
that powers the Cube and negotiated, or made the Cube the USB host, has
already set the roles its hub and DisplayPort need, and one that comes back
as a powered host during a try gets the port back in dual role at once. An
init service (`nano-typec-guard.sh`) puts the port back in dual role if Nano
stops during a try, so the Cube always charges. Nano never touches the USB
controller's own mode in debugfs: reading it while the controller sleeps
crashes the kernel.

**USB-C docks.** A dock or hub with a charger, HDMI and USB ports gave the
Cube only one of the three at a time, depending on the order things were
plugged in. With its charger plugged in first, the dock powers the Cube and
asks it to be the USB host by swapping data roles; the stock board settings
refused the swap (they don't give the port both data roles), and with the
swap allowed, the USB controller never followed it, so the hub's USB stayed
dead and DisplayPort failed to start. Unisoc's drivers have a mode for
exactly this ("PD hub", `use_pdhub_c2c`), which the RG Cube's board settings
leave off.
The dock fix (`DOCK_FIX=1`, Building above) changes the board overlay in
dtbo:

- the port takes either USB role, so the Cube accepts the dock's request to
  be the host while it takes power;
- the USB3 controller's VBUS extcon is the Type-C port's (`pmic_typec`)
  instead of the GPIO one (fix A, test 42 DK1), so the USB3 controller
  follows the dock's data-role swap and starts as host;
- the PD-hub mode is on in the Type-C, USB2 and USB3 drivers, so the USB
  controller follows the role, and in that mode the USB-C power driver is
  given the Cube's 5 V boost, so it powers what the Cube supplies (the USB
  driver did that before, and skips it in this mode);
- the Cube offers 5 V 900 mA as a source, not 400 mA, enough for a
  bus-powered hub to light its HDMI (the boost is rated 1 A), and asks for
  5 V 3 A as a sink, never more than 5 V (the charger stops at 6.4 V).

With it, a dock with its charger plugged in **before** the Cube should give
power in, picture and USB at once (USB3 and USB2 hubs and what is behind
them); HDMI dongles, hubs without a charger and USB adapters keep working
with the Cube as the source. A charger added after the Cube doesn't make it
charge: the dock keeps taking power from the Cube, so plug the dock's
charger in first. With the charging fix (Charging, above) a powered dock
charged at about 0.6-0.75 A into the battery in test 42, never above 5 V. Known
issues from test 42: a dock without its charger gives no picture (it needs
about 3 A, more than the Cube supplies); and pulling the dock's charger and
plugging it in again leaves the Cube as the source with no picture until the
dock itself is unplugged and plugged in again.

Since build 43 Nano says what to do. When the Cube powers a dock that sets up
DisplayPort but gives no picture within 15 s, Nano shows "The dock needs its
own charger" (plug the charger into the dock first, then the dock into the
Cube). When a dock the Cube powered loses its power contract while it stays
plugged in, as after its charger is plugged in later, Nano shows "Plug the
dock in again". Each shows once per plug-in. Since build 44 a notice stays on
the Cube's own screen until you close it with Cross, Circle, Back or a tap, or
until it is no longer true: the dock is out for 5 s, the dock powers the Cube,
the picture comes (the first notice) or the power contract is back (the
second). In Docked mode with a monitor the Cube's screen turns on for it, as in
Mirror mode, and goes off again when it closes; a game started just after
waits a moment (at most 3 s) for the screens to be arranged again, so it opens
on the monitor. The notice holds no screen (owner decision): the screen
timeout and Power turn the screen off as usual, and the notice is still there
after the wake. A press while the screen is off, the press that wakes it
included, never closes it: only one at least 0.6 s after it is seen again.

A test build made with `PR_SWAP=1` (Building above) tries to fix the charger
added later. Its dtbo turns on the swap of power roles that Unisoc's USB-C
driver has, and Nano asks a dock the Cube powers to power the Cube instead:
once per plug-in, about 10 s after the dock is up, and not while a computer
or adb over Wi-Fi is connected or the screen is off. A dock without its
charger says no and nothing changes. Plugging the dock's charger in first is
still the surest order. If the charger went in later and the Cube doesn't
charge, unplug the dock from the Cube for 5 s and plug it in again (the
charger still in). If the dock drops out after the request,
Nano asks no more until the next restart. A picture already on the monitor
may go off when the roles swap; unplug HDMI at the monitor end and plug it in
again. This build has not run on a Cube. An Update with a build made without
it writes the release's dtbo back to both slots, and Nano's part then stays
off.

Test 42 ships TH2 (`c87ece8c...`) exactly as it runs on an RG Cube: the
dock fix of DK1 (`1b727faa...`, with fix A) and the charge temperature steps
(Charging, above), nothing else changed. With DK1 and the dock's charger
plugged in first, the dock gave a picture, USB 3.0 at 5 Gbit/s and
charging. Tests 40 and 41 shipped an earlier image (`94c0f3d4...`,
without fix A), which booted but gave neither USB host nor picture with
the dock. Back up your data and be ready for a
Full install all the same: if the Cube does not boot, or its USB-C port no
longer charges, a Full install of an earlier Thimsy build or of stock
GammaOS Next puts the stock dtbo back (download mode always works, as it is
in ROM), and it erases user data. The ThimsyInstaller's Update writes the
build's dtbo to both slots, so the other slot is no escape, and an Update
with a build made with `DOCK_FIX=0` takes the fix off again.

Please report the dock items in the test 42 release notes (a dock with its
charger plugged in first, then the Cube: picture, USB3 and USB2 ports,
charging; an HDMI dongle or a hub without a charger, as before), and for
anything USB-C that fails, the output of these, run over adb right after:
`dmesg | grep -iE 'tcpm|typec|pd'`, `ls /sys/class/typec` and
`cat /sys/class/typec/*/data_role /sys/class/typec/*/power_role` (on a
1.4.4 build, also `getprop sys.gammaos.nano.typec_port`).

The build also grows the system partition by about 431 MB, into the
unallocated space at the end of the `super` image (`scripts/lptool.py grow`);
the other partitions don't move. The upstream system filesystem is built
with deduplicated blocks, which can't be mounted read-write, so the build
grows the filesystem to fill the partition and unshares the blocks. With
all of the changes above, about 250 MB of it is still free.

## Flashing

Flash the result the same way as stock GammaOS Next. Follow the upstream
[installation guide](https://github.com/TheGammaSqueeze/GammaOSNext/wiki).
Flashing erases all user data.

## License

Apache License 2.0. See [LICENSE](LICENSE) and [NOTICE](NOTICE). The Thimsy
logo and the pictures drawn from it are under
[CC BY-NC 4.0](https://creativecommons.org/licenses/by-nc/4.0/): free to use
and redistribute, with credit to the Thimsy OS project, but not for commercial
use.
[ATTRIBUTION.md](ATTRIBUTION.md) credits the art, fonts and sounds in the
images.
