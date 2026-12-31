# Device checks for the PR 160 work (branch `refactoring`)

What this branch changed and no computer can check, gathered on 2026-12-23 for the owner ("make a note of any
device tests we need and we can do them later"). New ones are added here as the work goes on.

- **Nothing here is in an image yet.** Test 58 comes from `nano-144`, without this branch. Only section 1 can be
  done before a build of this branch exists.
- R-n is the decision REFACTORING-n in [DECISIONS.md](linux/DECISIONS.md). The checks owed by the whole Linux port are
  in [TEST-PLAN.md](linux/TEST-PLAN.md).
- Each line says what to do, then what should happen. Tick it, or write what happened instead.

## 1. Before a build of this branch (the Cube)

- [ ] **GPU Lock Test (R-137).** The owner says when. Needs the test app built, after test 58 is done, and nothing
  unsaved: it may freeze the graphics. `probe` first, then `hang`. The result says whether a hung game can be got rid
  of without a restart. Test 47's result does not count: its shader's loop could end by itself.
- [ ] **A playlist with Windows paths.** Open an `.m3u` with `\` in its paths in RetroArch. If the discs do not load, the
  menu gets a message for such playlists.

## 2. First, once there is a build: player's files, and anything that can leave the device stuck

- [ ] **First setup, whole (R-20).** Also cancel the move to the card halfway. Setup ends, or says why it did not.
- [ ] **Move Emulator Files (R-59).** One emulator too big for the card; the card pulled near the end; Vita3K or Azahar
  moved back to internal storage twice. No file is lost, and an original goes only when its copy is whole.
- [ ] **A move to the card, the power cut, and moved again (R-166).** With saves that can be told apart. (a) Cut while files are
  copied, then move again: every save is whole, and no `.thimsy-move-*` is left on the card. (b) Cut, play on from internal
  storage, move again: the newer save is used, and the message names the folder in Nano Backup. (c) Cut while the emulators
  are being pointed at the card, move again: the card's saves stay. (d) As (a), but play from the card in another device before
  the second move: the newer save stays. (e) The same cut with Move ES-DE: the game lists and settings are whole afterwards.
- [ ] **Flycast in a folder with `&` in its name (R-174).** Set its home folder to "Games & Saves", then Move Emulator Files:
  the saves are on the card, and Flycast finds them.
- [ ] **ES-DE's media folder typed as `/storage/emulated/0/android/data` (R-174).** Move ES-DE refuses, and nothing is moved.
- [ ] **A move in first setup, cancelled (R-166).** During a big file: it ends within seconds. During the last flush of a slow
  card: no "not answering". With a card that stops answering: the message comes after a minute, and the device can be turned off.
- [ ] **BIOS files on a full card (R-166).** Install them, make room, restart: they are installed.
- [ ] **File Explorer (R-59, R-81, R-117).** A big copy to the card; zip and 7z extracted to and compressed on it; delete
  a file with a very long name: its whole question fits on the screen.
- [ ] **File Explorer and whole drives (R-161).** `..` and a card's row offer no Move, Rename or Delete, and `storage` at `/` no
  Copy. The delete question shows the full path in the XMB, DSi and Minima themes. A folder on a share pasted into itself by
  way of `/storage/<share>` is refused; so is a Move into the folder the file is in, and it can still be pasted elsewhere.
- [ ] **Deletes on a network share (R-161).** With the server off, Information, Rename and deleting a video keep the menu
  moving. Delete a large photo folder and start a game at once: refused, then it works. Server unplugged during that:
  "Delete failed." after about 30 s, then games start. On a read-only share, delete the song that plays: "Delete failed.",
  and the playlists still have it.
- [ ] **Music playlists from an `.m3u` file (R-165).** On the card: add, move and remove a song, then Refresh: the change stays,
  and the file's comments and other entries are as they were. Also right before leaving Nano for a game. With a playlist of
  thousands of songs: no stutter. Delete one: the question names the file, and it stays away, also when deleted during the
  first scan.
- [ ] **The same on a share, and where Nano may not write (R-165).** Write-protected card or read-only share: one dialog, and the
  change is still in Nano after a restart. Server off after a change, then make another playlist and start a game: the new
  one is there afterwards. Remove a song on a slow share, close the Quick Menu at once, put it back on the PC, end the game:
  it stays. Linux, NFS, a playlist that belongs to another user: a song added is in the file, and the PC can still edit it.
- [ ] **WatermelonDS's layouts (R-160).** With emulator files on the card, remove a comma inside a layout in
  `emulator_config/watermelonds/app/files/layouts.json` on a PC, then start WatermelonDS: all layouts are there, and the
  broken file is beside it as `.bak`.
  Again with WatermelonDS's data cleared first: the broken file stays as it is, and becomes the `.bak` once WatermelonDS has
  made a layout. Then cut the last lines off one of `emulator_config/ppsspp`'s `shared_prefs` files: PPSSPP keeps its settings.
- [ ] **A card pulled while in use, then put back (R-123).** It comes back. Linux: also with a cloned card beside it.
- [ ] **Quick Resume (R-131).** With a state, with a battery save only, and with SaveRAM Compression on. The save is as it was.
- [ ] **System Update from the card (R-125, Android).** It installs; a damaged package is refused before Install.
- [ ] **BIOS install (R-57).** Linux: MT32_CONTROL.ROM twice, and an install with a full card. A clear message, and no
  half file.
- [ ] **An Xbox dashboard zip (R-163).** One with a lone `xboxdash.xbe` at the top and a whole copy of C: in a folder: the
  report says installed, and hakuX opens the dashboard.
- [ ] **MAME4droid 2024 (Android).** Start a Microvision and a Casio PV-1000 game: neither reports missing ROM files.
- [ ] **The CPU Quick Menu over a hung game (R-51, R-82).** Close the game with it. The menu does not open again by itself.
  Also with the screen off.
- [ ] **Back held 3 s (R-53).** From an app Nano did not start, right after the overlay was killed: Nano comes to the front.
- [ ] **A resolution or main-screen trial (R-56, R-120).** Let one run out, and keep one. Run out, the old setting is back.
- [ ] **Settings sync (R-8).** The first sync after the update may copy files passed over until now; the card's copy wins
  unless Keep This Device's is on.

## 3. The Cube (Android)

- [ ] **Bluetooth and Wi-Fi setup** in all three looks, at normal and largest Font Size: no texts overlap.
- [ ] **Long menu descriptions (R-124)** scroll by without covering anything.
- [ ] **Canyon and Globe in the music player, and the time zone globe, over a running game (R-139).** The game does not shine
  through the menu's texts and panels.
- [ ] **Canyon's landscapes (R-152).** From about 4:47 the ground reaches from side to side, and it always moves forward, also
  while landscapes fade. Compare with the last build, for looks and smoothness. Steps: TEST-PLAN.md, "The Canyon music
  visualizer".
- [ ] **Waves over a game, then closed; the DSi theme with the XMB Wave background on two screens (R-33).** Smooth, no
  flicker.
- [ ] **Button Map (R-27, R-49).** With two pads, one unplugged while open; the Classic Controller's map with labels.
- [ ] **MAME's own button settings in the Button Map (R-168).** In MAME's input menu set Street Fighter II's P1 Button 1 by
  pressing L, then R, quickly, and quit: the map shows Weak Punch on no pad button and names `sf2.cfg`. Then set it to R2 and
  to D-pad Up, and Ehrgeiz's Button 1 to R2, and keep `sf2.cfg` and `ehrgeiz.cfg` from `saves/MAME/mame/cfg`: they show how
  MAME writes a trigger, which the map cannot read yet.
- [ ] **Dual Screen (R-56).** Change the main screen under PPSSPP or Dolphin.
- [ ] **Dolphin (R-94, R-116).** The changed Wii layouts, Metroid Prime 3 and Super Paper Mario included; a rumble setting
  you made yourself in Wii Remote 1 is kept.
- [ ] **A new system folder copied over USB with the home open (R-128).** Wait a minute, open its emulator: the games are there.
- [ ] **An emulator whose data was cleared (R-23).** ARMSX2, Dolphin and Azahar are offered their ROM folders again.
- [ ] **Move a multi-disc game with its `.ldci` to the card and pick disc 2 (R-132).** Disc 2 starts.
- [ ] **Search (R-58).** Start a result during "Booting up", in every look and in the overlay; the first search with IPTV and
  radio on; long names at Font Size 1.3. The game shown is the game started.
- [ ] **Scraping (R-64).** Each service, with cover, manual and video; an Android game by name.
- [ ] **Global shaders (R-52, R-61).** A bloom and an afterglow preset over a moving game, one with very large textures. A
  preset the GPU refuses says so.
- [ ] **Music (R-55).** Plug headphones and a monitor in while playing and while paused; skip and scrub fast; HE-AAC, AC-3,
  radio.
- [ ] **Recordings and live channels (R-62, R-96).** Subtitles in time and place, also after a seek and a track switch.
- [ ] **HEIC photos and an imported JPEG system icon (R-31).** Both are shown the right way up.
- [ ] **Edit a connected network share (R-151), on Linux too.** Change the server, then the password to a wrong one, then back:
  it reconnects by itself, and says "Sign-in refused" for the wrong one. While a file is copied on it or a game runs from it,
  the edit is refused with the reason. Steps: TEST-PLAN.md, "Catch-up SHARES".
- [ ] **File Transfer after a replug and after a game (R-21).**
- [ ] **A second system of a platform (R-446).** Game Systems > Add System > PlayStation, with its own ROM folder. In an ES-DE
  theme it has PlayStation's art and its own name; its emulator picker lists PlayStation's emulators with the current one
  marked Active; scraping one of its games gives a PlayStation match; Button Map shows the PlayStation pad. The system
  carousel scrolls as smoothly as before. A second Nintendo 64 with a RetroArch core, Joey64 or M64Plus FZ installed: that
  app lists the second folder's games too, and the first's stay.
- [ ] **Closed captions in an MPEG-2 recording or a US channel (R-444).** Two music notes show as two; a live captioner's
  corrections leave no letters behind; a caption held 10 to 16 s stays; CC3 shows no programme names.
- [ ] **Network Shares (R-445).** Remove a connected share: it disconnects and leaves the list. Remove one that was never
  switched on. Change an NFS share with the path "/" to SMB and press Enabled: "Enter the share name on the server".
- [ ] **The write buffer in a stall (R-449).** Copy several GB over MTP to a nearly full SD card and save in a game meanwhile:
  the save takes a few seconds at most. A copy to a healthy card is as fast as in the last build.
- [ ] **Quick Resume's preview at boot (R-449).** Move a stick and tap A and the D-pad while pads connect: nothing stays held.
  A short Back tap does not cancel to the menu; Back held 3 s does.
- [ ] **The menus' memory on Android, before and after (CU-MENU-MEMORY-1 to -8).** "Before" is the build the device has, "after" the next one;
  the same device, theme, language and games, and each state three times. On a Cube (8 GB) and, more important, an RG DS (1 GB). It needs a root
  shell: `adb root`, or `adb shell su -c "..."` where the build has su. On the PC, save this as `nanomem.sh`, with LF line ends:

  ```
  echo "== $1 $(date)"
  grep -E "MemTotal|MemAvailable|SwapTotal|SwapFree|Mlocked" /proc/meminfo
  for p in $(pidof gammaos-nano) $(pidof nano-rescue); do
    echo "-- $p $(tr '\0' ' ' < /proc/$p/cmdline)"
    grep -E "VmLck|VmRSS|RssAnon|RssFile|VmSwap|Threads" /proc/$p/status
    cat /proc/$p/smaps_rollup
    dumpsys meminfo $p
    showmap $p
  done
  dumpsys gpu --gpumem
  dumpsys SurfaceFlinger | grep -i -A3 GammaOSNano
  ```

  Then for each state A to F (Git Bash: put `MSYS_NO_PATHCONV=1` before `adb`):

  ```
  adb root
  adb push nanomem.sh /data/local/tmp/nanomem.sh
  adb shell sh /data/local/tmp/nanomem.sh A > before-A.txt
  adb logcat -d -s GammaOSNano > before-A.log
  ```

  A: the home 60 s after a cold start. B: 60 s into the first RetroArch game, menu never opened. C: the Quick Menu opened and closed once,
  10 s later. D: the game closed, the home scrolled through ten systems. E and F: 5 s and 60 s after starting another RetroArch game from D.
  Compare the overlay's "TOTAL PSS" and its "GL mtrack" and "EGL mtrack" (graphics memory; `dumpsys gpu` may be empty on older kernels).
  After: lower in B, C, E and F, with the overlay's `VmLck` 0. In A the home's `VmLck` is tens of MB, not hundreds. `showmap`:
  `stack_and_tls` is well under 1 MB a thread, except in nano-rescue, which still locks everything.
- [ ] **The log of the same runs (CU-MENU-MEMORY).** The home says `the program's page lock done`, not `failed`; the overlay `no page lock in the overlay`.
  E: under 3 GB `overlay: parked, ... : its small set`, on the Cube `overlay: the theme's pictures: ... of ... MB kept behind the app` where more than 32 MB
  were loaded (ES-DE theme). Behind the game `overlay: memory at rest behind the app`, once a start, or in each game after
  `adb shell setprop persist.gammaos.nano.dev 1` and a restart (`""` afterwards). `font atlas ... now` tells when it grew.
- [ ] **Speed of the same runs (CU-MENU-MEMORY).** 20 raises in a game are no slower (`overlay: raise:` in the log), nor the first one after a start, nor
  one with memory full. RetroArch's start on the RG DS, from a home with a full theme, is no slower. On the way home from a game the last screen is
  whole at once; pictures further away may come as at a first visit. The first 25 s after a cold start have no new stutter. No wrong or missing
  letter in English, Japanese and Chinese, on both screens of an RG DS too, with the Control Center up during a game.
- [ ] **Which change does it, if something is worse (CU-MENU-MEMORY).** One at a time, with a restart after each, and `""` instead of the number
  to put it back: `adb shell setprop persist.gammaos.nano.lock_all 1`, `... persist.gammaos.nano.glyph_grow 0`, `... persist.gammaos.nano.art_mb 128`,
  `... persist.gammaos.nano.raise.keep_at_launch 1`. `persist.gammaos.nano.mlockall 0` takes away the new lock and the read-ahead too.
- [ ] **The driver's name on each GPU (CU-MENU-MEMORY-1, -8).** `adb shell pidof -s gammaos-nano`, then with that number `adb shell grep xp /proc/<number>/maps`: the
  largest `/vendor` libraries are the GL driver. One that `kindOf` in `nano/NanoMenuMemory.h` does not name (PowerVR, Adreno), or code shown as `--xp`, is not locked: note it.

## 4. Linux, RG ARC-D and RG ARC-S

- [ ] **RG ARC-S: no Wi-Fi and no Bluetooth rows (R-140, R-145).** TEST-PLAN.md, "A device without Wi-Fi", has the steps.
  With a USB Wi-Fi stick the Wi-Fi rows come back.
- [ ] **A USB Wi-Fi stick (R-149).** Plug it in, join a network, pull it, plug it in again: it connects by itself. Also over a
  sleep and at boot. On the ARC-D the built-in Wi-Fi stays connected. Steps: TEST-PLAN.md, "A USB Wi-Fi stick".
- [ ] **The image has no list of its own files (R-148).** After a clean build, `ls -a /system/etc` shows no `.files-list*`.
- [ ] **WebDAV and FTP shares (R-143).** A folder with over 10,000 files opens; a memory card file written to the share by a
  game is whole; delete a game while it runs: the share stays.
- [ ] **Links on an FTP share (R-154).** On the server, put links in the share's folder: to a games folder elsewhere, to a
  file, to nothing, and to the share's own folder. The first two open like the real thing and a game starts from the linked
  folder; the other two do not show; a library scan ends. Then delete the first two in the File Explorer: use copies, not
  your only games. Only the links go. Steps: TEST-PLAN.md, "Phase 0, links on an FTP share". On Android too: write down what
  its own share program does with links.
- [ ] **Changes in a folder on an FTP share (R-154).** One folder down: delete a file, rename one, make a folder. Each acts on
  what was chosen.
- [ ] **How fast an FTP share is (R-154).** Play a disc game with videos from it. If it stutters, the sign-in the client repeats
  for each part of a file gets looked at.
- [ ] **An emulator you add yourself (R-153, Linux).** Follow the sample in `mods/emulators/README.md` without making its
  settings folder: its first game starts.
- [ ] **TV recordings with subtitles (R-155).** A `.ts` with picture subtitles in two or more languages, on Android and on Linux:
  Subtitle Options has a row for each, and switching shows the chosen language in time with the picture. One with a single
  language works as before.
- [ ] **RetroArch's folder moved to the card (R-156).** With settings saved for one game, also for one whose name starts with a
  dot (".hack"): both games start with those settings and their saves. To an almost full card: the move is called off and
  RetroArch works as before. On Linux: multitap and controller remaps still work after a game start.
- [ ] **Sound over a sleep (R-157, Linux).** Sleep and wake several times during a RetroArch game and during PPSSPP: the sound
  goes on. Plug HDMI in at the home and during a game, with Audio Output on Monitor: the TV has sound within seconds, and
  unplugged the speaker has it again.
- [ ] **A Cube's card on Linux (R-169).** Edit a game's title on Linux, then on the Cube: ES-DE's emulator labels and the other
  games in that system's list are still there.
- [ ] **The first card from an image with R-171 and R-308.** U-Boot prints "thimsy: FIT read" and Linux starts, with no "Image too large" and no "Unimplemented compression type".
- [ ] **What the CPU Quick Menu keeps in memory (R-172).** During a game, `grep VmLck /proc/$(pidof thimsy-rescue)/status`: a few
  MB, and `grep -E 'EGL|gallium|avcodec' /proc/$(pidof thimsy-rescue)/maps` prints nothing. The menu opens and closes over a
  game; one scrape and one Run Shell Command work.
- [ ] **A handheld with stick LEDs, once one is set up (R-173).** Solid Colour, asleep, charger pulled and put back within 20 s:
  the LEDs stay dark. LEDs Off then On, and sleep then wake: the colour comes at once.
- [ ] **The EQ's five bands and limiters (R-429, Android and Linux; replaces the R-292 and R-283 checks).** Built-in speakers, music, EQ on with nothing set, then off: no difference. Each band at -12, 0 and +12 changes only its own range, without clicks. Bass +12 and Preamp +6 in a loud game: no crackling, and no pop when the EQ goes off. Bass Threshold 0.30 holds the bass, voices stay; Mid Threshold 0.30 the reverse, also for a voice in one speaker; moving Bass Frequency meanwhile makes no jump. The same settings sound the same on Android and Linux. Android: with music and in a game Bass +12 is heard once (`dumpsys media.audio_flinger`: no added underruns); all sound stopped for 10 s is silence; headphones and HDMI in and out: the EQ goes and comes back without a pop; `getprop -Z persist.sys.spk.eq.bass` says `persist_sys_spk_prop`. Update from build 57 or 58, each about as loud as before: Bass Limiter at 0.30 (Preamp unchanged); Widener on with Pre-gain 0; Crystalizer on, untouched; Parametric EQ 1 with Band 0 at 0.30 (Preamp shows -10). Linux: in German the same as in English; `make bench` in thimsy-eq on an RK3566 and an H700.
- [ ] **A late quit leaves the next game alone (R-442, Android).** Quit a Joey64 game with the hotkey and start another N64 game at once: it still runs 15 s after the quit. The same with ARMSX2, the new game within 5 s. Hold the function button for 3 s in an emulator with its own app, then the hotkey combo (choose L3 + R3 first: it is off by default) for 3 s, then the Quit Game Button for 1 s: each still quits.
- [ ] **Back with another key, disc swaps, NTFS drives (R-439, Android).** TrimUI Brick or RG405M, in a game: hold Menu/Back, press Volume a few times and keep holding for 5 s: the brightness changes and the game stays. Hold Menu/Back alone for 5 s: the game closes and Nano shows. RG Cube, Quick Menu over a game: hold Back and press Volume for 4 s: the game is not closed. RetroArch with a three-disc `.m3u` on disc 1: Disc Swap twice quickly: disc 3 is in and the tray is closed. An NTFS USB drive with `ROMs/nds` and `ROMs/xbox`: WatermelonDS and hakuX list the games without a folder picker, and hakuX still lists the internal ones.
- [ ] **gammapad after lost input (R-440, Android).** Hold A and a stick on player 1, connect a Bluetooth pad and let go while it connects: nothing stays held; the same with the stick swung to full left and held: the game reads left; A kept held through it stays held without a second press. Hold A and L1 while ABXY Swap changes: A comes up, L1 stays, the next A press is the swapped button. Two players hold A and a trigger, toggle the D-pad/stick swap with the D-pad held: only the D-pad moves to the stick. Vibration Device set to pad A: unplug it and play with pad B: B rumbles; plug A in as player 2: B still rumbles for player 1; make A player 1: A rumbles.
- [ ] **Long preset paths and the fine pixel grid (R-441).** Android, Custom (Vulkan), then Custom (GLSL): pick a preset whose path is over 91 bytes, then restart: it draws both times, without "The path is too long." Android and Linux: a PS2 game at native resolution with Sharpen Pixels on, a scene with a large plain sky: the picture sharpens within a moment; the same game with the emulator's FPS text over the picture: it stays sharp and does not switch between sharp and soft.
- [ ] **Two Xbox 360 pads on one wireless receiver, and the installer's log (R-438).** Linux, Merge Controllers off: switch the pads on one after the other: they show 2 and 3. Change one's number in External Controllers: only its ring changes, within a second. Switch the first off and on: it shows its number again, the other stays. Installer: save a Linux card's first-start settings to a wrong folder: the log's path is there once, "Open log folder" opens it, and the copied details have "log file:".
- [ ] **Particle wallpapers and two pads on one player (R-437).** Wallpaper Snow, Screen Timeout Never: leave the home alone for over a minute, then press a button: the snow falls at one speed throughout. RG ARC-D with a controller as player 1: hold Left on the handheld and press Right on the controller: the game goes right, and left again when Right is let go; the same the other way round; Down on one and Right on the other is a diagonal.
- [ ] **Sticks and keyboards read directly (R-434).** Android, Controller Enable off: push the left stick: one step, then it repeats; at rest nothing moves; with a second pad lying still the repeat does not stutter. Touch and drag to the screen's edges: the selection never steps. Controller Enable on, and on Linux: the stick feels as before. USB keyboard in a Wi-Fi password: Caps Lock gives capitals; the number pad types digits with Num Lock lit and moves the selection with it dark; on Linux also over a game.
- [ ] **Installer and image build (R-435).** Prepare a card with a large ROM folder, end the app in Task Manager, prepare it again: "Another Thimsy Installer is still working" until the current file is done, then it goes on without failed files. ARM laptop without a usable driver, RG Cube: "Use another PC" before any download; with WinUSB on 1782:4D00 it installs. Next Linux image build: note any `defconfig: warning:` line at the end. RG ARC-D: `sleep 0.1` works and an NFS 4.1 share mounts.
- [ ] **Shader presets, labels, touch, fonts (R-436).** A large bezel preset on Linux shows, with all its parameters. Android: move hakuX's disk back from the card, then `ls -Z` in `hdd`: the files have the folder's label; after a first setup the same in the Azahar, Dolphin and Joey64 folders. A handheld with two screens: touch one, then the other: both land under the finger. Go through ten or more themes: texts stay right. RetroArch's Remap Binds off with a remap file: the Button Map shows the normal buttons.
- [ ] **A game with a long path, old cards, touch dots, the installer's filter (R-433).** Android and Linux: over a game with a short path start one whose path is over 91 bytes (a long file name in ROMs/psx on a card), then Close Game: the new game is named, and the Button Map is the new game's; on Android also over a RetroArch game started from the home. Linux: make such a game fail to start: "The game did not start". Linux: a former Thimsy card that holds a smaller MBR image whose extended partition was grown to the end: no old games drive, the wrong-table notice shows; an ordinary MBR card with logical partitions shows its drives as before. RG ARC-D, Show Touches on: hold a finger in a game, open the Quick Menu, move the finger: its dot follows; lift it: the next tap works at once; the first tap on a text field opens the touch keyboard. Installer: "Only devices this computer can install" on, search RG405M: the filter's message, and Show all devices brings up the card.
- [ ] **The Button Map (R-430, Android and Linux).** Font Size at its largest, on 640x480 and 720x720: larger text, nothing cut; also start a game and open the map before the Quick Menu: large at once. Thai or Japanese with a long note: no line starts with a vowel mark or a closing bracket. Cube, Button Combo Map L3 + R3 = Select: a row "L3 + R3", "Select", and with Hotkey Combo never set no combo row beside it. RG ARC-D: the buttons are named B, A, X, Y, C and Z. M64Plus FZ with a 64 MB N64 game and no settings by game: the map opens at once; with a profile for the game: "Game profile: ...". Samurai Shodown V (samsho5) and V Special (samsh5sp): press C and D and note which one kicks; if it is C, both lines in `tools/arcade-inputs/thimsy_names.tsv` become `Light Slash|Medium Slash|Kick|Special` and the tables are made again.
- [ ] **Emulators and firmware (R-431).** Linux: add a definition for `nds` without `packages`, restart Nano, Game Systems > Emulator: its name is there and a game starts; Android: the same picker is unchanged. ZORK1.DAT in `zmachine` is listed and starts. Android: close Vita3K during a system software install, install the font package alone, then the system software: it installs again, and one more run says it is already installed; on a slow device the second try runs past 5 minutes while files are written. Install BIOS from a folder with a wrong `neogeo.zip`: the report names it. `adb shell ls /system/etc/nano_xmb/icons_retroarch` gives the names for the systems that still show a cartridge.
- [ ] **ES-DE themes and menu (R-432, Android and Linux).** 1 GB device, a theme with full-screen backgrounds: go through all systems twice; memory levels off, nothing flickers. A theme with a large GIF per system: stepping between two neighbours does not stall after the first visit. A carousel with SVG logos: smooth, sharp at rest. No THEME VARIANT chosen, a system without pictures: the plain layout; scrape it: the picture layout returns; with 1000 games and few covers, settling on it does not stall. Hold Down in the ES-DE menu over a still home: smooth, same look as before; over a theme video the background moves in small steps. Change colours or rotation with the menu open: the background follows at once. Menu over a running app and on the second screen: the right background.
- [ ] **Media menus act on the right file (R-428, Android and Linux).** Use files that may go. Open a film's Options, put in a card with films, wait, choose Delete: the question and the deleted file are the same film. Delete two films in a row inside a video playlist: the right ones go. Copy a film folder from a new USB drive and return home during the copy: afterwards all films have length and poster. Delete a song from a share during a long music scan and return home: it stays gone, also after a restart; repeat with a film and a photo on the card. Delete a song on a slow share, press Back, open Options on a later song, choose Remove from Playlist: the right song leaves. Hold a film in the Video Wallpaper picker: no menu opens.
- [ ] **File Explorer: progress, Cancel and quick moves (R-427, Android and Linux).** Move a big folder within a card: done in moments, no window flashes. Copy 20 GB to the card: a window with rising numbers; Cancel leaves nothing there. During a copy hold Power, close the menu and open the explorer again: the copy still runs and its window is back. Cancel a Move between two drives: all originals are there. Move thousands of small files from a share and press Cancel at 100%: it finishes, "Move completed.". Move between two disks of an FTP server: it arrives. Copy a folder with a link in it to a card: the rest arrives, with "Some files could not be copied.". Delete a big folder and cancel: the rest stays. Paste, then keep pressing A: nothing is cancelled. Copy to a share, switch the server off, Cancel: games start after about 30 s.
- [ ] **Deleting the Android folder, and what plays from a share (R-427).** Delete internal storage's Android folder: the question names emulators' saves; a game starts afterwards, and on Android ARMSX2 makes its Android/data folder again. Delete a playing song, then a playing video, on a share whose server is off: the menu keeps moving, "Delete failed." after about 30 s.
- [ ] **Media libraries (R-426, Android and Linux).** With Music, Photo and Video opened once, put in a card with files (on Linux a drive too): they appear within seconds without Refresh, and the menu does not stop. Rest on the second of two videos with the same title while a card goes in: the highlight stays. Play a film past 10 minutes, then sleep, or power off from the menu: Resume offers the last place. Play a film from the menu over a game and close the game at once: the place is kept at home. Scroll hundreds of videos, also in DSi, Minima and the video wallpaper picker: no stall, posters fill in. With over 1,000 photos, set Change Icon on a video far down the list, then Refresh Photo: the picture stays. Add a photo to a playlist and start a game at once: it is there afterwards.
- [ ] **Video playback (R-425, Android and Linux).** Open a `.ts` recording, one cut in the middle of a broadcast too, then seek: lips match from the first second. Open a live channel: sound and picture start together, with no fast-forward. Play an upright phone video: upright, not squashed. In an `.mp4` jump a minute ahead several times: the picture moves on within about a second of the sound. On Linux play 720p and 1080p AV1 on an RK3566 for two minutes: note whether the picture falls behind.
- [ ] **Icons and names of DS games (R-424, Android and Linux).** Change Home Theme from ES-DE to DSi: the DS games' own titles and icons appear without a restart. Change to another theme, and turn Titles From ROM off: the file names are back at once, also in Recently Played. With more than 512 DS games without scraped pictures: scroll to the end and back, the icons return. Pull the card out while icons load and put it back: the missing icons and titles arrive.
- [ ] **ScummVM's games in the list (R-423, Android and Linux).** Rename a game in ScummVM and quit it: Nano shows one entry with the new name within about half a minute. Remove ScummVM's only game: it leaves Nano's list within about half a minute and stays gone after a restart.
- [ ] **Typing Japanese, Chinese and Korean (R-420, Android and Linux).** Japanese keyboard: "ra-men" gives ラーメン in the candidates, "." after it 。; "matcha" まっちゃ or 抹茶. Rename a copy of a .gb file: clear the name, "mario", pick マリオ, ".gb", Done: the file is マリオ.gb. Chinese: "henan" offers 河, then 南; "fanguan" 饭, 馆. Korean: 과, backspace: 고.
- [ ] **Downloads on Android that are stopped (R-419, Android).** Start a theme download and turn Wi-Fi off: it reports failure after some minutes and a retry works. During a download `ps -A -o PID,PGID,CLS,NI,NAME` shows the helper at normal priority. Play an IPTV channel with `[...]` in its address.
- [ ] **An interrupted theme install (R-417, Android and Linux).** Start a theme download, start a game during it, return and open the downloader: `/data/system/nano_esde_themes/.dl_stage` is gone, and the next install is whole.
- [ ] **The Mouse Mode message (R-414, Linux).** Select + R1 in a game: "Mouse mode ON", then "OFF", about 2 s each, the game plays on. The Mouse tile over a game: the message shows, or shows once the menu closes. Leave a game with it on: "OFF" at the home. In Dual Screen it is on the main screen. With it on, switch to a game that does not start: "The game did not start" stays 4 s, then "OFF".
- [ ] **The installer keeps the computer awake (R-413).** With a 1-minute sleep timer, a flash and a card write finish, and the computer can sleep again afterwards. Windows: `powercfg /requests` lists the engine only during the write; the same on battery with Modern Standby. Mac: `pmset -g assertions` shows caffeinate only during it. GNOME and KDE: `systemd-inhibit --list`. Stop the step, close the app, kill the engine: the request is gone.
- [ ] **Bluetooth pads without a driver of their own (R-412, Linux; controls.md C-5).** `evtest` on an 8BitDo Ultimate 2C over Bluetooth: left 307, top 308. The same on an 8BitDo pad with a Nintendo print in D-input mode, each button compared with `nano/test/fixtures/padcodes/drivers.json`. X and Y are right in a game, in Nano's menus and as the Button Map Button.
- [ ] **Shader presets people make (R-411, Android and Linux).** A preset with two `#reference` lines, the second a `.params` file: it draws, and Parameters shows the file's values. The same with the `.params` file missing, then copied over and the preset picked again: its values are used. A preset saved on Windows with backslash paths draws.
- [ ] **Internet radio in Ogg and AAC (R-410, Android and Linux).** Ogg Vorbis on Android: clean sound through several titles and a silence. Ogg FLAC: starts and plays on across titles. AAC or HE-AAC: open it 20 times, always the right pitch. Wi-Fi off for 10 s and on again: sound returns. Change station quickly 20 times, then play a video: a decoder is still free.
- [ ] **Android Games (R-409, Android).** Disable a listed game in Android's Settings, reboot, enable it: the same entry, still a favourite. Picked while disabled over a running game: a message, nothing closes. Uninstall a game, Rescan Games: gone. A `.app` file for an app that is not installed stays after a reboot; picked, it says so. Update a game: one "games, added" line in `logcat -s AndroidGames`. An enabled game starts with no noticeable delay. An app on adopted storage that is out keeps its file.
- [ ] **A shader compile on storage that stops answering (R-408, Linux).** Cut a share or pull a failing drive during "Preparing...": a message after about 65 s, then a preset on internal storage compiles. Kill thimsy-session during a compile: no thimsy-shaderc is left once it is back.
- [ ] **The Quick Menu over Android's photo picker (R-406, Android).** Open a photo picker from a browser Nano launched, then the Quick Menu: no Close App row, storage still works, Back shows the picker again. The same with an app Nano did not launch; Home held goes home. Dual Screen: the menu is on the second screen by touch and the picker keeps the pad. With the CPU Quick Menu up over a game after a GPU stall, end the overlay's process: the game stays silent and frozen, and Resume continues it.
- [ ] **Nano ends while a share is dead (R-405, Linux).** ES-DE gamelists on a network share: change a favourite, cut the share, start a game from internal storage at once. The game starts.
- [ ] **Button Map by touch and stick (R-404, Android and Linux, H700 too).** Drag a drawing halfway and let go: it glides to an item, never blank. Flick quickly and slowly. Hold the stick down-right for 5 s: it keeps one direction. Drag, add a second finger, lift both: the screen still sleeps. Turn the screen with the map scrolled, and in edit mode. Edit mode, long table: hold Down until the list scrolls, then touch, slide a few pixels and lift: the highlighted row stays visible.
- [ ] **The installer's delete windows (R-403, Windows).** Open a file from one backup folder in another program, then delete two backups: the window stays, with the reason and that one ticked. Close the file, press Delete again: the window closes. With RG Cube downloads in the workspace, Free up space lists every file and scrolls.
- [ ] **The installer's window (R-401, Windows, Mac, Linux PC).** Mac: the red button, Cmd+W and Cmd+Q while writing ask first; "Keep installing" keeps the window; closing when idle quits. All three: minimise during a dry run, then Quit from the Dock or Close from the taskbar: the window comes back and the app ends. Windows at 1920x1080 with 150 % and 1366x768 with 125 %: Back and Next can be seen at the first start. "Choose another folder" while a preparation runs: no second dialog.
- [ ] **Closing a game in Dual Screen (R-400, Android).** An app on the second screen, a RetroArch game on the main one: hold Home from the Quick Menu; the save is there and the log does not say "ignored ESC, force-stopped". The same, starting another game instead. In the launcher with RetroArch still running behind it, move RetroArch's files: afterwards `getprop sys.gammaos.nano.drop_input` is 1 and the pad moves only Nano.
- [ ] **WebDAV shares (R-398, Linux).** Nextcloud, Synology and Apache: folders list as before, empty ones too. Deleting a full folder with `rmdir` is refused; an empty one goes. Stop the server behind a proxy: saves give an error, not "missing". A folder of 10,000 games lists in a moment on an H700.
- [ ] **Thai text (R-464, Linux and Android).** System Language Thai. CPU Quick Menu on, Power Off: ปิดเครื่อง and the dialog have separate, uncut tone marks, and the first vowel's left tail is whole. 640x480, XMB, Font Size Largest: a game's option menu, "Scrape with Custom Name...": no mark is cut while it scrolls. Look through each theme's menus and the Button Map (its top line and left edge), then restart and look at the boot text: no tone mark touches a vowel.
- [ ] **A game's name the CPU Quick Menu cannot draw (R-464).** English, CPU Quick Menu on: start a game with a Japanese file name and choose Close Game: the dialog says "Game will be closed", with no boxes.
- [ ] **Headphone and car buttons with the screen off (R-465, Linux and Android).** Bluetooth headphones, music from Nano. Screen off: Pause, Play, Next and Previous work and the screen stays dark. Android, on battery, after an app has run: screen off, Pause, wait a minute, Play: the music goes on; left alone after a Pause, the device sleeps after about two minutes. Music minimised behind a game: the buttons work and the headphones or car show the right title.
- [ ] **Radio and the same buttons (R-465).** Linux, docked, a station playing: let the screen time out at the home, then Pause and Play on the headphones. Pause and Play quickly while an MP3 station still connects: it starts once, without a second long wait.
- [ ] **A film with its bars cut off by the stream's crop (Linux, RG ARC-D).** On a PC: `ffmpeg -i in.mp4 -c copy -bsf:v h264_metadata=crop_top=140:crop_bottom=148 out.mp4` from a 1080p H.264 film. Play it in Nano: the picture has the right shape (1920x800) and the log says "this video is copied" once. Then play an ordinary film without restarting Nano: the log says "hardware (zero-copy)", with no "the GPU refused" line.
- [ ] **A late quit and the next game (Linux).** Joey64 with its own hotkeys: hold Back 3 s (the F button 2 s on the ARC-D), pick another N64 game within 10 s and play 15 s: it stays open. Quit and pick nothing: Joey64 closes after 10 s. ScummVM: quit and pick another game about 2 s later: it starts and the home does not come back. During a switch, hold Back again, once while the old game closes and once just after it has gone: the home comes up at once and another game can be started right away. RetroArch, a game of several discs: press Disc Swap, open the menu at once and pick another RetroArch game: its disc tray stays closed.
- [ ] **Wired pads of other makers (Linux).** Whichever is at hand: a PowerA or PDP Switch pad: every button acts by its position and Start is Start. A HORIPAD 4 on PS4: the right stick moves the camera, the triggers are analog and nothing is held at rest. A Logitech F710 with its switch on D: A confirms, Start works. A GameSir G3w over USB: X and Y are not crossed. `evtest` on any of them: the first button is 304.
- [ ] **TV recordings marked protected but clear (R-469, Android).** First the important one: an H.264 recording with AC-3 sound from an HDHomeRun: seek 20 times; Nano must not restart. Then an H.264 .ts with AAC sound and a CA descriptor: picture and sound, its tracks in the audio menu. A DVB recording with a long table, or one program under its channel's full list: the library shows the real codec and it plays. A really scrambled recording: SCRAMBLED, and it does not play. An MPEG-2 recording with AC-3: plays, seeks and changes its track as before.
- [ ] **A video playlist's name used twice (R-470).** With two video playlists, on a video's option menu: Add to Playlist, New Playlist..., and type the first one's name: the video is in that one, not in the last.
- [ ] **A shader preset with two 4K pictures (R-471, RG ARC-S).** Put a .slangp with a 3840x2160 background and a 3840x2160 border PNG in the GammaShader folder and choose it: it compiles; before, it was Incompatible with "out of memory" in `.shader_error`.
- [ ] **BIOS region with a regional preference (R-472, Android).** Set English (United Kingdom) and a temperature unit in Android's Settings (Languages, Regional preferences), then `getprop persist.sys.locale`: expect something like `en-GB-u-mu-celsius`. The BIOS dialog recommends the Europe files for PS2, PS1 and Sega CD, and ARMSX2 without a BIOS gets the European one from a folder that holds both. An ES-DE theme with en_US and en_GB shows its British texts.
- [ ] **Custom Button Actions, press a button (R-473, RG ARC-D, Linux).** Add Mapping, press Volume Up: the volume changes, a notice shows and the screen waits; then R1 opens "Map: R1". The same screen and F: it closes with the notice, no rule is listed, and F again opens the Quick Menu. The same screen and Select: it closes. With a USB keyboard, "Button / Key (press to set)": Left Ctrl is stored, Caps Lock is refused.
- [ ] **Button Map over a game (R-474, RG ARC-D, Linux).** An SNES game, Quick Menu, Button Map, by pad and by touch: the ARC's button names, SNES B on the bottom button, "B Close", and B closes it. The same game by function + bottom button: the same map. With an Xbox pad merged into player 1, the chord and the row from each pad show the names of the pad that pressed. Joey64 or Flycast, row and chord: the same map.
- [ ] **FTP names with a leading space (R-474, Linux).** A vsftpd share that holds " Aladdin.zip" and "Aladdin.zip": both are listed and each opens its own file; a folder with only " Aladdin.zip" lists it with its space, and it opens.
- [ ] **Chinese characters (R-475, Android and Linux).** System Language to Simplified, then Traditional Chinese: the menu's characters change to Chinese forms at once and no text is missing. Scroll the language list up and down: no wrong or blank characters and no lasting stutter. Restart in Chinese: the boot line has them too, and so has the Button Map. With an English or Korean menu a Japanese title looks as before.
- [ ] **Quick Menu while a game loads (R-477, RG ARC-D, Linux).** Play a game, leave it, start another and tap the function button again and again while it loads: the normal Quick Menu or the emulator's own menu comes, never "Graphics aren't available.". During that second game `ls -l /run/thimsy/nano/overlay_hb` shows the time of this game's start. Development image: stop the overlay (SIGSTOP) between "overlay.sock: serving" and "overlay: heartbeat at", then tap: the emergency menu comes by about 6 s and Close Game works.
- [ ] **Installer: the app goes away during a build (R-478).** End the app during a download, start it again and build: it starts within seconds and resumes. End it during the unpack, then build: "busy" at most until the unpack ends. Linux: end it during a card write's image check: the card is untouched; end it during "Writing the card": the card is finished and starts.
- [ ] **Installer: Prepare storage (R-478).** One 4 GB game on a Linux PC and a slow card: the bar climbs steadily, has no long stop at 67% and reaches 100% only at the end; compare the copy time with the build before. `nohup thimsy-installer --json storage ... &`, close the terminal: all games arrive.
- [ ] **Power held as the charge screen comes up (R-479, RG ARC, Linux).** Device off, plug in the charger, press Power about 2 s later, before the battery picture, and keep holding: Nano starts about 2 s after the picture. The same, let go as the picture appears: it stays. Charger in, hold Power until the device shuts down and 10 s more: if the charge screen comes up it stays there; let go, hold 2 s: Nano starts.
- [ ] **WebDAV behind a redirect (R-480, Linux and Android).** Use HTTPS off on a server that sends http on to https: "Unexpected answer" with the port and encryption hint, not "Sign-in refused"; with HTTPS on it connects. A server that sends on to another port: the same text; with that port set it connects. A server that sends the LAN address on to its name: "The connection failed", with the server address named.
- [ ] **A big copy to a WebDAV share (R-480, Linux).** A game of 4 GB or more to a server behind nginx: the copy succeeds. Switch the server off in the middle of a copy: it fails after about a minute and the menu keeps moving.
- [ ] **AAC sound of TV recordings (R-481, Android and Linux).** An MPEG-2 .ts with mono AAC: normal speed, in step with the picture after 10 minutes and after a seek; the track is listed as AAC. The same with 5.1 AAC (Android: speech clear) and with 44.1 kHz AAC (right pitch). A recording that starts before its programme (stereo, then 5.1 or mono): normal speed through the change and after seeking across it.
- [ ] **Live channel sound (R-481, Android and Linux).** From a stereo AAC track to a mono one and back: right speed both ways, no gap. An ordinary AC-3 recording and a 48 kHz stereo channel: as before, with pause, seek, track switch and captions.
- [ ] **Button rules on Android (R-482, RG Cube).** Button to Trigger Axis, a button to Right Stick Y: held for 5 s the stick stays pushed, letting go centres it; the same to Left Trigger. LT and A swapped in Settings: each does the other's job. Axis to Button, Right Stick X to A: pushing right presses A, nothing at rest. Axis Remap, Right Stick X/Y to Left Stick X/Y: smooth, and the left stick still works; only Left Stick Y to Left Stick X: push right and let go, it centres. The Button Map shows each rule as the game gets it. Remove an Axis Remap while holding the stick: nothing stays pushed. Calibrate with a remap set: each stick moves its own dot, and the remap works afterwards. With no rules: sticks, calibration and triggers as before.
- [ ] **Player number of a controller that is off (R-483, Android).** Set a pad to Player 3, Controller Enable off, pad off, Enable on, pad on: it is Player 3.
- [ ] **Mouse mode and the screen mapper (R-483, Android; the first three lines of it on Linux too).** In a game hold the stick and A, start mouse mode, let go: the character stops. Leave mouse mode holding the stick: it works at once, a held button needs a new press. In mouse mode the function button opens the Quick Menu, Back held 3 s returns to Nano, volume works. Function button + R1 and Start + Select + R1: the hotkey runs on release, with no Quick Menu and no quit; the same with the screen mapper on and Start mapped to a touch point. L1 + R1 + Start + Select opens the emulator's menu in mouse mode in any order (Linux: RetroArch's). Open the Quick Menu in mouse mode, use the D-pad and A, close it: mouse mode is still on. Hold a mapped button as a screen-map game comes to the front, let go: nothing stays pressed.
- [ ] **Dual Screen and mouse mode (R-483, Android).** Open the Quick Menu on the second screen during a mouse drag in the game: the drag goes on.
- [ ] **The fine pixel grid after menus and overlays (R-485, Android and Linux).** A PS2 game at native 512x448 with
  sharp bilinear or bilinear on a 720-line screen, the pixel grid shader on. Show the frame counter or a pause icon,
  then hide it: the grid is back within about ten frames and stays when the icon returns. Open and close the Quick Menu
  quickly several times, then leave it open for a minute and close it: the grid returns at once or within half a second.
  Do the same in a game with a flat status panel at one side. The frame rate stays what it was.
- [ ] **Pinned apps in the ES-DE home (CU-LOOK-1, Android and Linux).** Applications, pin an app far down: it moves to the top with a push-pin, still highlighted, and A starts it; unpin it: back in its place, still highlighted. Pin one at home, then open Applications over a game: the same order. Install an app with Applications open (Android): the right app is highlighted and starts. In the XMB, DSi and Minima homes: the order and "Pin to Home" as before.
- [ ] **The Button Map Button in Nano's own menus (R-487, Linux).** RG ARC-D, home, Button Map Button at Bottom: hold
  function, press and release B (the bottom button): the map opens, and the same again closes it. Function + A does
  not open it. The same with Start + Select, with ABXY Swap on, with an Xbox pad (its A opens the map), and with A and
  B exchanged in Button Remap: always the bottom button. In the map, open a label's keyboard, then function + B: both
  close. Over a game, function + B opens it as before. RG Cube (Android), home: Anbernic + B still opens and closes it.
- [ ] **A file picker left open when a build starts (R-486, the installer on a computer).** Press Start build and, while
  "Checking free space" shows, Change folder; choose another folder once the build runs: the field keeps the old one.
  The same with a downloaded package: the build ends with "Build complete" and Next is on.
- [ ] **A router that refuses the device (R-488, Linux).** Block the device's MAC address in the router, then join its WPA2 network with the right password: "The network refused the connection" or "Connection timed out", the network stays saved, no keyboard. The same on an open network. Then a new WPA2 network with a wrong password, and a WPA3-only one: "Wrong password. The network was not saved.", then the keyboard.
- [ ] **A .pls station list (R-489, Android and Linux).** Enter the address of a .pls with several stations in Internet Radio Playlist URL and open Internet Radio: the stations show with their titles and one plays. Wi-Fi off, restart Nano, open it again: the same stations. Clear the address: the standard list is back with its groups.
- [ ] **Wi-Fi with several saved networks (R-490).** Linux: save a WPA3 network with an old key, then use Change Password on a second network whose router is off: no "Wrong password" for the second one. Linux: join a WEP router with a 10-digit hex key and with a 5-character key: both connect. Android: join an open hotspot, give it a WPA2 password under the same name, use Change Password, then disconnect and Connect: it joins; Forget while joined disconnects it.
- [ ] **Your own radio and IPTV lists (R-491, Android and Linux).** A radio list with `http://<PC>/Bob's Radio.mp3` and an `HTTP://` entry: both are listed and play. An IPTV list with `http://<PC>/Channel One.m3u8`: it plays, and after adding it to a playlist and a restart it plays from there. With no saved list, a station's stream address as Internet Radio Playlist URL: after up to 30 s "Could not read the station list."; with Wi-Fi off: "No network connection". A station .pls whose first Shoutcast server is full: the second one plays.
- [ ] **Two microSD cards on an RG Cube (R-492, Android).** First copy card A's `emulator_config` to a PC, and never change A. Card B is a spare holding a copy of it, with one PPSSPP setting changed and one of your RetroArch controller profiles removed. (1) Update with A in: no question, and `getprop persist.gammaos.nano.emu_sd_card` ends in `#` and A's serial; if it does not, stop here, the serial cannot be read. (2) Swap to B at the home: the question comes, PPSSPP is unchanged. (3) Not Now, start and leave PPSSPP: still unchanged. (4) A back in the same boot: no question. (5) Restart with B in, Use the Card's: B's PPSSPP setting arrives, the removed profile stays on the device and is copied to B. (6) A back: the question comes; Use the Card's brings your settings back. (7) Swap A for B during a game: the question comes at the home; Not Now, then A back. (8) Format B, put it in: no question, it gets this device's files with all your RetroArch profiles. Then A back: Use the Card's.
- [ ] **CPU Quick Menu opened again (R-493).** Android, with System Settings > CPU Quick Menu on: close game A from the menu, start game B, open the menu: B's menu appears at once, never A's Close question. Then the menu's first open after a boot, and one right after plugging in a monitor: it appears each time, on the screen in use. Linux, with the same setting: open, Resume, open again in a game: the menu appears both times and the game pauses.
- [ ] **Installer on Linux without USB access (R-494).** On a PC without the USB rule, skip the notice on Review, press Install, connect the Cube in download mode and wait for the error: it names USB access first, then the download-mode steps. After setting up access, Install without connecting the Cube: only the download-mode steps. In Arabic, after a build: the image path on Review starts with "/" at its left end, beside its label.
- [ ] **A slow port started over a game (R-495, Linux).** With a game running, open the Quick Menu's launcher and start a PortMaster port whose first start unpacks for over a minute without a picture: it is not stopped, and its picture comes. The same with a port the Quick Menu cannot draw over: it runs on, and the controls reach it after a minute at most. In both, hold Back 3 s (a lone function button 2 s) before any picture: Nano's home returns. End the second port in its own menu after a minute: no "did not start" notice. A RetroArch game that hangs at its start: "The game did not start".
- [ ] **Quick Resume from a network share (R-496, Linux and Android).** Server on: power off in a RetroArch game from the share, power on: "Quick Resuming..." stays until the share is up, then the game goes on at its saved point. Server off: Nano's home after 30 to 60 s and no RetroArch; on Linux change Screen Orientation: the home at once; launch nothing, switch the server on, restart: the game resumes. Share switched off in Nano: the home at once. Server off, hold Back 3 s in the splash: the home. A game on internal storage or a card: as fast as before. Android, server off, with the playable preview: tap Back, play over 30 s, save in the game, tap Back; after 30 s the home comes: is the save there when the game is started again?
- [ ] **The ES-DE menu's colour (CU-LOOK-2).** Beside the Quick Menu: the same red. Colour on Yellow, White and Black: the selected row's text is readable, and Black shows a small mark at the row's left edge.
- [ ] **The red (CU-LOOK-3, Android and Linux).** Colour on Original: Minima's status and hint pills, the Quick Menu, a confirm dialog and the ES-DE menu are the same dark red with white text. Date set to June, home restarted: still red, and the XMB wave has June's colour. Choose Green, Custom, then Original: the menus follow each, then are red again. A permission prompt in the Minima look: red button, white text. An information page with several pages: is the small red page count readable?
- [ ] **PortMaster's pictures (CU-LOOK-4, Linux).** The PortMaster list in the ES-DE, XMB, Minima and DSi themes: each port has its cover or an uncropped screenshot, others PortMaster's icon. Install a port, return to Nano, wait 30 s: its picture appears. Set Boxart on a port, then Reset Boxart: your picture, then the port's own, and Reset Boxart leaves the menu. Boxart Folder on `/roms/ports`, delete a port with its media: the picture in the port's folder is still there. Scrape PortMaster with Overwrite off: ports with a picture are skipped. PICO-8 and other cover grids still fill in by themselves (Android too).
- [ ] **The disc picker with RetroArch's sorting (R-498).** A PS1 .m3u of two or more discs. 1. RetroArch > Saving: Sort Saves and Sort Save States into Folders by Core Name on, Auto Save and Auto Load State on. Pick disc 2: disc 2 starts, and `<game's folder>/SwanStation/<name>.ldci` exists. Close, pick disc 1: disc 1 starts fresh and `.nano-disc2.state.auto` is in that folder. Pick disc 2: it resumes. 2. Save in the game and start again: the save is there, under the playlist's name. 3. The same with only Sort Saves on, only Sort Save States on, and by Content Directory. 4. Change the disc in the game, close, pick that disc: it resumes. 5. Pick the other disc from the Quick Menu over the running game: that disc starts. 6. Only Sort Save States on, two cores for the same playlist (a Sega CD game with Genesis Plus GX and PicoDrive): pick disc 1 with one, disc 1 with the other over it, disc 1 with the first again: each resumes its own state. 7. A game never started with sorting on: `ls -ld` shows the new folder with its parent's owner, group and mode, and RetroArch saves in it. 8. All four sort settings off: picks and resumes as before, with files beside the game. 9. Note whether RetroArch writes the `.ldci` at every close or only after a disc change (`ls -l --full-time` before and after a session without a change).
- [ ] **The first pick after an update, with sorting on (R-498).** On the older build, sorting on and saves in RetroArch's own folders: play a disc of a game whose core's states name no disc (Sega CD), close, update, pick that disc: it resumes. Beside the game it may start fresh once; the old state is then `<name>.nano-prev2.state.auto`.
- [ ] **A playlist made on Windows (R-498).** Lines `Disc 1\game.cue` and `Disc 2\game.cue`: pick disc 2 with SwanStation and with Beetle PSX HW. The .ldci names `.../Disc 2/game.cue`. Note which disc each core starts, or whether it cannot open the playlist.
- [ ] **A drive that fills up in the installer (R-499, on a computer).** Build for the RG Cube and fill the workspace drive while "Unpacking" runs: the page for a full drive appears, offering another folder or freeing space, not "The installer ran into a problem". Free the space and choose "Check again": the build goes on, saying "already downloaded" for each firmware part. Fill the drive while "Preparing partitions" runs after Install: the same page, and nothing was written to the device. On Linux or macOS, with a finished build whose job folder has no `flash` folder, fill the drive completely and choose Install: the same page.
- [ ] **Log lines with a tag (R-500).** Start a game in an emulator from Nano: `adb logcat -d -s GammaOSNano | grep hotkeys:` shows lines. Game Options > Arcade Layout > Fight pad on FBNeo `sf2`: `adb logcat -d -s GammaOSNano | grep "arcade remap"` shows "wrote ...". Linux, after a game launch: the `hotkeys:` lines in `nano.log` read `I GammaOSNano: hotkeys: ...`.
- [ ] **Grid recordings with the border ring (R-501).** Record a PS2 game (`border=detail`) from its start, then `grid_pull.sh` with that build's grid code: "frames whose replayed locks differ: 0" and `--border` "0 differ" (1 or 2 can come from the computer's maths). The same with Dolphin and Output Resampling (`border=same-size`). Recording switched on in the middle of a PS2 game: "started mid-session ... not compared", 0 differ.
- [ ] **No blue highlight left (CU-LOOK-6, Android and Linux).** Colour on Original: the factory reset question (choose No), its settings page, the icon picker of a system, Add to Playlist, the music's delete question (choose Cancel) and a video's option list highlight in the dark red, with readable white text. With a light Colour (yellow, white): the same places in that colour, still readable; Delete stays red.
- [ ] **No XMB wave in the other looks (CU-LOOK-8, Android and Linux).** With no wave chosen, in ES-DE, Minima and the DSi look: the search and its keyboard, the Quick Menu, System Language, Time Zone, the Wi-Fi wizard, Test Controller, the colour picker, the photo grid with its options, the PSP clock and the first setup stand on the look's own background, no wave at any moment. Again with a light Background Colour and with a wallpaper: every text is readable, and the glass buttons look right on black, on the light colour and on the wallpaper.
- [ ] **Dialogs over the bare ES-DE home (CU-LOOK-8).** A System Update result or the microSD card message with no menu open: the home stays drawn behind it, in Minima's style. The buttons, a tap and Back work, a long message turns its pages, the closing is smooth, and the home takes the buttons after it.
- [ ] **The music player's background (CU-LOOK-8).** ES-DE, Minima and DSi: a song opens on the look's background (over a game: the dimmed game), readable on a light one too. Square round to XMB Waves: the wave comes, after about 0.3 s; closed, it goes. Add to Playlist from the song list: the list stays behind the chooser. Test Controller, Calibrate and the colour picker highlight in the look's accent.
- [ ] **What keeps the wave (CU-LOOK-8).** The XMB look is as in the last build: the home, dialogs, the player, a raise over a game. DSi with the Background Effect XMB Wave, and a wave chosen in Minima: still there. Frame time and GPU memory at the Minima and DSi homes against the last build: both lower; at the XMB home: the same.
- [ ] **A Bluetooth remote on a film that opens or asks (R-502, Android and Linux).** Stop on the remote while a film or channel shows "Opening..." or "Connecting...": it starts with picture and sound. Stop, then Pause, at "Resume Playback": the question stays; then Resume: the film goes on from its place, with sound. Play on the remote at the question, and again with START: the question closes and the film resumes. "Play from beginning" lit, then START: it starts at 0. Back while a film opens: cancelled. ES-DE menu > Nano Settings > Select > open a film > the system Back key: the film closes and Nano Settings is still there.
- [ ] **A button's command just after a wake (R-504, Linux).** Wi-Fi on, L1 = Run Shell Command `setprop persist.gammaos.gamepad.invert_left 1`: sleep at the home, wake with Power, press L1 at once: the stick inverts, and `session.log` shows both `request: perf:` and `request: pad-shell` (set it back to 0 after). Two buttons with different commands, both pressed right after a wake: two `button action's command started` lines. A game with no picture yet, hold to quit: the home returns. Docked and asleep over a game, press a pad button: the screen lights. Browser, Select + A: the cursor mode banner shows.
- [ ] **A button press after a flick (R-505, Android and Linux).** Minima, a long game list: flick, then at once Down or R1. The highlight moves for the press and stops. DSi theme, one screen: the same with Left/Right on the cards. DSi theme, two screens: flick the cards, press Right at once: one card on from the card in front, and it stays; just after boot tap a game while "Booting up..." shows, then flick: the tapped game starts, or none. ES-DE: flick a game list, press R1: the next system's list stays on its first game. ES-DE beside a monitor: flick the panel's list, press Down or Right: it stops. ES-DE grid, last row: drag up a row, back down just past the start, hold, lift: one row up, the list still open. Wi-Fi list: flick, press Down: it stops.
- [ ] **Damaged sound in an .avi film (R-506, Android and Linux; more of R-273).** An Xvid .avi with AC-3 sound and about 1 MB zeroed in the middle: play through it: silence, then sound in step with the picture. Seek into the hole: the same. The 1 MB overwritten with random bytes: play through it, then Resume or seek into it: silence with perhaps short noises, then sound in step. The intact film: play, seek, switch tracks: as before.
- [ ] **Nano's switches straight after a Full install (R-507, Android).** Finish the wizard without a restart: switch Wi-Fi and Bluetooth off and on and search for a controller. Each acts at once, and hakuX and Joey64 list their games. On the build PC, during a compile: `scripts/build_144.sh --system-only` from another worktree stops with "another compile is using"; after a compile cut off during ninja, a run with `THIMSY_AOSP_NINJA_ONLY=1` says "running ninja on the existing build plan".
- [ ] **Importing the ROMs folder twice (R-508, Android and Linux).** A .cmd game in ROMs/trs-80, import the ROMs folder twice in Game Systems: one Tandy TRS-80, nothing new the second time. With `trs_80` saved by an older build: update, import again: no new copy; games, artwork, favourites and settings are still there and the ES-DE theme shows the TRS-80 logo; Add System > Tandy TRS-80 there gives a second system without games until a folder is chosen, and with a card in use both are still listed after a restart. With copies present, delete all but `trs_80_2`, import again: no new system. A custom system with ROMs/c64 and ROMs/zx81 and no Commodore 64 system, import: a Commodore 64 system appears.
- [ ] **Turning Multi-Volume on and off (R-509, Linux).** Multi-Volume on, headphones at 20, the speaker much louder: turn it off: no change is heard, Volume Up gives one small step. Speaker at 60 with an older level of its own of 30: turn it on: no change, Volume Up gives one small step. EQ and Multi-Volume off, plug in headphones, turn Multi-Volume on: no change is heard. Multi-Volume on, plug and unplug headphones: each output's own level comes back.
- [ ] **The function button pressed again as the CPU Quick Menu opens (R-510, Android and Linux).** CPU Quick Menu setting on, in a game. Android: double-tap the function button quickly, several times: the menu stays, one more tap closes it. RG ARC-D: tap F, press F again at once and let go after the menu appears: it stays, the next tap closes it; the same with the second press held: Nano's home after 2 s.
- [ ] **Subtitles and sound of films (R-511, Android and Linux).** Linux: a .mkv over 2 GB with two SRT tracks opens in seconds, lists each once, and the text comes after "Loading subtitles...". Both: choose a second subtitle while the first loads: its text comes. A .mkv made by mkvmerge with SRT and ASS: readable text. A .webm or .mkv with WebVTT: a "(VTT)" row with text. One written as a stream (`mkvmerge` cannot; `ffmpeg ... -f matroska - > film.mkv` does): subtitles still come late in the film. A WebVTT line `&gt;&gt; Rock &amp; Roll`, in a film and in a .vtt beside one, shows `>> Rock & Roll`. Linux: a later part of a split .mkv (`mkvmerge --link`) with SRT and chapters: both match the picture. An MP4 with several text tracks: note how long it takes to open (over 30 s it would not open at all); Back during "Opening" returns soon. A .3gp clip with AMR sound has sound, and after a rescan its Audio Codec is 3GPP. Motion JPEG and DivX 3 .avi after a rescan: "MJPEG", "MSMPEG4V3".
- [ ] **The level at the start with Multi-Volume on (R-513, Linux).** Speaker 80, headphones 20. Power off on the speaker, put the headphones in, start: 20 from the first sound, never louder. Power off with the headphones in, pull them out, start: the speaker plays at 80 and Volume Up gives one small step. After a start `cat /run/thimsy/props/sys.thimsy.audio.restore` is empty and `amixer -c 1` shows Master above 0. Multi-Volume off: power off and start: the level is as before.
- [ ] **Two controllers and the hotkeys (R-463 and R-484, Android).** Hotkey Combo on L3 + R3, Controller Enable off, Merge Controllers on, a RetroArch game. Connect controller A, then controller B. The handheld's own buttons and A: L3 + R3 + R1 saves, the function button opens the Quick Menu, Back held 3 s returns to Nano. B: L3 + R3 + R1 saves nothing and the game gets the buttons; its Home button does nothing; its Back is one plain Back as it is let go, however long it was held. A holds L3 + R3, B taps L1: no state loads and the game gets B's L1. A holds L3 + R3 for 3 s while B keeps pressing buttons: the game quits; the same when B held a button first. A is switched off: B still has no hotkeys. A is switched on again: A has them, B has not. B moves in Nano's menus all the time. Again with A connected before Controller Enable is switched off and B after it: the same. Merge Controllers off: only the handheld's own buttons have the hotkeys. Controller Enable on: L3 + R3 + L2/R2 still rewinds and fast forwards. During the "Quick Resuming..." splash B holds Back for 3 s: it still resumes; the handheld holds Back while B taps it: the menu comes. With a pop-up up, hold the function button while B presses A, let go: the Quick Menu opens.
- [ ] **Hardware decoding after a bad file (R-462, RG ARC-D, Linux).** Play a yuv444p H.264 mp4 three times, then a normal snap: the log says "not 4:2:0 has no hardware decoder", then hardware for the snap. Play a .ts with lost packets three times, then a normal H.264 video: the log says "the file is damaged, hardware stays in use", and the normal video uses hardware. Then check 6 of `docs/linux/video-decode.md` (many videos in a row): none stalls for two seconds.
- [ ] **Battery empty and asleep (R-461, RG ARC, Linux).** On battery with the gauge at 0 %: tap Power during "Battery low: 0% left", wait more than 8 minutes, wake it. If the level now reads above 0 %, the device stays on and the session's log says "the battery is not empty after all"; if it still reads 0 %, it powers off within 3 s.
- [ ] **YabaSanshiro 2's pad map edited by hand (R-461, Linux).** Swap A and B in `/storage/.config/yabasanshiro2/keymap_v2.json` and leave a comma before the closing brace: the game plays the defaults, the Button Map shows the defaults with its note, and the file is unchanged. The same swap without the comma: both show the swap.
- [ ] **Axis to Button on a stick (R-459, Android).** Left Stick X to A at Light: nudge the stick and let go: A is not held; it presses about halfway to the right, never to the left. At Standard it presses near the end of the way. D-Pad X to A at Light, on a pad whose d-pad is an axis: right presses A, left and rest do not. Left Trigger to A at Light: as before.
- [ ] **Set via Internet on a slow network (R-460, Linux).** A router that hands out a dead first DNS server and a working second: Date and Time > Set via Internet waits, then says that the date and time have been set, and never "could not be set" just before the clock changes. Wi-Fi on without Internet: the failure text comes after about 20 s, the animation stays smooth and B leaves the page at once.
- [ ] **An unplug seen by the player (R-458).** Below 95 %, on the charger for more than 20 s. RG ARC with a monitor on HDMI and a game running: sleep, pull the charger, tap Power, tap again within 10 s: the screen stays dark and the game stays stopped. The same without touching Power: the screen comes on about 10 s after the unplug. RG ARC without HDMI, Wi-Fi on, after one earlier sleep and wake: sleep, pull the charger, tap Power about 1 s later, tap again a little over 1 s after the screen lights: it stays dark (needs the charger to wake the device, still an open check). Cube: screen off, pull the charger, Power on, Power off within 10 s: the screen stays off, and `dumpsys power | grep mGammaosPlugWake` shows waiting=false; without touching Power it comes on after about 10 s.
- [ ] **A second combo for the same buttons (R-456, Android and Linux).** Button Combo Map: add L1 + R1 = Guide, then L1 + R1 = L3: one row is listed and the pair gives L3. Add R1 + L1 = Select: it replaces that row. Axis to Button: add Left Trigger to L1 at Light, then at Standard: one row (80%), and a half pull no longer presses L1; then "Standard, keep axis": the game also gets the trigger.
- [ ] **Full-range videos (R-455, Cube, Android).** Play a full-range phone clip (ffprobe says yuvj420p or pc) beside the same file on a PC: the same shadows, highlights and colours. `logcat -s nanovideo` shows "decoder output ... color-range 1 ... full 1, yuv path 1"; color-range 0 or 2 there means the decoder does not say it, and the fix needs another source. An ordinary clip looks as in the last build, with "full 0". The full-range clip as the video wallpaper has the player's colours.
- [ ] **Apps from the Control Center (R-454, RG DS).** Change Swap Top and Bottom for DS, open WatermelonDS from the Control Center and start a game in it: the screens are swapped. Clear Data on SeedlessDS, open it from there, start a game: save, load and fast forward work. Over a game tap a dual-stack app: the game stays until the app opens, then the controller and the Quick Menu work in it; then an ordinary app over it takes the top screen and the controller. Tap an emulator while its files move to the card: it does not start and the reason shows.
- [ ] **Apps on the second screen (R-454, Cube in Dual Screen).** An emulator beside a running game opens, stays open, and the game goes on. Two apps picked quickly: the second stays in front. After a cold boot open app A there, at once app B (once more with Android Settings as B), then start a game: only the last app is there, the game starts, and logcat has no Nano crash.
- [ ] **Launches and the card (R-454, Android, emulator files on the card).** Put in a card new to the device, open a browser within seconds, and once the settings sync has ended open RetroArch from the Control Center or the Quick Menu: it starts; back at the home the adoption finishes. With card A adopted put in card B, answer Not Now and reboot: the first game starts without "Waiting for the microSD card...". With the adopted card in, reboot and start a game at once: it still waits for the card, then starts with its settings.
- [ ] **The Windows installer on two screens (R-453, Windows).** Drag it from a 100 % screen to a 1920x1080 one at 150 %, once by the left and once by the right half of the title bar: it does not jump between the screens, and on release Back and Next show above the taskbar. By the right half, let go as soon as it grows: it settles on the 150 % screen. Open at 1920x1080, raise the scaling to 150 %, then 200 %: Back and Next stay visible. The same maximised: it stays maximised. Snapped to a side during the drag: it stays snapped.
- [ ] **The message card (R-452, Android and Linux).** On a 480-line device in DSi, Minima, the ES-DE menus and the photo grid press Y or change a setting: the text fills its card and sits in its middle. The same at the largest Font Size with a long message: it stays on the screen and scrolls inside the card.
- [ ] **Video wallpapers (R-452, an A133P device, then the Cube).** Video Wallpaper: rest on several videos in turn; each preview plays and the menu never stands still. Choose one and leave at once: it is the wallpaper within a few seconds. Different video wallpapers in XMB and DSi: change Home Theme both ways, the right one plays without a restart; once more with a picture in one and none in the other. Play a film and close it ten times, then open another straight after closing one: the wallpaper returns each time and the film opens. On the Cube previews start as fast as before.
- [ ] **Keys behind a dark screen (R-451, RG ARC).** During a scrape at the home tap Power, wait 2 s, then hold Power for 1 s: the screen lights during the hold, no Power menu opens, and it stays on after the release. The same over a game: the game goes on and no Quick Menu opens. During a scrape with the screen off press Volume Up five times, then wake: the volume is as it was. With music playing the volume changes and the screen stays dark.
- [ ] **The volume bar (CU-VOLUME-BAR, RG ARC-D).** In a RetroArch game and in Joey64, before anything else has shown over
  the game, press Volume Down a few times: the white part gets shorter at each press, the rest of the bar is dim, and the
  percentage can be read. The same with the function button held, for brightness. At the home hold Volume Up: the bar goes to
  100 % with the sound; hold Volume Down: to 0 %.
- [ ] **A notice while a game loads (R-451, RG ARC).** Start a game that needs seconds until its first picture and press Volume just before it: the bar appears with the picture.
- [ ] **Radio and TV while Wi-Fi is off and on (R-450, Android and Linux).** A film from an HLS list with an end: Wi-Fi off for 30 s and on again: it goes on at the same place, nothing skipped. Off for 5 minutes: it ends with "Stream unavailable", without a jump in the story first. A live HLS channel, off for 20 s: it plays on. An MP3 and an AAC station on Android, off for 30 s and for 90 s, once with the menu closed: sound returns by itself. Back while Wi-Fi is off: the player closes at once.
- [ ] **A radio station behind a playlist without its ending (R-450, Android and Linux).** Put an address in the radio list that answers with a playlist but does not end in .pls, .m3u or .m3u8 (a directory's address, or one that is sent on to an HLS list): the station plays. An ordinary MP3 and an Ogg station still play.
- [ ] **Radio and TV (R-397, Android and Linux).** A direct .ts channel plays for more than a minute. A channel paused for ten minutes: the free space holds and playback goes on; with a channel whose sound is a playlist of its own, Play shows "Connecting..." and then both are in step. An Ogg station plays through a song change. A redirected channel and a fragmented MP4 channel play on Android. A dead station shows its message quickly. An MP4 with its index at the end: under 64 MiB it plays on Android, over 64 MiB it is refused at once.
- [ ] **hakuX's games folders (R-396, Android).** Set the Xbox system to `Games/Xbox` only and start a game: it starts, without hakuX's setup. Games in `<card>/xbox`: hakuX lists them, also after the card was out and back. Change a hakuX setting, close it, restart the device: the setting stays. Give Xbox only `Documents/Xbox`, pick another folder in hakuX, then start a game from Nano: does it start?
- [ ] **Night Light and DC Dimming on the RG ARC (R-394, Linux).** The nine checks at the end of `linux/docs/display-colour.md`. Above all: DC Dimming at the lowest brightness gives no bright flash (film it in slow motion); in Safe Mode a game's brightness still goes all the way up; Power within half a second of a brightness step in a game leaves the screen dark; on HDMI the DC Dimming row is not listed.
- [ ] **Mouse Mode's new controls (R-393, Linux).** In a game that takes a mouse: B clicks and drags, X right-clicks, A is Back (note which games react), Y held speeds the pointer up. The Quick Menu, a hotkey and Select + R1 still work. With a Custom Button Action that makes L1 tap Start, L1 gives the game Start.
- [ ] **A lost connection in the installer (R-391, any PC, no handheld).** During the package download turn Wi-Fi off for 30 s: it goes on by itself from the same place. Off for 3 minutes: it ends with a message about the connection, and starting the build again goes on from there.
- [ ] **A port's name after its first launch (R-390, Linux, library on a card, ES-DE look).** Install a port with a description, start it, close it: name and description still show, and its play count is 1.
- [ ] **A card swapped in a USB reader (R-389, Linux PC with the installer, two spare cards of the same size).** Check and tick with card A, swap in card B, press Write: it is refused and B is unchanged. Then check and write B without touching it: it succeeds.
- [ ] **Arabic and Hebrew lines (R-388, both builds).** Hebrew, then Arabic: the storage line, the battery warning, the white balance rows and a "(USA)" game name read right, with both brackets and the percent sign in place. Hebrew: tap the button hints in a footer; type "Zelda שלום" on the keyboard and move the caret; ES-DE theme, Information of a game with a Hebrew name in a Latin-named folder reads "Folder/name.zip [SYSTEM]" from the left. Scroll the language picker across both.
- [ ] **Requests during a wake or a mount (R-387, Linux, Wi-Fi on).** Sleep at the home, wake, start a game within a second: `sys.thimsy.perf.mode` is the player's mode. Press Power twice within a second at the home: the screen stays on. Drag the volume while a card mounts, then start a game: the level holds.
- [ ] **The CPU Quick Menu (R-386, RG Cube and RG ARC-D).** On the Cube in German, Power Off and Restart show the whole warning. On the ARC-D the menu is upright and the selected row, and No or Yes, are red (#CA1B22), not blue (blue: red and blue are swapped on that panel). In Arabic and Thai the tops and tails of the letters are not cut.
- [ ] **Controllers of parked apps (R-385, Linux, Keep Running on).** Park four emulators, the last one with two controllers, play another game and go back: player 2 still works.
- [ ] **The RG ARC's colour table (R-383).** `modetest -p` lists `GAMMA_LUT` and no `CTM` for the panel's CRTC. Night Light, Colour Calibration and DC Dimming Emulation are now offered there: work through the nine checks at the end of `linux/docs/display-colour.md`. If the picture blinks too much at a change, set `panels.gamma_table` to false in the device's file, which takes the rows away again.
- [ ] **Wi-Fi: a changed password and a hidden network (R-382, Linux and Android).** Change Password on the connected network with a wrong one: "Wrong password", and it is asked for again; with the right one it connects. Join a hidden network with Enter Manually, the password wrong the first time, then right: it connects, and connects again after a restart. On Android the same two; Nano gives Android no word that the network is hidden, so it may not be found there.
- [ ] **An empty battery on a weak charger (R-381, RG ARC).** In a heavy game on a computer's port, down to 0 %: the notice, the game saved, the power off. The same with a strong charger plugged in during the notice: it stays on. Plugged in, the bolt shows within about 8 s. At the lowest brightness the picture can still be seen.
- [ ] **The RG ARC's buttons and motor (R-379, Linux, first start).** All 17 buttons reach a game, and the home key opens the Quick Menu. A game's rumble works; with PWM Intensity at 128, does a long rumble only get weaker, or does it pulse once a second? If it pulses, the device tree's PWM period of 1 s should become 1 ms, as ROCKNIX has it.
- [ ] **The installer's backup notice (R-378, RG Cube).** After a normal full install the Done page shows no "The backup can't restore everything" notice.
- [ ] **A controller's battery (R-377, Linux).** With a DualSense connected by Bluetooth the status bar and the Control Center still show the handheld's own charge (every device; a Snapdragon one matters most).
- [ ] **Saving on an ext4 card chowned on a PC (R-375, Linux).** `sudo chown 1000:0` the card's top folder on a PC; let Nano or File Transfer make a game's folder on it; a game saves there, and the save is still there after a restart.
- [ ] **Mouse Mode and the Quick Menu (R-374, Linux).** In a game, hold Select + R1 for 3 s inside the Quick Menu and close it: the game keeps its controls. Close the menu with both still held: Mouse Mode does not switch. In Mouse Mode a slight tilt of the left stick moves the pointer at once, and the right stick's scroll speed feels right.
- [ ] **A global shader from the first frame (R-373, Linux).** With a shader on, start RetroArch, a port and a standalone emulator ten times each: the shader shows within a second or two every time. In a game choose a preset that fails, then Off: the Quick Menu stays quick.
- [ ] **The home's picture format and a monitor plugged in again (R-372, Linux, RG ARC-D).** `modetest -p` lists AB24 for the panel's primary plane. Plug a monitor in and out several times from the home: the home comes back each time. If the home is black, look in Nano's log for "refused by the flip and by SETCRTC".
- [ ] **A layout changed in SeedlessDS stays (R-371, Android and Linux).** Start DS game B, move a screen in SeedlessDS, then in Nano set game A's Swap Top and Bottom to Off, On and System Default, and start B: the moved screen stays. Start A: it has the system's layout.
- [ ] **A second monitor with no resolution up to 1920x1080 (R-370, Linux, RG ARC-D or ARC-S, Dual Screen, built-in screen as the main one).** Plug in one that offers only its own size, such as a portable 2560x1600 or upright 1080x1920 screen: it shows Nano's second screen at that size.
- [ ] **Built-in screen as the main one, in safe mode (R-369, Linux, RG ARC-D with a monitor, Dual Screen).** Keep the built-in screen as Main Screen, start in safe mode: a RetroArch game and a port come up on the built-in screen, upright.
- [ ] **Main Screen with full storage (R-369, same setup).** Fill the storage, try the built-in screen and answer Keep: an error shows and the monitor is the main screen again.
- [ ] **A copy over USB while the session restarts (review of `Usb.cpp`, Linux, RG ARC-D or ARC-S).** Restart `thimsy-session` during a long copy from a computer: the copy goes on and the file is whole.
- [ ] **The ScreenScraper key in a later build (R-365, Linux).** Build without the credentials file, then with it on the same tree with ccache kept: ScreenScraper finds a game on the second image.
- [ ] **N64 for two players in M64Plus FZ (R-363, Android).** With M64Plus FZ already set up by Nano and its player settings untouched: Universal Hotkeys off, delete the "Thimsy" profile in the app and close it, start a 2-player N64 game from Nano with two controllers. `controller.cfg` has `[Thimsy]` again and both play.
- [ ] **Saving the first-start profile on a card (R-362, installer).** Linux PC, a fresh ARC card with its data partition mounted, Save profile as a normal user: "Writing the card failed", with "Permission denied" in the details.
- [ ] **Wireless Debugging and a second network (R-361, Linux).** Turn it on, then join another Wi-Fi network before answering: the question names the new network, and SSH is refused until it is allowed.
- [ ] **The second screen's last picture (R-360, Linux).** RG DS: in a game with the Control Center on the bottom panel, open the Quick Menu, switch Control Center off, close the menu: the bottom panel goes black within about half a second. RG ARC-D with a monitor in Dual Screen: close the Quick Menu over a game: its last picture stays, not an older one.
- [ ] **A damaged file of renamed games (R-359).** Put garbage in names.json, restart, rename a game: it saves, and the damaged file is beside the new one. The same with the ES-DE folder on the card. With a damaged internal names.json, Move ES-DE to microSD goes through.
- [ ] **Long IPTV and radio addresses (R-358).** Android and Linux: enter an IPTV address of more than 150 characters: the channels load, also after a restart and over a game. Open the row again: the keyboard shows the whole address. Clear it: the standard list returns and `/data/system/nano_iptv.address` is gone. The same for radio. Linux: `thimsy-prop list` and the logs show no login.
- [ ] **A menu over a turned game without a free plane (R-356, Linux, RG ARC-D).** Pause setting off, `THIMSY_MENU_PATH=c`, a port with its own SDL. With the shader off, then on: the Quick Menu is upright, fills the panel and is not shaded. Change the orientation with the menu up: it stays, upright. Any device, with a very heavy custom preset: the menu still appears.
- [ ] **Bluetooth's start (R-355, Linux).** RG ARC-D: turn Bluetooth on. `boot.log` says "D-Bus and bluetoothd started" and `/run/thimsy/log/bluetoothd.log` has bluetoothd's own lines.
- [ ] **CPU Quick Menu over Android's Settings (R-354, Android).** With the CPU Quick Menu setting on, open Android's Settings from Nano, call the menu, choose Resume: Settings come back, not Nano's home.
- [ ] **The icon picker (R-353).** 640x480: two rows sit above the name. Open it for a system whose icon is far down the list: it is visible and highlighted. Filter with Y: the highlight stays on its icon or goes to the first match. Import two pictures in turn for one system: the second shows in the home and in the Quick Menu, with no black or wrong icons.
- [ ] **Thai, Greek and Arabic typing (R-352).** Thai with the pad and by touch: ข้าว, โทรศัพท์ and ผู้เล่น with Shift on the digits. RG DS bottom screen: tap e, then hold e and choose é; type fast with two thumbs, no letter lost or doubled; Greek καλημέρα by holding ε for έ; Arabic أنا and إلى with Shift.
- [ ] **Bluetooth off during a pairing (R-350, Linux).** Register a pad, hold Home while "Registering..." shows, turn Bluetooth off and on, then Register again: the new pairing starts at once.
- [ ] **AC-3 game videos in a row (R-351, Android, ES-DE home).** Several games whose videos have AC-3 sound: move quickly between them for a minute: no burst of noise.
- [ ] **LED Brightness in Follow Screen (R-345, Cube).** Follow Screen, Scale with Brightness on, LED Brightness from 255 to 30: do the LEDs get darker? The first Linux device with stick LEDs: Follow Screen, Sampling FPS 60, Fade on, a video playing: the LEDs follow without stopping.
- [ ] **Mouse Mode on the RG ARC (R-346).** With a two-stick controller merged, in a game that takes a mouse: the left stick moves the pointer, the right only scrolls, the ARC's d-pad moves the pointer; the bottom button clicks, the top one right-clicks, the left one held speeds the pointer up, and L1, R1, L2, R2 and Start do nothing in the game. Without a controller and with D-Pad to Analog on: the d-pad still moves the pointer; in the browser it goes from link to link, and moves the cursor after Select + A; with Mouse Mode off the game gets the left stick.
- [ ] **Monitor modes (R-348, Linux).** Plug in a TV that is in standby, then turn it on: the home shows the TV's own resolution, not 1024x768. Dual Screen with the built-in screen as the main one and the monitor plugged in: Forget Monitor Resolutions blanks neither screen.
- [ ] **L2/R2 held outside the menu (R-349, Android, default virtual pad).** Hold R2 and move the stick for a minute in a game, open the Quick Menu, let go of R2: the highlight does not jump, and the next R2 pull pages once. End a game with R2 held and let go at the home: the list stays. Quick Resume with a RetroArch game that uses R2, held from before the preview appears: the game reacts as R2 moves and stops when it is let go. Controller Enable off, Xbox pad over Bluetooth: do L2/R2 page the menus?
- [ ] **The app keyboard, one asker at a time (R-343).** Linux browser: open the address prompt while a page with an autofocus field loads: the text goes only to the address. Cancel the prompt and tap the page's field: the keyboard opens. A login's password field shows dots. After typing, cancelling, and quitting a game with the keyboard up, no `nano_osk_*.txt` is left in `/run/thimsy/osk`. Android: a field that already holds text still opens with it.
- [ ] **Safe Mode on a turned panel (R-344, RG ARC-D or ARC-S).** Quick Menu > Power > Safe Mode, then start PPSSPP and the browser: both are upright.
- [ ] **Time Zone and System Language left open (R-341).** Over a game: open Time Zone, move the highlight, close the menu with a power hold, reopen: the Quick Menu shows and the zone is unchanged. The same with System Language. ES-DE theme: hold Back 3 s on each page: the home shows and nothing changed. First setup: the globe fades out after the time zone step and installing completes.
- [ ] **Resume over a home that crashed (R-342, Android).** At Nano's home after a game: `kill -SEGV` the overlay, then press Resume in the CPU Quick Menu at once: the home comes within seconds and the menu does not reopen.
- [ ] **A card that scraped less often (R-338).** Scrape twice on device B and once on device A with ES-DE on its card. Put A's card in B and choose Move ES-DE to microSD: A's titles and covers stay, and B's covers show.
- [ ] **The Quick Menu right after "SeedlessDS Menu" (R-339, Linux).** Quick Menu > SeedlessDS Menu, press the function button at once: the menu that comes up answers the pad.
- [ ] **Wi-Fi turned on from the empty list (R-340).** With Bluetooth on, turn Wi-Fi on in the setup wizard or from the empty network list: "Wi-Fi is off" does not come back. Linux: freeze bluetoothd (`kill -STOP`): the icon stays for two looks, then goes grey; starting a game meanwhile takes no longer than usual.
- [ ] **A new IPTV address reaches the menu over a game (R-335).** Open IPTV over a game, set another playlist address at home, start a game and open IPTV again: the new list shows. A channel on a home relay (`http://<pc>:8088/https://www.youtube.com/...`) is listed; plain YouTube links are not.
- [ ] **A video that changes its size (R-336, Linux).** With `persist.thimsy.video.hwdec=off`, play a channel or .ts that changes resolution: the picture follows at the new size. A camera's Motion JPEG file (.mov or .avi) and a black-and-white HEVC file show true black.
- [ ] **A controller plugged in during a game (R-333, Linux).** Start with a USB controller plugged in, then unplug it and plug it in again in a game: the game lists only Thimsy's controllers.
- [ ] **A global shader costs no wake-ups (R-334, Linux).** Shader on, game running, menu closed, Black Frame Insertion and Follow Screen off: `voluntary_ctxt_switches` of the hook's thread rises by about 1 a second at most. In the Quick Menu over a paused game a shader's slider is as smooth as before, and a new preset appears by itself.
- [ ] **GammaShader made again during a game (R-334, Linux).** Delete it over File Transfer, then change a custom preset's slider: the picture follows within about a second.
- [ ] **Power Off and Restart are quick (CU-SHUTDOWN, Linux).** RG ARC-D, release image, at home without a game, Wi-Fi on: Power Off from the menu. "Shutting down..." shows at once, the screen is dark within 2 s, and the power light goes out soon after (note the time). Start: `boot.log` has "last shutdown:" with each step; a program named "killed" there, or a step over 0.5 s, is the next thing to look at. Again with Restart, with Syncthing on, with a Bluetooth controller connected, and by holding Power for 7 s. Restore Default Settings says "Restarting...".
- [ ] **A quicker restart (CU-SHUTDOWN-9 to 14, Linux).** RG ARC-D, at home without a game: ten restarts with Wi-Fi on, five with it off, one while Wi-Fi is still connecting. In each `boot.log` "last shutdown:" has no "killed", "programs" is under 0.7 s, "swap" under 0.05 s, and the time in brackets under 0.8 s. The saved networks are still there. Change the volume and restart at once, 20 times: the level is kept.
- [ ] **A swap file still goes at a shutdown (CU-SHUTDOWN-10, Linux).** Where the card may hold a swap file: restart with a file in use (`/run/thimsy-swap/state`), and again with none made. Both times the games drive has no `.thimsy-swap` folder in a PC and is not marked as in use, and the kernel log has no "stays mounted".
- [ ] **The start without the lease test (CU-RESTART-6, Linux).** RG ARC-D, ten restarts, against the build before: `session.log` has "display leases: not tried yet" and no "leased and revoked"; note the kernel's time of Nano's first picture in both. The first picture is there each time, on a lit screen, with brightness, volume and buttons right.
- [ ] **Dual Screen before any game (CU-RESTART-6, Linux).** (a) Right after a start with a monitor in: External Display offers Dual Screen; choose it: both screens light. (b) Restart with the monitor in: both screens light at the start. (c) Then the first PPSSPP game: it is on the main screen and the Quick Menu on the other, and `getprop sys.thimsy.display.leases` says 1. (d) Without a monitor, the first game after a start takes no longer than before.
- [ ] **A shutdown loses nothing (CU-SHUTDOWN, Linux).** Power Off from the Quick Menu over a RetroArch game and a PPSSPP game: the notice shows over the game, and the save is there after the start. Change the volume and a setting right before Power Off: both are kept. After ten of them `dmesg` never says "recovery complete" for the data partition, and Windows finds no error on the games drive.
- [ ] **Another game while the card is busy (R-330, Linux).** RG ARC: during a large copy to the card, save in a RetroArch game, start another game from the Quick Menu, then open the first again: the save is there. The same with PPSSPP.
- [ ] **Restore Default Settings on a full data partition (R-331, Linux).** Fill the data partition, then Restore Default Settings, Yes: it restarts into the setup wizard, and the games are still there.
- [ ] **File Transfer after a start with the cable in (R-332, Cube).** USB debugging off, PC cable in, restart: the log shows "MTP host kept" (today probably "MTP host bind failed"). Leave it idle for 40 minutes or more: Explorer still browses, and a copy still works.
- [ ] **Wired Connection in the setup (merge of linux-next, Linux).** A USB Ethernet adapter with its cable in: Internet Connection Settings offers Wired Connection, and its test passes with Wi-Fi off.
- [ ] **A scrape that loses its connection (merge of linux-next).** Turn Wi-Fi off during the pictures, and again during the videos: the message names the missing connection. A full card names the card instead.
- [ ] **The DSi home's Menu Music (R-329).** DSi home, Menu Music on: wake the device and press power again at once: silence, and it goes to sleep. Leave a game and start another at once: no menu music over it. A cold start into the DSi home: the music starts and loops. RG DS, Menu Music off: switch from PS3 to DSi during the start: the menu sounds still play.
- [ ] **ES-DE folder on a card being checked (R-328).** The ES-DE folder on a large card, a second drive with its own ES-DE folder in: pull the card and put it back so that its check takes over 10 s. Favourites and titles stay the card's. Android, with a card that fails its check: `ls -d /storage/* /mnt/media_rw/*` before and after pulling it.
- [ ] **Dolphin's replace cut off (R-326).** Android, a device with upstream's Dolphin and saves that may be lost: cut the power during "Replacing Dolphin", start, play and save, then switch between Nano and Android mode. The newest saves are live, or in `/data/thimsy_replace/org.dolphinemu.dolphinemu.new-<time>`. The same with the saves moved to the card: the links are back.
- [ ] **Browser with a controller (R-325).** Linux, RG ARC with a two-stick controller, Browser: the right stick moves the pointer, the left scrolls. On a device with sticks and L3 + R3 as the combo: L3, half a second later R3, then L3 again with R3 held: no tab closes; Select held into the combo, then L1: the previous tab. Hold B on a page with history: does it go back once, or several times?
- [ ] **System Update with the wrong file (R-324).** Linux, RG ARC-D: choose an RG ARC-S update file: it says the file is for another device, with no confirm. While an update is being written, end Nano over SSH. Choose a different file: refused. Choose the same file: its progress shows.
- [ ] **DS app's version, ScummVM's list (R-321).** Android: reinstall SeedlessDS and start a DS game from the home: it starts promptly, the log has "ds layouts: com.seedlessds.app written" or "unchanged", and `/data/system/nano_ds_versions.txt` has its line with 111. Uninstall ScummVM on an unlocked device: its games leave the list within a minute.
- [ ] **The glitter and the wave (R-322).** Linux handheld, PS3 menu with the wave: the glitter rises and falls with the wave. RG DS, both screens on the wave: the same motion on both, no stutter. Music player's Waves over another wallpaper, closed and opened again: the glitter fades out and comes back.
- [ ] **Station and channel lists (R-323).** Internet Radio and IPTV with a saved list that is due, on a Wi-Fi with a login page: the list stays, and is new after signing in. Start a game while a list loads (Linux): it starts normally. A wrong list address: the old list stays and a message says so. A radio list of 200 bare addresses on one server: the second and the last part each show their own stations.
- [ ] **Full battery on the charger (R-319).** Linux, RG ARC-D or ARC-S: leave it at 100 % on the charger for 10 minutes. The charging mark stays. Note `status` and `current_avg` in `/sys/class/power_supply/battery`. On an RG DS, once it has an image: the Control Center's watts are not 0.0.
- [ ] **First Quick Menu on a monitor (R-320).** Linux: on a 1440p monitor on Auto, and on a 1080p TV with Output Resolution 1280x720, open and close the Quick Menu in a RetroArch game, then in PPSSPP. It is sharp the first time and opens again at once; the log does not say "laying out again". SeedlessDS on the 1440p monitor fills the screen.
- [ ] **Cropped shaders in RetroArch (R-317).** Linux, RG ARC-D or ARC-S, Aspect Ratio Full, `thimsy_4_3_cropped.glslp`: upright, round circles, edges slightly cropped. Repeat docked. Then a
  vertical arcade game docked, on both builds: is it squashed? (Suspected from reading, not shown.) Connect a pad during a RetroArch game: it works within a second.
- [ ] **The DSi look's status bar icons (R-316).** Light theme, no music playing, Bluetooth off: the note and the Bluetooth icon are an even light grey, with no darker outline.
- [ ] **Button labels of a player's own list (R-315).** Label a game from an added folder in Game Options, Quick Resume into it: the map shows the label. Add one there: Game Options shows both and
  resets both. Label it again, move the ROM to its system's folder: Game Options still shows the labels.
- [ ] **Internet Radio after the router restarts (R-314).** Linux: play a station and restart the router. Sound returns, or the station ends, within about 3 minutes.
- [ ] **Downloads with the wrong time.** Linux, network time off and the year 1970: note what the theme downloader, IPTV and Internet Radio say. With the right time the theme downloader's list loads.
- [ ] **The GPU Lock Test's log (R-313, with R-137).** Build the app from `refactoring`. `probe`, then `hang`: if the picture stops, logcat goes on with "held in frame", and "a real lock" from 30 s.
  With `hang` running, plug in a monitor: the mode goes on.
- [ ] **Forget Monitor Resolutions without the monitor (R-312).** Linux with a TV: keep 1280 x 720, power off, unplug, start, choose Forget Monitor Resolutions ("Monitor resolutions
  forgotten"), plug in: the TV runs at Auto.
- [ ] **A partition named like the card's own (R-311).** Linux, a card without anything to lose. On a PC add an ext4 partition numbered 10 and named `data`, then start the device: the settings
  are unchanged, the new partition is still empty, and the kernel log says "2 partitions named data on ...; using ...p4".
- [ ] **Pairing on Linux (R-309).** Register a keyboard through Receive Registration Request, typing its code slowly after Yes. Back during a registration: nothing is registered. Sleep and wake
  twice quickly with a pad on: it reconnects. Accept a phone, delete it, connect from the phone: refused.
- [ ] **Speaker Only follows a running game.** Linux, EQ on, Speaker Only on, Preamp -12: during one game dock to a TV, undock, connect Bluetooth headphones, disconnect, plug in wired
  headphones, unplug. Only the handheld's own speaker is quieter.
- [ ] **A song's title and length on Bluetooth (R-307).** Car or headphones with a display. Next ten times: title and length match each time. Next twice quickly skips two songs, and Next still
  works. Two songs without tags, of different length: each name with its own length. A radio station: its name, no length. Linux: the first song after a game shows its title.
- [ ] **Pictures in Photos (R-306).** Linux, with files copied fresh (old thumbnails stay): a 16-bit PNG without gamma information is as bright as on a PC; a WebP with EXIF orientation 6 stands
  upright, as a tile and full screen.
- [ ] **ovz-game with the menu, legacy (R-305).** RK3326 or H700 dev image: `ovz-run ovz-game --legacy --inject-menu 500` prints a `menu: plane ...` line and shows and hides the menu.
- [ ] **Manuals and comics (R-304).** Open a manual, dock, undock, rotate: the page refits sharply. Zoom twice on a large scanned manual on a 1 GB device: no black page. Open and close a large
  `.cb7` quickly several times: the memory returns. Linux: a `.cbz` with an animated GIF page fits the screen; kill `thimsy-pdf-render` while reading and turn the page: it draws.
- [ ] **A copy that hangs twice (R-303).** RG Cube, File Transfer: if a copy hangs and is reset, start it again; if it hangs again within 2 minutes, File Transfer comes back about 2 minutes
  after the first reset, without a replug.
- [ ] **The installer on a Linux PC without libusb (R-302).** With libusb-1.0 not installed (or its file renamed), start an install: spd_dump waits for the device and finds it.
- [ ] **Unplugging a docked, sleeping handheld (R-300).** Linux, docked to a TV on outside power for more than 20 s, battery below 95 %, asleep. Pull the power, and in a second run the whole
  dock: the screen comes on about 10 s later. With the power back within 10 s it stays dark.
- [ ] **ovz-sample (R-301).** Dev image. `ovz-sample kmsg display --secs 60`, Ctrl-C after 5 s: the match count, then NOT FINISHED, and no `cat` or `sleep` left running. On the RK3566,
  `echo 1 >/sys/devices/platform/fde60000.gpu/profiling`, then `ovz-sample engine --comm GAME` during a game: engine lines appear.
- [ ] **An emulator the user installs (R-298).** Linux. Install one from the sample in `mods/emulators/README.md` without making its settings folder: its first game starts, and a save and a
  changed setting are there after a restart. Again with the folder made over SSH first and a file copied in: the save is there after a restart, and `ls -ln` shows 1000:1000.
- [ ] **AYANEO Pocket Air Mini without Button Remap (R-297).** Once there is an image for it: clear Button Remap; the function button and Back still work (from the code they may not).
- [ ] **Saves on FTP and WebDAV shares (R-296).** Linux, with copies of saves only. Overwrite a save and cut Wi-Fi during the send: the old save stays whole. Save in RetroArch from a
  share with Wi-Fi off for 5 s as the game closes: the save arrives. Paste a save over one a running game has open: the pasted one is there after the game ends. Copy a game larger
  than the free data space: refused, and the device stays usable. Save on a full share (btrfs or ZFS with snapshots, if there is one): the old save stays. No `.thimsy-part` file
  stays on the server after normal saves. Nextcloud: save twice, older versions are kept and the trash stays empty.
- [ ] **Button labels stay with their game (R-295).** Two Dreamcast games as `<Game>/disc.gdi`: a label on one does not show on the other. A label on one `EBOOT.PBP` homebrew shows on no
  other. With Scan ROM Subfolders on, label a game in `gbc/Hacks`, Quick Resume into it after a reboot: the label shows. Labels typed on the old build over such a game still show
  after the update. The same game labelled on the device and the card, then Move ES-DE to microSD: `Nano Backup/ES-DE/nano/button_labels.json.internal` exists.
- [ ] **hakuX's folders (R-294).** Android. Pick the card's `Roms/<Xbox folder>` in hakuX, restart: each game shows once. The same with the card's `Roms` itself. An NTFS drive with
  `ROMs/xbox`: hakuX still lists the internal games. After closing a game, clear hakuX's data, tap Open on its App info page, close hakuX, start and close another game, open
  hakuX: it lists the Xbox games.
- [ ] **A dock that comes back without its monitor (R-293).** RG Cube, fresh boot, before any game: sleep docked with a monitor, unplug the dock, wait 15 s, plug it back without the
  monitor, wake, start a game. `getprop sys.gammaos.dock.dpalt` stays `1@...`, there is no `monitor back` line, and the game is on the Cube's screen.
  The help texts of Band 0, Bass Threshold and Mid Threshold wrap cleanly at 640x480.
- [ ] **A monitor beside the running home (R-291).** ARC-D, Linux: Dual Screen on, Main Screen on the built-in screen. Plug a monitor in at the home, then swap it for one with another
  resolution. Each lights within about 2 s at a mode it has.
- [ ] **YabaSanshiro 2's states (R-290).** Linux. Set the clock back a day, press F2 twice, then F4: the last state loads and the folder has no `saving.part`. Fill the data partition and
  press F2: the log says the drive is full and the older states stay. With `auto_state_save=1`, close from the Quick Menu: exactly one new state. Rename the BIOS file: the game does
  not start and `game.log` names the file. With `analog_pad=1`: L2 is L.
- [ ] **The next Android build (R-289).** `scripts/build.sh` passes its check of `SYSTEM_IMG`, ends with "built ..." and the right version, release and commit, and the .pac has its
  own name, not `.pac.partial`.
- [ ] **ROM folders after setup and after an install (R-288).** Android. Fresh install with N64, DS and Saturn games: finish setup, wait a minute, open SeedlessDS and YabaSanshiro 2 from
  Applications first: both list their games. Then play a game, uninstall YabaSanshiro 2 in Nano, install it again from a store without going home, return and open it: Saturn games
  are listed. The same with hakuX and Xbox games. (Back up the emulators' saves first: uninstalling can delete them.)
- [ ] **Bluetooth headphones during a game (R-287).** Linux. Connect them in the middle of a game: the sound moves there and stays. Walk out of range: the speaker plays after 3 to 5 s; walk
  back: the headphones again. Connect a second pair at another volume: it takes the sound at the volume that is set; switch it off: the first plays within about a second, at the
  same set volume. Take a phone call on headphones connected to both: the speaker, then the headphones again. After 3 s of silence, how much of the first sound is lost. Sleep and
  wake with headphones connected. Bluetooth off while playing: no wait of 2 s.
- [ ] **Gamepad Settings on Linux (R-286).** Settings > Gamepad Settings opens, and Controllers lists its rows (it ended Nano before). Put the Disc Swap Button on Top and restart: it is
  still Top.
- [ ] **Captured devices in the lists (R-286).** Android and Linux. Tick a USB keyboard in Devices to Capture, leave, open the list again: it is there, ticked. Untick it: the row stays under
  the cursor, and the keyboard types again. With an Xbox pad as player 1 (Merge Controllers on), Vibration Device lists it, and choosing it sends the rumble there; a player 2 pad
  is not listed.
- [ ] **System Update started after a game (R-285).** Android, with a full backup of what matters. Play a game, return home, start System Update: only the update's own screens show, and their
  buttons work. If the update ends without a restart, the home returns within about 5 s and no CPU Quick Menu opens over it.
  silent or thin. While there, compare the EQ with Android by ear, at a low and a high volume.
- [ ] **A copy over USB, then the card pulled (R-281).** Linux, exFAT card with nothing on it that matters. Copy 200 MB from a computer, unplug at "done", pull the card within 5 s
  and compare the files on a computer. Eject right after unplugging: it succeeds, never "busy". Unplug and power off or sleep at once: the files are whole. Unplug during a
  game: no new stutter.
- [ ] **The installer and a FAT32 or ext4 games drive (R-282).** A spare Linux card. Format its games drive as FAT32 on a PC, add a game, write the card again with the installer: the
  check and the write say that the library is kept, and the game is listed after the start. The same with ext4 made on a Linux PC.
- [ ] **A 768p TV on Linux (R-279).** RG ARC with a 1366x768 TV that also takes 1080p: Auto shows 1366 x 768, sharp and full screen, also after a game. Cut the power within 20 s
  of Nano's start: Auto then gives 1080p, and Output Resolution offers "1366 x 768 at ... Hz (native)"; kept, it stays after a restart. An ultrawide monitor still gets its 16:9 size.
- [ ] **A games drive on FAT32 or ext4 (R-277).** Linux, with a spare card and nothing on it that matters. Format the games drive as FAT32 on a PC, add a game, write the card again
  with the installer, start: the game is still there and listed, Nano says that there are no programs, and Settings > Programs > Get All Back brings them from the update file.
  The same with ext4 made on a Linux PC. (Etcher erases the games: the raw image lies over them. With a `test1g` image it keeps them, and `boot.log` says "keeping it as entry 6".)
- [ ] **Scraping (R-276).** Pull the card in the middle of a scrape: it ends quickly and names the box art folder. Scrape to a card with less than 8 MB free: it says that there is
  not enough space. A wrong ScreenScraper password: it stops after about three games with the login message. Cut the Wi-Fi between a cover and its fan art and scrape again: only
  the missing picture is fetched. A device with 1 GB of RAM, more than 1000 games, videos and manuals on: it finishes. A game without pictures scraped under a wrong title: empty
  Edit Title and scrape the system: it is searched by its file name.
- [ ] **Sounds during the boot (R-275).** RG DS, TrimUI Brick or RG Vita Pro, cold boot. ES-DE theme: the startup sound is heard as the boot screen goes. ES-DE theme with
  Startup Sound off: open the menu at once and keep moving the cursor: heard from the start, with a short gap at most, and the theme's own sounds afterwards. XMB theme: every
  move is heard, and a game has sound afterwards. After a data wipe: early sounds are no louder than later ones. Cube: `cat /proc/asound/card0/id` contains "sprd".
- [ ] **.avi films (R-273).** Android and Linux. An Xvid film over 1 GB at full length, also past the first GB; seek and Resume in step; a film with two sound tracks: switch
  between them; an ordinary .avi starts in step. A still scene of 2 s, 10 s and 20 s: time and subtitles go on, no "Buffering"; seek into it while playing and while paused (its
  own picture shows), then Play; pause inside it. A slide show, one picture every 15 s, with MP3 sound, to its end. Sound that ends a minute early: normal speed. A few KB of the
  sound overwritten in the middle: the picture goes on and the sound comes back in time; after a seek past it there is sound (the same with .mp4). Pause .avi, .ts and .mp4 for
  5 s: in step after. A two-hour recording that was cut off, without an index: it opens, the screen stays on for longer than its timeout, Back and sleep act at once. Linux:
  Xvid with AAC sound, from the start and after a seek. The library shows each .avi's full length after the update. A slow card: no stutter.
- [ ] **An emulator started by a button (R-272).** Linux: assign Launch App > Flycast to a button and start it with two pads: both play, in order. Set PPSSPP's Screen
  Orientation in Applications and start it by the button: it turns. Change it in the Quick Menu and start it again: the change is kept.
- [ ] **One request for one change (R-271).** Linux: change Performance Mode once in the Quick Menu: the session's log shows one `perf:` request, not two. Let the device
  go to sleep by its screen timeout and wake it, ten times: it stays awake each time.
- [ ] **Restore Default Settings (R-269).** Linux at 640x480, in English and in Greek: the whole question and both answers can be seen. Before it, save in PPSSPP and in
  Flycast: the saves are under `/storage/.config/ppsspp` and `/storage/.local/share/flycast`, as the question says. Use a card whose data may be lost.
- [ ] **Sync Now without the Internet (R-269).** Linux: Wi-Fi on, the router without an Internet connection, Sync Now; restore the connection and Sync Now again after
  25 s: the clock is set.
- [ ] **A fixed Wi-Fi address saved twice (R-268).** Linux: set a fixed address in the wizard and save it twice: online both times, and `/run/thimsy/net/active` has no
  `pending=1`. With an empty `wifi/wpa_supplicant.conf`, Wi-Fi off and on: networks are listed. With a router that offers MTU 576, `ip link` still shows 1500.
- [ ] **The installer's Linux card page (R-266).** On a Linux PC, with a real card: the help under image and drive reads in full in a normal window. Check, tick erase,
  mount the card and run Prepare storage: "Erase and write card" stays off until a new check and tick.
- [ ] **A TV plugged in before a second game (R-264).** RG ARC, Linux: keep an app running on the built-in screen, plug in a TV, start another game from the Quick Menu.
  Picture and sound both stay on the handheld; after closing the game, the home is on the TV. Also plug the TV in just as a game starts.
- [ ] **The CPU Quick Menu's warnings (R-263).** With the CPU Quick Menu on: Close, Restart and Power Off show the whole warning in Japanese, and in German, Polish and
  Dutch on a 720x720 screen (RG Cube). With a very long game name the Close dialog shortens the name and keeps the warning.
- [ ] **A USB drive formatted on a Linux PC (R-261).** Linux, ext4, its top folder belonging to root: a game's save works, and on the PC the file belongs to root. With a
  test image made to stop at an error (`errors=remount-ro`): after a restart of `thimsy-session`, `volumes.json` says `fs_error`.
- [ ] **The menu opened while a game saves and ends (R-259).** Linux. Save in a Dreamcast game, Close Game, and open the Quick Menu again at once; the same with an
  N64 game (Joey64) after Back held for 3 s, and once with CPU Quick Menu on. The menu opens, Nano's home follows, and the save is there.
- [ ] **The installer after a crash (R-258).** Windows, device page open, no handheld connected: end the app in Task Manager. `thimsy-installer.exe` is gone within
  about 2 s and the installer's folder can be deleted.
- [ ] **A moving shader after the Quick Menu (R-257).** Linux, a custom preset that uses `OriginalFPS`: open the Quick Menu for ten seconds and close it. The
  motion goes on at its normal speed at once.
- [ ] **Changing the main screen under a busy game (R-255; adds to R-56).** Android, Dual Screen, a heavy Dolphin game on the monitor, touch-only Quick Menu: Main
  Screen > Built-in Screen. The game survives, and the log shows its suspend before "system_server answered the swap".
- [ ] **Button Map names in other languages (R-253).** German, a Virtual Boy game: both D-pads and their directions are in German. Japanese, the same game: the
  right D-pad's chips begin with 上, 下, 左 and 右 only. Portuguese, a 3DS game with nothing mapped: the chips are readable and none is cut.
- [ ] **Button Map lines (R-252).** Cube, a Wii U game with nothing mapped: the Touch screen line passes clear of the − button.
- [ ] **Scraping a system again during a scrape (R-250).** During a long scrape turn Overwrite on and scrape a system already done in that run: the notice
  says "Added N games to the scrape queue" and its art is fetched again. Then set Scrape Region to Japan, queue another system and set it back to USA
  while that one waits: it gets Japanese art.
- [ ] **The installer's Stop (R-249).** Windows. Start an install with no device connected and press Stop while it waits: `spd_dump.exe` is gone from Task
  Manager within a few seconds, and a new install starts normally.
- [ ] **RG DS, sleep and wake (R-247).** Android. Quick Menu open over a game, sleep and wake ten times: the menu is on the top screen as soon as it
  lights. The same in the home with a theme that draws on both screens: both pictures return together.
- [ ] **A monitor's kept resolution (R-244).** Linux. Keep a resolution, play a game, return, start another within 20 s, return: still kept. Docked on
  power, sleep, move to another TV's dock, wake: that TV's own mode. The same with HDMI only, on battery (open point: may keep the old mode). Storage
  full, Keep: an error shows and the old mode is back.
- [ ] **MaliSX2 drivers (R-243).** Android. Update over a build with MaliSX2 0.6.1, the emulators closed: Dolphin, ARMSX2 and hakuX show 0.7.1 after the
  first home start. The same with ARMSX2's 0.4.0 (a build before 2026-11-23). A 0.6.1 built by hand and imported in Dolphin stays after a restart.
- [ ] **Screen Calibration (R-242).** RG DS, Android. Red 60 on both screens, sleep, wake: both stay tinted, also with an Android app in front. Set Red in
  the home, change it in the Quick Menu, then set the first value again in the home: the panel follows each time. Calibrate and restart: the log says
  "baseparameter updated (N blocks)" once, and the boot logo has the colours. Strong Red and Hue, then a factory reset: neutral after the first boot and
  after a sleep. Never calibrated: `getprop | grep persist.vendor.brightness` is the same after a restart.
- [ ] **Odd file names and song tags (R-241).** Linux. A ROM with a Latin-1 name on an ext4 drive starts, and comes back after Keep Running. An MP3 with only
  a Latin-1 ID3v1 tag, over Bluetooth: the title shows, with a replacement sign for the letter. A user's emulator definition saved as "UTF-8 with BOM"
  is listed and starts.
- [ ] **Syncthing options and device IDs (R-240).** Set Minimum Free Space to 5 GB in the web interface: the menu shows "5 GB", and confirming the empty
  field keeps it. Type "0,5": 0.5%. Type "10 GB": the row stays as it was. Add Device with one wrong character: refused at once; Add Device again shows
  the typed ID; cancel, open again: the field is empty. The right ID opens New Device.
- [ ] **Second screen (R-239).** RG ARC with a monitor. Quick Menu on the second screen over a game, pull the cable: the menu appears on the main screen
  with no old frame first. Pull the cable and put it back within a second: both screens show a picture again. Panel as the main screen, 1080p monitor as
  the second: no doubled or missing columns.
- [ ] **Quick Menu over a game (R-238).** RG ARC, on its own screen and on a 1080p TV: small text is as sharp at the right and bottom edges as at the left,
  and as in the home. The log has no "finish shader" or "does not link" line.
- [ ] **Arcade layouts (R-235).** FinalBurn Neo, `kof98/kof98.zip` started four times: A is on Y each time. MAME 2003-Plus: a core override with
  Fightstick, then kof98: Fightstick's own layout and no Thimsy `kof98.rmp`. Two fighters in a folder named after one of them, the other set to Core
  default, each started in turn: the first keeps the 6-Button layout, the second has the core's own. FinalBurn Neo ms5pcb, Neo Geo Layout Classic,
  Arcade Layout Fight pad: A Y, B B, C X, D A.
- [ ] **Network Shares editor (R-234).** Add Share, type only a name, Back: the share stays. Add Share, then Back at once: it goes. With a game from a
  share kept running, rename the share or change its type: "Close the game first." Port 80800: refused, the old port kept.
- [ ] **System update (R-233).** Linux, from a USB drive, twice: both start, and games and saves are still there.
  Kill thimsy-session while an update is written, then start the update again: the second is refused, the first finishes.
- [ ] **Forget during a Wi-Fi connect (R-232).** Linux, two saved networks, one out of range: connect that one and Forget it within 25 s: the other
  connects by itself within seconds. Again, and right after the Forget turn Wi-Fi off and on, or restart: the other still connects by itself, and
  the forgotten one stays gone. Where there are over 60 access points: the list shows your own network, and no name is garbled.
- [ ] **A page in the Linux browser (R-231).** Image with the browser: Internet Search opens Cog on the results; Cog from Applications opens its own
  tabs.
- [ ] **A TV with 1080i and no 1080p (R-229).** RG Cube, Docked, on a TV that lists 720p and 1080i but no 1080p, if one turns up: a picture should
  come up. Save its EDID (`/sys/class/drm/card0-DP-1/edid`) either way.
- [ ] **No line down the earth (R-228).** Music player, Square to Globe, wait about 1:45 for the fifth scene: no thin line down the earth. Time
  zone globe on Auckland, then Honolulu: no line, and the city's region is in the middle.
- [ ] **Playlist addresses are hidden (R-227).** Linux: set an IPTV Playlist URL, then `thimsy-prop list` over SSH: the address shows as
  `<redacted>`, and the channels still load.
- [ ] **A Bluetooth pad without an id (R-226).** If one turns up (`0000:0000` in its Information): Button Map shows its own name and Bottom, Right,
  Top, Left; on Android with gammapad off the Button Map chord works with the bottom button.
- [ ] **PS2 games in ARMSX2's folder (R-224).** Android: set ARMSX2's data folder to one that holds a `.bin`/`.cue` game and a memory card, then
  run Move Emulator Files: the game stays and is listed; the memory card and states work from the card.
- [ ] **Triggers in the pad rules (R-223).** Linux handheld or Xbox pad: Axis to Button, Right Trigger to A, hide: RT gives only A. Axis Remap
  swapping Left and Right Trigger swaps L2 and R2. Button Remap A to L2 with Axis to Button Left Trigger to A: A gives L2, L2 gives A, both held
  give both. Wired Xbox pad, Axis Remap Right Stick to Left Stick: it moves smoothly.
- [ ] **A player's own `.bak` (R-222).** Linux: a `scummvm.ini.bak` beside `scummvm.ini`, extra path unset, install ScummVM's BIOS files: the `.bak`
  is still there and `extrapath` is set. Android, settings on the card: `config.yml.bak` beside Vita3K's `config.yml`, change a setting in
  Vita3K and return to Nano: the card's copy gets the change, the `.bak` stays. Install an Xbox dashboard, then `ls -laZ` in hakuX's
  `files/native/hdd/Partition2`: every entry has the label of `files`.
- [ ] **Media Folders (R-221).** Hide "Search for Media Servers" in Photo on an older build, then update: the row stays hidden, and Home
  Categories lists "Media Folders" as Hidden. Open Media Folders in Photo, Music and Video: each shows its own list; add and remove a folder,
  one on a share. PS3, DSi and Minima looks in German and Greek: title and description are not cut.
- [ ] **A card with a wrong partition table (R-220).** Linux, a card with an old GPT under an MBR image: put in at the home: one banner says why
  nothing shows. In at boot: once, on the home. Restart thimsy-session: no repeat; out and in: again. During a game: note what shows. Put in
  just as a game starts and pulled before it ends: no banner at the home. A normal card, a Ventoy stick, a Linux installer stick written with
  dd, and an empty reader: no banner. German and Japanese at 640x480: two lines, not cut.
- [ ] **PortMaster (R-218).** Linux: delete `/roms/ports/PortMaster/PortMaster.sh` and open PortMaster: it opens, and installed ports still
  start. Fill the storage that holds `/storage/ports` and start an installed port: it starts. Accept PortMaster's own update, close it and
  open it again: it is still the updated version.
- [ ] **Add Systems from Folder (R-216).** A game at `ROMs/psx/USA/<game>/<game>.cue` and nothing else in `psx`: PlayStation is added and lists the
  game. Android: only `ROMs/ports/<port>/data/x.bin`: no Ports system appears.
- [ ] **A Custom Package without a template (R-214).** Android: a system with only Package filled in: a game started from the home, and from the
  Quick Menu over a running game, opens the app's own screen both times.
- [ ] **A missing disc (R-213).** Rename disc 2 of a 3-disc `.m3u` that has a resume point on disc 1, then pick disc 2, from the home and over a
  running game: "not found", no `.nano-disc1` file appears, and disc 1 still resumes. An Amiga `.m3u` with `|label` lines still starts.
- [ ] **Questions and banners (R-212).** Linux, in a game: switch Cursor mode on, off and on within 2 seconds: "Cursor mode ON" stays about
  2 seconds and "OFF" does not follow. Wireless Debugging question: press Up and A at once as it appears: the box stays unticked. Leave the
  question until "0 s left" and press Allow: it is dimmed, nothing is allowed, and the question closes as a deny.
- [ ] **Home menu rows (R-211).** Settings > System Settings > Storage: the sizes match System Information; on Linux also with a games
  drive. Music > Internet Radio shows no On or Off, and Music Settings' switch still hides and shows it. Quick Menu over a game, System
  Language: "Close the game first.", and the game keeps running.
- [ ] **A settings file deleted on the card (R-209).** Android, Joey64 with two or more files in `files/controls`: change the controls, power
  off at once, delete `emulator_config/joey64/app/files/controls/all.json` on a PC: it comes back with the change. The same without a
  change: it is gone in Joey64 too. Delete RetroArch's `autoconfig` copy on the card and start a game while it is filled again: all
  profiles are back later.
- [ ] **A card pulled and put back unseen (R-208).** Linux, ARC-D or ARC-S, computer connected with File Transfer: kill thimsy-session, pull
  the card and put it back at once, then copy a file to it from the computer and eject: the file is on the card. Unplug and plug the cable
  again within a second during a copy, and switch USB Debugging during one: File Transfer is back within about 10 seconds each time.
- [ ] **Two disc swaps at once (R-207).** Linux, RetroArch, a 3-disc `.m3u` on disc 1: function + left twice quickly: disc 3 is in, the tray
  is closed and the game goes on. Then function + left and function + R1 at once: the disc changes and the state is saved.
- [ ] **The KTC H27S17's own 1440p (R-206).** TODO.md, step 9a: the 297 MHz short-blanking EDID override on the Cube. A picture points at the
  241.5 MHz clock rate as the cause, none at the blanking or the monitor.
- [ ] **Two rows on one button (R-204).** Set Save State to B, switch ABXY Swap on, then set Load State to B: Save State shows L1 and Button
  Map shows Right (A). In Japanese, open the Button Map over a SNES game: the D-pad has its Japanese name in both columns.
- [ ] **A share at the wrong kind of server (R-205).** In a language other than English, point an FTP share at a web server's port: the
  Status hint is in that language. Linux: the Button Map over an N64 game with a pad Mupen64Plus has no profile for says "Not mapped in
  Mupen64Plus" and names no place to map it in.
- [ ] **A broken install.json (R-203).** Linux: put a folder named `install.json` in `/storage/thimsy` and restart: the menu comes up as
  usual, and `boot.log` says "sealed with warnings".
- [ ] **A copy cancelled near its end (nano-144 260fb5ae0, build after test 58).** Android: copy a file of 1 to 3 MB from the device to a PC
  and cancel: the PC says it was cancelled, and the next copy works.
- [ ] **Cards and drives on Linux (R-197).** Use spare cards with nothing on them that matters.
  - A card that held Thimsy, with another system's image written over it: no old partition shows up, and the card's files are intact.
  - A Ventoy stick: one drive.
  - A USB reader, its card changed while a game has a file open on the first: the new card is not mounted, and `volumes.json` says why.
  - A card pulled while thimsy-session is stopped, the session started, the card put in again: it is mounted, and saves stay on it.
  - A card put into an empty reader that is already plugged in: does it appear? (If not: look for cards every 2 s.)
- [ ] **Syncthing on another port (R-195).** Set port 9000 in Syncthing's web interface: Nano's menu keeps working, and Web Interface off and
  on keeps 9000. Turn on "Use HTTPS for GUI": Status says Unavailable; turn it off and the menu returns.
- [ ] **Syncthing with the card out (seen with R-195).** Pull a card that holds a synced folder (a copy of it kept elsewhere), then start
  Syncthing: the folder shows an error, and nothing is deleted on the other device.
- [ ] **AC-3 that changes its channels (R-196).** On the Cube, a .ts recording that goes between stereo and 5.1: no click at the change.
- [ ] **The next Linux build (R-194; on the build computer).** The first one needs `--clean`. A later run at a newer commit prints
  "cleaning: ..." and finishes. Ctrl-C leaves no container named `thimsy-linux-build`.
- [ ] **A broken settings file on the card (R-190).** Android, card in, emulator closed. Remove a comma from
  `emulator_config/joey64/app/files/controls/all.json` on a PC: Joey64 keeps its controls, and the log says "left there, not copied". Delete the
  file: Joey64's copy comes back on the card. Remove a quote in a PPSSPP `shared_prefs` file, change a setting in PPSSPP, then put the original
  file back: the changed setting stays.
- [ ] **M64Plus FZ after a reinstall (seen with R-190).** Install it again with the card in and start it: `files/mupen64plus.ini` exists.
- [ ] **System Language (R-191).** Android Settings to English (UK), then confirm English in Nano: `getprop persist.sys.locale` stays `en-GB`.
  Change the language in Android Settings and raise Nano: the new language without a restart. Linux: with a game kept in the background,
  change System Language and go back to the game: the Quick Menu is in the new language. The Linear theme's texts change right after the
  pick. With Traditional Chinese and a theme that has both Chinese languages, the theme's texts are Traditional.
- [ ] **System Language in Android's apps (R-210).** Look at `settings get system system_locales` each time.
  - After a fresh setup in German it says `null`. Restart: Android's Settings app is in German, and it still says `null`.
  - Set English (UK) and French in Android Settings, pick German in Nano: within a few seconds `de-DE,en-GB,fr-FR`. Restart from the Quick
    Menu: Android's Settings app is in German. Pick English: `en-GB,de-DE,fr-FR`; after a restart it is in British English.
  - Pick a language and restart from the Quick Menu at once: the apps have it after the start.
  - With an empty list (`settings delete system system_locales`, then restart), pick a language and change Font Size before the next
    restart: note what the list says and which language the apps have (expected: the old one; choosing the language again cures it).
- [ ] **A first setup of Joey64 cut short (R-193).** Fresh setup with a card in: Joey64 asks for no ROM or data folder and saves to
  `emulator_config/joey64`. Cut the power during "Configuring Thimsy..." and set up again: the same, with the controls by position.
- [ ] **The next game of the same app (R-188).** Android: close a RetroArch game and pick another at once: it starts and stays. The same
  right after closing a heavy PS2 game, and with Flycast after a save (the save is whole). Close one, pick another and hold Back for
  3 s: Nano's menu returns. With the overlay as the home, hold Home 3 s over a PPSSPP game and pick another one at once; then the
  same with two RetroArch games: the second starts and stays, and the first one's state is saved.
- [ ] **The installer's log of a stopped run (R-187).** Windows PC: start an install, press Stop while it waits for the device and open the
  log: its last line says "stopped from the app".
- [ ] **A stick let go while the menu hangs (R-186).** Linux, Quick Menu over a game: scroll a long list with the stick and let go while
  the menu stands still for a few seconds: the list stops by itself once the menu moves again.
- [ ] **A cancelled copy to the PC (R-185, fault open for nano-144).** Copy a folder of files under 3 MB from the Cube to the PC and
  cancel; then open another folder and copy a file to the Cube: both work without unplugging. The same with a large file.
- [ ] **Hold to quit with a trigger held (R-184).** Linux, in a game: hold R2, then hold the function button 3 s: the game quits. A
  short tap with R2 held opens the Quick Menu.
- [ ] **Bluetooth stays off after a cancelled Connect (SYNC58-R1).** Android: Quick Menu > Bluetooth, Connect to a pad that is
  switched off, Cancel, then Bluetooth Off: it is still off a minute later.
- [ ] **Waking with pads and headphones (SYNC58-R1).** Linux, five or more pads registered and off, headphones on: after a wake
  the headphones connect within about 40 s.
- [ ] **Close Game on Flycast (SYNC58).** Save in a Dreamcast game and close it from the Quick Menu, also with Freeze App Under Clock
  on: it closes within a few seconds and the save is there.
- [ ] **Dolphin's trigger step after test 58 (SYNC58-R1).** A device with two Dolphin folders: both open R2 and L2 correctly, and
  settings changed by hand are kept.
- [ ] **The settings file is not rewritten for nothing (R-183).** Quick Resume off: note the inode and time of
  `/storage/.config/thimsy/persist.props` (`stat`), start and leave a game that is already in Recently Played: both unchanged,
  unless another setting changed. With a TheGamesDB key set, `thimsy-prop list` shows `<redacted>` and `get` still prints it.
- [ ] **Internal storage that does not mount (R-182).** A card (a spare one) with a damaged data partition: "Internal storage failed"
  appears once as the home or first setup appears, for 10 s, fits on the screen, and not again after a game; the partition
  is unchanged afterwards.
- [ ] **Settings put back by root (R-182).** Copy a saved `persist.props` back as root over SSH and restart: the settings are read, and
  a change made then is kept.
- [ ] **Factory reset, first setup, then cut the power (R-182).** The new settings stay, and no second reset starts.
- [ ] **The Quick Menu over a running game (R-179).** S922X: open and close it over a paused game; the picture returns and the game
  goes on. RG ARC-D: with the menu open, unplug HDMI; the game is not left stopped and Home opens the menu. CPU Quick Menu
  on: open and close it ten times over a game.
- [ ] **Black Floor with a decimal comma (R-180).** System Language German, Black Frame Insertion on, Mode Layer, Black Floor 0.2, in
  a RetroArch game and a PortMaster port: black refreshes are dark grey, not black, also after a change mid-game.
- [ ] **File Transfer and links on an ext4 card (R-177).** A card with a link to a folder on another drive, opened from a PC: the
  link leads nowhere, a folder that holds such a link can be deleted without touching the other drive, and normal folders
  still copy both ways. The PC sleeps and wakes with the cable in: a card put in afterwards still appears on it.
- [ ] **Wireless Debugging over a sleep (R-175).** Allowed at home: sleep and wake; the switch stays on and SSH works again
  without a question. Wake it and sleep it again within about 10 s, four times: still on. Wi-Fi off: SSH over Wi-Fi is
  refused within 5 s, and the switch is off after about 30 s.
- [ ] **The SSH password set during a large copy to a card (R-175).** No failure message.
- [ ] **Debugging Password (CU-DEBUG-PASSWORD, RG ARC-D, a release image).** With the controller alone, in the default theme, the
  XMB and the DSi theme: Settings > Developer Options > Debugging Password says Not Set.
  1. USB Debugging on, type `thimsy`: "Choose another password" with its reason, and the switch stays off;
  2. Debugging Password, type one of your own: "The password was set", the row says Set, and both switches turn on without a question;
  3. logged in over SSH, set another password on the device: the open session stays, a new login takes the new password and refuses the
     old one;
  4. open the keyboard and press Back, then confirm it empty: the last password still works;
  5. `thimsy` in the row: refused with its reason, and the last password still works;
  6. a password of 101 letters: refused as too long, and the last password still works;
  7. in German, "Festgelegt" and "Nicht festgelegt" fit the row. `grep -r` for the typed passwords in `/run/thimsy` and
     `/storage/.config/thimsy` finds nothing.
- [ ] **A network share whose server goes away (R-176).** SMB, no file open: pull the server's plug and press power: the device
  sleeps within a few seconds and wakes normally. Router off: the Quick Menu, the power button and a game start keep working,
  and the share reads "Server not reachable". The same for a PC whose firewall drops port 445. NFS to a server that is off:
  note the error in `/run/thimsy/log/shares.log`.
- [ ] **Sound in Dual Screen (R-167, RG ARC-D with a TV).** Audio Output on Monitor, start a RetroArch game. Main Screen on the
  monitor: the TV has the sound, Built-in Speakers moves it to the handheld, and so does unplugging. Main Screen on the
  built-in screen: the handheld has it.
- [ ] **Power on with a USB headset plugged in (R-167).** `cat /proc/asound/cards` shows HDMI as 0, rk817 as 1 and USB as 2 or
  higher, and the speaker plays.
- [ ] **The Bluetooth sound helper dies (R-167).** Headphones playing, `kill -9` thimsy-btaudio: the speaker plays in about 5 s.
- [ ] **TV recordings with AC-3 sound (Linux).** One with AC-3 and one with E-AC-3, with a few seeks: clean, and in time with the
  picture.
- [ ] **7z archives and memory (R-158).** On the Cube one with a solid block over 512 MiB unpacks. On a 1 GB device one of about
  400 MiB is refused in words, or unpacks, and Nano goes on running either way.
- [ ] **USB Debugging switched on with a PC connected (R-159).** ARC with a card in slot 2, then unplug the cable:
  `/proc/mounts` lists no drive under `/run/thimsy/mtp/` (that folder itself stays).
- [ ] **Power off and reboot with a game running (R-12).** The game saves, and it takes a few seconds at most.
- [ ] **Quick Menu, quickly (R-10, R-29).** Open, close and open it again over a game; hide it while the game changes its
  resolution.
- [ ] **Black Frame Insertion (R-60).** Reinitialise video, close the game, sleep and wake: the picture stays bright, and
  RetroArch runs at full speed after the Quick Menu.
- [ ] **A large shader preset chosen over a paused game (R-133).** Shown when it is compiled. Write down how long that takes,
  on an H700 device too: it decides whether compiling moves to its own thread.
- [ ] **A TV plugged in during a game, in Dual Screen (R-26, R-95, R-134).** TEST-PLAN.md has the steps. Also unplugged and
  plugged again with a game kept running.
- [ ] **A monitor that is slow or refuses its first mode (R-25, R-77).** The home comes up by itself.
- [ ] **Bluetooth (R-54, R-63).** Pair with and without a USB Bluetooth stick; headphones and a pad connected over a sleep.
- [ ] **A real unit's boot firmware (R-22, R-135).** The installer and the Python tool accept its BL31.
- [ ] **A PS4-style pad from another maker (Hori, Nacon), if you can get one.** Its right stick, L2/R2 and buttons may be mixed
  up, because Linux gives such pads no names for them. Record it with `evtest`: a layout for it can then be added.
- [ ] **A card put into a USB reader that is already plugged in.** If it is not noticed, USB readers get looked at every 2 s.
- [ ] **USB Debugging on, the cable in a computer, a network share mounted (R-443).** Wi-Fi off: the share reads unreachable
  within about 5 s. Wi-Fi on: it connects within about 5 s of Wi-Fi having its address. Syncthing's Web Interface row shows
  the Wi-Fi address, not 10.73.0.1.
- [ ] **The charger pulled while asleep (R-447; before a release, because it was found by reading the kernel).** Battery at
  95 % or more, asleep on the charger:
  1. pull the cable: the screen stays dark;
  2. pull it and tap Power at once, after 1 s and after 3 s: the screen lights each time, perhaps after a few seconds;
  3. leave the cable in and wake it with Power 20 times: it lights every time;
  4. below 95 %, pull the cable and put it back within 10 s while tapping Power: it lights;
  5. below 95 %, pull the cable: it lights after about 10 s;
  6. pull and replug within a second: it stays dark.
- [ ] **The charger pulled while awake (R-447).** Unplug, then plug in: the charging sound plays. On HDMI, pull only the
  charger, then sleep: it suspends. On the charge screen of a switched-off ARC, pull the cable: the screen comes on at once
  and the device goes off after about 10 s.
- [ ] **Keep Running build only (R-447).** Resume PortMaster and let it restart its menu: the picture returns. Resumed on a TV,
  it stays open (its picture may be turned: known).
- [ ] **A full internal storage (R-445).** Network Shares > a share > Remove Share: "Cannot Save" shows and the share stays in
  the list. Free some space and remove it again: it goes.
- [ ] **One overlay at a time (R-448).** One screen, a game running: the function button, then function + Start. The Quick Menu
  stays alone, and one B returns to the game.
- [ ] **Dual Screen on the ARC-D with a game on the monitor (R-448).** The function button twice: the Quick Menu opens on the
  panel, then closes, and the game never pauses. The same with function + Start twice for Applications. With a Nano pop-up on
  the panel, the function button opens the Quick Menu and the pop-up comes back after it closes.
- [ ] **Dual Screen on an RG ARC-S (R-448).** A game running, the function button: the Quick Menu is on the monitor, the game is
  paused, the controller works the menu and B returns to the game.

## 5. Other devices

- [ ] **RG DS:** Control Center, Dual Screen, and the overlay on the second screen (R-26).
- [ ] **RG DS, the Control Center's switch (R-158).** Settings > Thimsy Toolbox lists Control Centre in the PS3 theme and in the
  DSi theme, at the home and in the Quick Menu. Turned on and off over a game: the bottom panel, its brightness and the game's
  buttons and touches come back, also with an app open on the bottom screen. An app opened there, the game quit, the switch
  turned off: the app closes. A game then started in that same app stays open.
- [ ] **An ES-DE home's menus (CU-ONE-THEME, Android and Linux).** Theme Settings has Home Theme and no Settings Theme.
  Settings, the Quick Menu (at the home and over a game) and Applications look like Minima's, also on an install that had
  Settings Theme on Thimsy XMB. Applications, highlight an app, install one that sorts above it: the highlight stays on it.
- [ ] **The ES-DE home's root menu (CU-ESDE-ROOT, Android and Linux).** After a cold start, Back at the platforms list: count how
  long the first press takes (RG ARC-D and Cube). The menu is Minima's with every category, the cursor on Game. A on Game, a tap
  on it, and Start: the platforms list, on the same platform. Settings, back up, Back again: the platforms list. The function button
  opens and closes the Quick Menu over it, Select the search, and both come back to it. A swipe down at the platforms list opens
  it, and its Back pill works. The same after a game has run (on Android the menu is another process then).
- [ ] **Back at the top level opens the games (CU-BACK-GAMES, Android and Linux).** By the printed B, the Back key and, where there is
  one, the touch prompt, each at the cold start's home and after a game has run. *ES-DE:* Back again and again goes between the
  platforms list and the root menu, also from Settings in the root menu. *Minima:* from Settings in the categories, Back is Game's
  list of systems, Back there the categories; the pill at the bottom left reads "Game" at the categories and "Back" in the list. *DSi
  Menu:* the same, by a swipe down too; D-pad Up at the categories does nothing. *Thimsy XMB:* from Settings the bar slides to
  Game in one go; Back on Game does nothing.
- [ ] **Back at the top level, what stays (CU-BACK-GAMES).** Over a game, Back at the categories returns to the game in each theme.
  With Game hidden in Home Categories (Minima, DSi Menu, XMB), Back at the top does nothing and Minima's pill reads "Back". One
  function button held 2 s still ends on Nano's home. Thimsy XMB: in the Quick Menu opened by the function button, and by holding
  Power, Back at its top does nothing. With a USB mouse, a right click while the slide clock covers the home changes nothing.
- [ ] **Back held 3 s at the top level (CU-BACK-GAMES-8), on a device with a Back key.** At the categories of Minima and the DSi Menu,
  on Settings in the XMB's bar, at the ES-DE platforms list and in its root menu, hold Back 4 s and let go. *Nano's own home (Linux,
  and Android before the first game):* nothing changes. *Android after a game has run:* the same, but the ES-DE root menu closes to
  the ES-DE home.
- [ ] **The root menu, Back held 3 s and one function button held 2 s (CU-ESDE-ROOT).** In the root menu, in a setting three levels
  down and in Applications: the ES-DE home shows, not the root menu. The same in a photo folder and in a playing video. While a
  system update downloads (on Android also after a game has run), Back held leaves the update and its screen alone.
- [ ] **Startup Menu on the ES-DE home (CU-ESDE-ROOT-7, Android and Linux).** Set it to a game system and restart: the home comes up in
  that system's game list, and Back is the platforms list. After a game from another system the home is where that was started.
- [ ] **The root menu over a game (CU-ESDE-ROOT).** Start > Thimsy Settings opens it over the paused game; Back there resumes the
  game; Game, then Back at the platforms list, resumes it too.
- [ ] **The root menu with Dual Screen beside a monitor (CU-ESDE-ROOT).** Back in the panel's game list opens it on the monitor, and
  resumes the game over a game. Game shows the platforms list and the game list again. The same on an RG DS's second screen.
- [ ] **The root menu in Kiosk Mode (CU-ESDE-ROOT).** Back and a swipe down at the platforms list do nothing. Kiosk Mode turned on from
  inside the root menu: backing out ends at the platforms list.
- [ ] **Applications and Recently Played as platforms (CU-ESDE-PLATFORMS, Android and Linux).** In the default theme: after the last
  system come Applications (this project's drawing of a handheld) and Recently Played, with their names in the chosen language, also
  after the language is changed. By the D-pad and touch. The time from power-on to the platforms list is as before.
- [ ] **Recently Played (CU-ESDE-PLATFORMS).** The games of the XMB's Recently Played, newest first. One starts in its own emulator; after
  it the home is on Recently Played with that game first. Its options (Select) are those of its own system. In a game list, Right
  goes from the last system to Recently Played, past Applications.
- [ ] **L1 and R1 page (CU-ESDE-PAGE, Android and Linux).** In a long game list of the default theme, and in one with a grid and one with
  a horizontal carousel: R1 goes on by the games the list shows, L1 back, with one scroll sound; near an end the first press is on the
  last or first game and the next does nothing; a grid keeps its column. The platform stays. Left/Right still change platform over a
  list, Up/Down over a horizontal carousel. The help row says PAGE beside the shoulder icon, SYSTEM only beside a direction, and fits on
  a 640x480 screen; a tap on the left or right half of PAGE pages. The same in Recently Played; in the platforms list they do nothing.
- [ ] **A grid beside a monitor (CU-ESDE-PAGE-4).** Dual Screen, a theme with a grid of games on the panel: Up in the first row and Down
  in the last one change platform, also from Applications; Down held through the list stops at its last row.
  The help row shows no SYSTEM.
- [ ] **Applications (CU-ESDE-PLATFORMS).** A opens the grid, Back returns to the platforms list on Applications. An app started there and
  left again: the home comes back.
- [ ] **Their switches (CU-ESDE-PLATFORMS).** Start on each, then its settings row: Game Systems opens on its row. A and X turn it off; it leaves the
  platforms list, and is still off after a restart. On again, it comes back.
- [ ] **Applications and Recently Played with Dual Screen (CU-ESDE-PLATFORMS).** Beside a monitor and on an RG DS: the panel lists the recent
  games, and says Applications for that platform; A there opens the grid.
- [ ] **ScummVM's game (CU-SCUMMVM-SKY-1, -2; Linux, the RG ARC-D with its kept games drive).** Within a minute of the home: ScummVM is in the
  platforms list with Beneath a Steel Sky, its cover and text, and it starts. Remove it in ScummVM and restart: it stays away, and
  the platform with it.
- [ ] **The pack-in games of a kept drive on a release card (CU-PACKINS-KEPT-4; layout `rk3566-1`).** The missing ones do not come, and nothing
  else does: no empty folder in `ROMs`, no message, no line for them in `ES-DE/nano/pack-ins.txt`; the ones that are there have their text and are `art`.
- [ ] **The pack-in games of a kept drive (CU-PACKINS-KEPT-1 to -3; the same start; a card of the layout `*-test1g` only).** Miniplanets REMIX (Mega Drive) and Tobu Tobu Girl
  Deluxe (Game Boy Color) appear by themselves, with art and text; a pack-in game deleted earlier does not. Delete one and restart: it
  stays away. On another start begin a game at once while they are copied: it starts as fast as before, and the copying goes on after it.
  `ES-DE/nano/pack-ins.txt` on the drive has every game as `ok` at the end. On one start copy a large file to the card from a
  computer in the first minute: the copy keeps its speed, and the games appear after it.
- [ ] **ScummVM's game with the ES-DE folder on another card (CU-SCUMMVM-SKY-1).** With a second card in, Move ES-DE to microSD, remove
  the game in ScummVM, delete `/data/system/nano_scummvm/pack-in-sky` and restart: the game is in ScummVM's list again.
- [ ] **A 640x480 device:** long descriptions (R-124) and PSP games with the pixel grid.
- [ ] **A Qualcomm handheld:** a cold boot (R-53).

- [ ] **A device with a slide switch (R-10):** the PSP slide clock over an app, then closed in every way (switch, Back held
  3 s, Quick Menu). No old picture of the app stays.

## 6. The installer

- [ ] Choose a language, then System default: everything goes back to the computer's language at once (R-146).
- [ ] macOS: the card gets the right identifier (R-22).
- [ ] `installer/tests/e2e.sh` twice in one workspace, before a release: ALL PASS both times, and the workspace's `jobs` folder
  is untouched (R-449).
