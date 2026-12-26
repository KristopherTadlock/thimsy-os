# Arcade and MAME controls plan (per-game layouts and the Button Map overlay)

Status: proposed 2026-11-27, revised the same day after a technical review and a completeness review. **Approved 2026-12-01** (owner: "Yes, for build 44"; every decision as recommended, §13). **Phases 0-5 implemented for build 44** (branch arcade44, 2026-12-01): host-tested (the Python generators and tables; the FBNeo harness built and run in WSL; NanoButtonMapArcade, NanoArcadeRemap, NanoOwnedFiles, the readers', the button map's and the panel layout's tests built with g++ and the repo's gtest shim and passing; the new drawings drawn by a g++ build of `nano-buttonmap`), not yet built in an AOSP build (no Soong tests, the new scenes' goldens blessed with a Soong-flag build of `nano-buttonmap`, which reproduces the earlier goldens), not run on the Cube (§14 has what was done and what is open). Technical claims are marked **[C]** (confirmed in source, a data file, the Thimsy patch or the repo), **[I]** (inferred) or **[U]** (unverified).

**2026-12-02, §15:** descriptive button names (the owner's "punch", "jump" request): fewer names for the same action across the tables (CANON), translated terms, and a Thimsy wrapper core for RetroArch's Quick Menu > Controls that the owner then chose not to ship ("Overlay names only", §15.3). The owner's answer A to §15.5 (2026-12-02) is in §15.6: FinalBurn Neo's names on reviewed Capcom sets under MAME and MAME 2003-Plus, proven by position, and Thimsy's own names table for 98 popular games, 154 translated terms.

Owner's words (2026-12-01): "The controller overlay is generic for mame. It should be specific to each game, as each game has different controls. Mame has a controller config for each game we might be able to read from." MAME writes its `cfg/<set>.cfg` only after the player changes inputs in MAME's own menu, so it can't be the main source: the per-game data of phases 1-3 is, and the cfg reader (phase 5) lays the player's own MAME remaps over it.

Request (owner, 2026-11-27): "For arcade games the inputs vary by game. Can we come up with a strategy for the controller overlay for arcade and MAME."

Background: `button_map_overlay_plan.md` (the Button Map overlay, phases 1-5 built; §3.1 has the RetroArch reader and the per-core RetroPad table), `controller_layout_plan.md` (layouts by position, §10 Neo Geo and CPS rows, §11 the ownership sidecar), `HOTKEYS.md`, `user_emulators_plan.md`, `plan_remove_unlicensed_files.md`, `ATTRIBUTION.md`.

Paths:
- `nano/` means `frameworks/base/cmds/gammaos-nano/` in the AOSP tree. Its files are read from `patches/thimsy/0001-thimsy.patch`; "P:n" is a line of that patch. The P:n numbers are those of 2026-11-27 and have moved; the file:line references of 2026-12-01 (before phase 0) are: `readRetroArch` `NanoButtonMapReaders.cpp:559`, the game / folder / core `.opt` chain `:640-646`, "Per-game layout" pushed at `:658` after the override and remap notes, `anchorLike` `:693`, the badge's `notes[0]` `NanoButtonMapArt.cpp:104-105`, `uiStrings()` `NanoButtonMap.cpp:1481`.
- Core sources were read from copies under `out/dp-evidence/test43/arcade/` (data only, nothing run): `fbneo/` and `src-fbneo/` (FBNeo master, `src/burner/libretro/`), `mame/` and `src-mame-libretro/` (libretro/mame master, `src/osd/modules/input/` and `src/osd/libretro/`), `mame2003p/` and `src-mame2003plus/` (mame2003-plus master), `mame-listxml/` (official `mame0289lx.zip`, SHA-256 checked), `batocera/` (reference only). These are current masters, not the exact commits of the nightlies Thimsy ships, so line numbers may move a little **[U]**. The lock now pins the buildbot nightlies of **2026-11-27**; read from the cached core zips: FBNeo `GIT85c8923`, mamearcade `0.289 (5f5a0774)`; unzipped `.so` sizes fbneo 76,151,456, mamearcade 256,938,184, mame2003_plus 44,301,760 bytes **[C]**. The generators fetch the pinned commits (`tools/arcade-inputs/pins.txt`): libretro/FBNeo 85c89235 (a full clone; its `GIT_VERSION` in the harness build reads "GIT85c89235d"), libretro/mame 5f5a0774, MAME's own drivers at tag mame0289 (commit f34f0250, a sparse clone of `src/mame` and `src/emu/inpttype.ipp` for the button names), and for mame2003_plus master at the end of 2026-11-27 (8ea5991d), since the nightly's own `GIT_VERSION` was not read; its `controls.c`, `mame2003.c` and `metadata/mame2003-plus.xml` are the same in every commit from 2026-11-11 to 2026-11-30, so the table is the same whichever it is **[C]** (GitHub history). A current nightly embeds its commit as `GIT_VERSION` (" 86b12a8" in the 2026-11-30 one), so the method works once the cached 11-27 zip is in reach **[C]**.
- Survey scripts (host Python, data only) are in `out/dp-evidence/test43/arcade/survey-scripts/` (`fbneo_inputs.py`, `fbneo_size.py`, `listxml_stats.py`, `listxml_size.py`, `lx_stats.py`, the review's `rv_lx.py` and `rv_profiles.py`, and `count6.py` for the 6-button count in §2.2). They move to `tools/arcade-inputs/` in phase 1.
- RetroArch v1.22.2 sources: `out/dp-evidence/test43/arcade/ra1222-overlay/` (`command.c`, `runloop.c`, `verbosity.c`, `config.def.h`) and `review-ra1222/configuration.c`.

Positions in this plan: **S** bottom, **E** right, **N** top, **W** left. On the Cube those are the buttons printed **B**, **A**, **X**, **Y**, which are also RetroArch's RetroPad B, A, X, Y with Thimsy's pinned binds (`button_map_overlay_plan.md` §3.1) **[C]**.

---

## 0. Summary for the owner

### The problem

Arcade games don't share one controller. Street Fighter II has six buttons named punches and kicks, Neo Geo games have A-B-C-D, Pac-Man has a 4-way stick and no buttons, Robotron has two sticks, Arkanoid has a spinner, Operation Wolf has a gun. Today the overlay shows the same generic row for every arcade game ("Btn 1 … Btn 6", "Fire 1 …") with a "Per-game layout" badge (P:14933) **[C]**. For many games that row is wrong, not just vague: under FinalBurn Neo, Street Fighter II's light punch is on the left button, not the bottom one the row shows **[C]** (§1.3).

RetroArch itself knows each game's button names only while the core runs, and keeps them in memory. Thimsy ships the unmodified RetroArch 1.22.2 APK (`mods/10-update-emulators.sh:17`), so Nano can't read them **[C]**.

### The strategy in one paragraph

Work out each game's controls **on the build host**, from the cores' own sources and MAME's official game list, for the exact core versions Thimsy ships. Ship that as small per-core data files beside the overlay's other data. When the overlay opens over an arcade game, Nano looks the game up by its zip name and puts the game's own layer on top of what the overlay already reads (RetroArch binds, remap files, core options). The result: each Cube button is labelled with what it does in this game ("Jab Punch", "C", "Bomb"), on a drawing that matches the game's panel (6 buttons, Neo Geo row, twin stick, spinner, gun…). Where data is missing, today's generic row stays. Separately, a small number of settings make the cores' layouts better and consistent, so the map has a good layout to show.

### Decisions (recommended defaults; §13 has the full list)

| # | Decision | Recommended | Why |
|---|---|---|---|
| D1 | Turn on MAME's per-game button profiles (a MAME core option, off by default) | **Yes**, in the shipped MAME options file, and switched on once for existing installs (§6.3) | With it off, MAME puts Street Fighter's Jab on the bottom button and a kick on L1. With it on, a fixed list of 47 fighting games (Street Fighter, Darkstalkers, Marvel, Killer Instinct…) gets the same layout as FinalBurn Neo, Mortal Kombat gets the FBNeo layout too, and Tekken gets a 4-limb diamond. The other ~300 six-button games stay numbered **[C]**. MAME's Neo Geo layout changes too (D2) |
| D2 | Neo Geo face layout | **NEOGEO mini pad: A = Y, B = B, C = X, D = A** (left, bottom, top, right), in both cores | SNK's own pad, MAME's profile and FBNeo's "Modern" mode all use it. Today FBNeo uses A = B, B = A, C = Y, D = X (bottom, right, left, top), which `controller_layout_plan.md` §10 says to keep. One must give way. Either way, 11 Neo Geo games (Samurai Shodown, Last Blade…) get a different order from MAME's profile, and Thimsy's own per-game remap file evens them out (phase 5). **Decide before phase 1**, because D1 moves MAME's Neo Geo games to the mini layout straight away |
| D3 | Where per-game data comes from | **Generated at build time** from FBNeo source, libretro/mame source and MAME's `-listxml`; nothing read at run time from the internet | Exact for the shipped versions; works offline; licences are clear (§3) |
| D4 | Ship FBNeo-derived data | **Yes**, under FBNeo's licence, as its own file with the licence text beside it | The FBNeo core already ships under the same licence. The image must stay free and ask for no donations (it does today) **[C]** |
| D5 | Button names for MAME 2003-Plus games | **Use MAME's own names (the phase 3 parser) for the same set name; no copy of MAME 2003-Plus's `controls.c`**. Copy `controls.c` names only if the owner accepts the licence risk | The core's licence (MAME 0.78) says "You are not allowed to distribute a modified version", and the names came from the old controls.dat project, whose licence is unknown. Copying them into a separate file is weaker ground than "they already ship inside the core" (§3.2) |
| D6 | Never ship controls.ini / controls.xml / colors.ini, ArcadeDB, ScreenScraper or LaunchBox data | **Agreed** | No redistribution licence (§3.2) |
| D7 | Thimsy writes per-game RetroArch remap files at launch | **Only where the cores need evening out**: a device type (FBNeo Neo Geo games if D2 = mini; MAME 2003-Plus 6-button fighters) or button keys (MAME 2003-Plus Neo Geo and Mortal Kombat; MAME's 11 odd Neo Geo games; MAME's Neo Geo games if D2 = keep Classic). Never over a user's file | Most games need nothing written: the cores already do the right thing. The map says when a layout comes from Thimsy's file, not the user's |
| D8 | Second player | **Player 1 only, plus one note** about other pads' Coin and Start | Keeps the panel readable |
| D9 | Mahjong, hanafuda, gambling, keypad games | **Table only, with "needs a keyboard"** | 20+ keys; not playable on face buttons |
| D10 | Light guns on the touch screen | **Later phase** (phase 6) | Needs device checks of touch coordinates and gesture clashes |

### What changes for a player

- Opening the map over Street Fighter II shows the three punches on Y / X / L1 and the three kicks on B / A / R1, the same layout under FinalBurn Neo and MAME. The names are each core's own: "Weak / Medium / Strong Punch" in FinalBurn Neo, "Jab / Strong / Fierce Punch" in MAME (from phase 3).
- Over King of Fighters it shows the Neo Geo A-B-C-D row on the Cube's diamond, plus the AB/CD/ABC/BCD macro buttons FBNeo puts on the shoulders.
- Over Pac-Man it says "4-way stick". Over Robotron it shows two sticks. Over Arkanoid it says the spinner is the left stick.
- The panel always says how to insert a coin (Select) and start (Start), and how to reach the service menu where the core has one.
- If the game is unknown (homebrew, a core Thimsy has no data for), the panel is as today.
- The map always shows what the buttons do now. Where the two cores lay a game out differently (until phase 5 evens them out), each core's map is still right for that core.

### Phases (§10)

| Phase | What | Effort | Risk |
|---|---|---|---|
| 0 | Fix wrong rows and docs (FBNeo Neo Geo shoulders, badge order, device ids, the CPS HP/HK swap in `controller_layout_plan.md`); owner decides D1, D2, D5 | 1 day | low |
| 1 | Data format and lookup; MAME classes from `-listxml`; MAME profile table; MAME 2003-Plus layouts; D1 | 4-5 days | low |
| 2 | FBNeo per-game table from a host harness (no ROMs), with names; drift guard | 4-5 days | medium |
| 3 | Button names for MAME and MAME 2003-Plus; translated vocabulary | 3-4 days | medium |
| 4 | Panel drawings per class, header notes, Coin/Start/Service rows, P2 note | 3-4 days | low |
| 5 | Thimsy-owned per-game remaps that even out the cores (D2, D7), Game Options "Arcade layout", reading MAME's own input settings | 4-5 days | medium |
| 6 | Optional: touch light guns, turbo, mahjong touch panel, MAME4droid, Flycast NAOMI, an upstream libretro/mame change | 6-10 days | — |

Total: about 20-24 days for phases 0-5, plus 6-10 days for the optional phase 6 **[I]**.

Generators run on the host, never during an AOSP build (the WSL resource rule). Only phase 2 compiles anything: FBNeo's drivers and input code, thousands of files, so up to tens of minutes per core refresh **[I]**.

---

## 1. What exists today

### 1.1 How arcade games launch

| Nano system | Default player | Core |
|---|---|---|
| `arcade` | `mame.ra64.mamearcade` | libretro MAME, "MAME 0.289 sets" |
| `fbneo` | `fbneo.ra64.fbneo` | FinalBurn Neo |
| `neogeo` | `neogeo.ra64.fbneo` | FinalBurn Neo |

Sources: `mods/nano-systems.txt:64-66`, `mods/retroarch-cores.txt:52-55` **[C]**.

- Shipped arcade cores: `fbneo`, `mamearcade` (the default), `mame2003_plus` (MAME 0.78 sets, shipped but no system default). All are buildbot nightlies of 2026-11-27 (2026-11-24 when this plan was written), pinned by SHA-256 in `mods/retroarch-cores.lock` **[C]**.
- Nano's per-game emulator list also offers MAME 2010/2003/2000, HBMAME, FB Alpha 2012, Geolith, Flycast, DICE, Supermodel and standalones (MAME4droid, NEO.emu, Flycast, SUPER3) for `arcade`, `mame`, `cps1-3`, `neogeo` (P:17677-18100) **[C]**. None of those cores or apps ship; they work only if the user installs them.
- Nano's game record is `sys.gammaos.nano.launch_game`, `launch_game_core` and `launch_system` (a ROM path too long for a property goes in `/data/system/nano_launch_game.txt`); `launch_rom` and `launch_core` are only the fallback (`launchStateFrom`). The reader falls back to RetroArch's `content_history.lpl` when it is newer (`button_map_overlay_plan.md` §3.1, "Which core is running") **[C]**. `ctx.romPath` is already resolved, so the arcade key is the lower-cased stem of `ctx.romPath` (`stemOf` does not lower-case; `arcade::arcadeKey` does).
- **No remap files ship**: the remaps folder is empty and the core overrides have no `input_` keys (`button_map_overlay_plan.md` §3.1) **[C]**. **No arcade core options ship either [C]** (phase 0, 2026-12-01): the base RetroArch payload (`/system/etc/retroarch.tar.zst` of the build 43 AOSP tree's `system.img`, 18,475 entries, SHA-256 c6ec269a…) has no `*/MAME/*.opt`, no `*/FinalBurn Neo/*.opt`, no `MAME 2003-Plus` config folder (only its icons, overlay and database), no `.opt` or `retroarch-core-options.cfg` at all, and `sdcard/RetroArch/config/remaps/` is empty. Read with 7-Zip and bsdtar on Windows (WSL's thimsy-aosp distro did not start). From build 44 `mods/10-update-emulators.sh` adds `sdcard/RetroArch/config/MAME/MAME.opt` with `mame_buttons_profiles = "enabled"` (D1).
- So every arcade core runs on its defaults: FBNeo device **Classic** (RetroArch's plain RetroPad is forced to Classic, `retro_input.cpp:3564-3578`), MAME button profiles **off** (`libretro_core_options.h:388-400`) **[C]**.

### 1.2 What the overlay does today

- `retropad.json` gives `fbneo`, `mamearcade` and `mame2003_plus` `"perGame": true` and a generic map (P:75143-75255) **[C]**:
  - fbneo: B→btn-1, A→btn-2, Y→btn-3, X→btn-4, L→btn-6, R→btn-5, L2 "Fire 8", R2 "Fire 7", L3 "Fire 10", R3 "Fire 9", Select→Coin; a `neogeo`/`neogeocd` variant B→A, A→B, Y→C, X→D with the shoulders blank.
  - mamearcade: B, A, Y, X, L, R → btn-1..6, L3 "Button 7", R3 "Button 8"; a `neogeo` variant like FBNeo's.
  - mame2003_plus: B, A, Y, X, L, R → btn-1..6, L2/R2/L3/R3 → Button 7-10.
- The reader adds the note "Per-game layout" (P:14933). The badge shows only the first note, so an override or remap note hides it (P:12684-12685, `r.notes[0]`) **[C]**.
- Drawings: `arcade6` (stick, btn-1..6, Coin, Start) and `neogeo` (btn-a..d, Select, Start), CC BY-NC 4.0 project art (`ATTRIBUTION.md`) **[C]**.

### 1.3 Is today's generic row right?

| Core, game kind | Today's row | Reality | Verdict |
|---|---|---|---|
| mamearcade, any game, profiles off (the shipped state) | B1..B6 = B, A, Y, X, L, R; B7 = L3, B8 = R3 | Same: `button_mapping[]` default (`input_retro.cpp:207-231`), L3/R3 (`:1393-1406`) **[C]** | **Right order, generic names.** Street Fighter's layout is poor, but the map is truthful |
| mamearcade, Neo Geo in the `neogeo` folder, profiles off | A = S, B = E, C = W, D = N | Same **[C]** | Right. Becomes wrong the moment D1 turns profiles on (A = W, B = S, C = N, D = E, `input_retro.cpp:529-548`; 11 titles get layout B or C instead, §2.2) **[C]** |
| mamearcade, Neo Geo in the `arcade` folder | generic btn-1..4 | right buttons, wrong drawing | Drawing only |
| fbneo, games with no special handling | Fire 1 = B, 2 = A, 3 = Y, 4 = X, 5 = R, 6 = L, 7 = R2, 8 = L2 | Same (Classic, `retro_input.cpp:76-85`) **[C]** | Right, generic names |
| fbneo, Street Fighter-style 6-button (named punches/kicks, or CPS-2 with 5+ buttons) | Fire 1 on B | LP = Y, MP = X, HP = L1, LK = B, MK = A, HK = R1; 3x Punch = L2, 3x Kick = R2 (`:396-401`, `:2023-2027`, `:2374-2393`) **[C]** | **Wrong** |
| fbneo, Neo Geo | A-D right; shoulders blank | AB = R1, CD = L1, ABC = R2, BCD = L2 macros (`:2029-2038`) **[C]** | **Incomplete** |
| fbneo, Mortal Kombat 1-3, twin-stick, driving, ~150 other special cases (`:801-2330`) | generic | per game **[C]** | **Wrong** |
| mame2003_plus, RetroPad device (default) | B, A, Y, X, L, R, L2, R2, L3, R3 = B1..B10 | Same (`mame2003.c:~1100-1168`) **[C]** | Right order; the core itself shows per-game names |

So today the map is right in order for MAME and wrong for many FBNeo games. Turning on MAME profiles (D1) without updating the overlay would make MAME wrong too, so **D1 and the overlay's per-game layer ship together** (phase 1).

---

## 2. What the three cores do

### 2.1 FinalBurn Neo

- Each driver lists its inputs with names (`BurnInputInfo`, e.g. "P1 Weak Punch"). The libretro layer maps them to RetroPad buttons by name and by a table of ~150 per-game special cases, then sends those names to RetroArch as descriptors with "P1 " stripped (`retro_input.cpp:692-724`, `:2830-2840`, `:3188-3205`) **[C]**.
- The mapping depends on the **device type** chosen in RetroArch (Quick Menu > Controls > Device Type, saved only in a `.rmp`):

| FBNeo device | Id in `.rmp` (`input_libretro_device_p1`) | Column 3 (HP / HK) | Column 4 (3xP / 3xK) | Neo Geo A-B-C-D |
|---|---|---|---|---|
| Classic (default) | 5 | L1 / R1 | L2 / R2 | S, E, W, N; AB = R1, CD = L1, ABC = R2, BCD = L2 |
| Modern | 517 | R1 / R2 | L1 / L2 | W, S, N, E (NEOGEO mini); AB = R2, CD = R1, ABC = L2, BCD = L1 |
| 6-Button Panel | 261 | SF games as Classic (the column macros switch only for Modern). Numbered games in straight rows: Fire 1-6 = Y X L1 / B A R1 | L2 / R2, as Classic | W, N, L1, S; AB = E, CD = R1, ABC = R2, BCD = L2 |
| Mouse (ball only) / Mouse (full) | 773 / 514 | — | — | — |
| Lightgun / Analog Arcade Gun | 4 / 1029 | — | — | — |
| Pointer / Touchscreen | 6 / 262 | — | — | — |

  Ids from `retro_input.h:35-41` (`RETRO_DEVICE_SUBCLASS(base, n) = ((n+1) << 8) | base`) **[C]**. Column and FIRE macros `retro_input.cpp:59-85`, Neo Geo face buttons `:2356-2372` (Modern) and the generic FIRE path otherwise, Neo Geo macros `:2029-2038` (first bind wins) **[C]**. `button_map_overlay_plan.md` §3.1 lists "Modern 261", which is the 6-Button Panel id; writing it would select the wrong device **[C]**.
- The Street Fighter layout is not a list of games: FBNeo uses it for any game whose inputs include 3x Punch and 3x Kick macros (named punches and kicks) and for any CPS-2 game with 5 or more buttons (`:396-401`) **[C]**. Games with plain "Button 1-6" names, such as Killer Instinct (`src/burn/drv/midway/d_kinst.cpp`: `kinst`, `kinst2`, `kinst2uk`, all working), stay numbered: B, A, Y, X, R1, L1 **[C]**.
- Other per-game rules: Mortal Kombat HP = Y, LP = B, HK = X, LK = A, Block = L1, Run = R1 (`:1762-1793`); fire directions and "Right Stick" inputs go to the right stick (`:1658-1676`, `:2249-2287`); Rotate → L1/R1; Accelerator → R2, Brake → L2, Gear → R1 (`:2289-2310`); mahjong inputs go to keyboard keys (`:177`, `:2444+`) **[C]**.
- Service menu: core option `fbneo-diagnostic-input`, default "Hold Start" (`retro_common.cpp:230-251`) **[C]**.

### 2.2 libretro MAME (`mamearcade`, MAME 0.289)

- Sends RetroArch **only fixed, generic descriptors** ("A, B, X, Y, L, R …") for every game (`src/osd/libretro/libretro-internal/libretro.cpp:816-851`) **[C]**. RetroArch's Controls menu shows no game names for it.
- Game button k goes to `button_mapping[k-1]`: default B, A, Y, X, L, R; button 7 = L3, button 8 = R3; L2/R2 have no button (`input_retro.cpp:207-231`, `:1393-1406`) **[C]**.
- Pedals: R2 = gas (`IPT_PEDAL`), L2 = brake (`IPT_PEDAL2`); game buttons 1 and 2 also ramp them (`:1482-1500`). Twin sticks: the right stick, and also game buttons 1-4 (`:1460-1474`) **[C]**. These use `switch_ids[SWITCH_B/A/Y/X]`, which are the items built from `button_mapping[0..3]` (`:1351-1360`), so they are B/A and Y/A/X/B only with profiles off; with a profile they follow it **[C]**.
- Driving buttons are whatever `BUTTONn` the driver uses: OutRun's gear is `IPT_BUTTON3 PORT_NAME("Gear Shift") PORT_TOGGLE` (`mame/sega/segaorun.cpp:1257`), so it lands on **Y** **[C]**.
- **Profiles** (`Input_Binding`, `:217-~700`) apply only when `mame_buttons_profiles = enabled` (`:1547`; option default `disabled`, `libretro_core_options.h:388-400`; read at `libretro.cpp:422-430`) **[C]**. It is an if / else-if chain, so **the first match wins**: the name lists come before the Neo Geo source-file test at `:529` **[C]**. About 104 set names, each matched by name or parent:

| Profile (in chain order) | Game buttons 1-6 → RetroPad | Games |
|---|---|---|
| Four-button layout B | Y, X, B, A | Tekken 1-3, Samurai Shodown 64 and these **Neo Geo** titles: `kabukikl`, `lastblad`, `lastbld2`, `ninjamas`, `samsho`, `samsho2`, `samsho5`, `samsh5sp`, `wakuwak7` (Neo Geo A = W, B = N, C = S, D = E) (`:233-302`) |
| Four-button layout C | Y, X, A, B | 15 sets: `blandia`, `cybots`, `doa`, `doapp`, `jojo`, `jojoba`, `mmaulers`, `mtlchamp`, `plsmaswd`, `samsho3`, `samsho4`, `souledge`, `soulclbr`, `svg`, `vfremix` (`samsho3`/`samsho4`: A = W, B = N, C = E, D = S) (`:304-349`) |
| Tech Romancer | per game | `techromn` (`:351`) |
| 6-button fighters | Y, X, L, B, A, R | a fixed list of 47 parents: SF, SF Alpha/III/EX, Darkstalkers, Marvel/X-Men, Killer Instinct 1-2, Red Earth, Battle K-Road… (`:424-527`) |
| Neo Geo (source `neogeo`/`neopcb`) | Y, B, X, A, L, R | MVS games not in an earlier list (`:529-548`) |
| Mortal Kombat 1-3, UMK3, WWF | Y, L, X, B, A, R | (`:615-621`) |
| Others | per game | MK4, Tekken Tag, Virtua Fighter, Dark Edge, Slam Masters II, Toshinden 2, Ehrgeiz (`:352-600`) |

  MAME 0.289 has about 350 parent games with an 8-way stick and 6 buttons (`count6.py`: 349) **[C]**; outside the 47 listed they stay numbered B, A, Y, X, L, R even with profiles on. So FBNeo and MAME agree on the SF layout only for the listed sets.

- Other options: `mame_mame_4way_enable` (default disabled), `mame_lightgun_mode` (none/lightgun/touchscreen, default none) (`libretro_core_options.h:372-429`) **[C]**.
- Remaps made in MAME's own menu are saved to `<save folder>/mame/cfg/<set>.cfg` (`retro_init.cpp:108-153`, `:555-575`); format at https://docs.mamedev.org/advanced/ctrlr_config.html **[C]**. The save folder is the one RetroArch gives the core (`RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY` = `runloop_path_set_redirect`'s folder at v1.22.2: `savefile_directory`, or the content's folder when that is empty or `savefiles_in_content_dir`; then the content folder's name with `sort_savefiles_by_content_enable`, then the library name with `sort_savefiles_enable`, **on by default**, `config.def.h:917`) **[C]**, so on the Cube it is `RetroArch/saves/MAME/mame/cfg/` unless the player changed the sorting **[I, not seen on the device]** (corrected in phase 5; this said `RetroArch/saves/mame/cfg/`). Each `JOYCODE_1_BUTTONj` is the joystick item `ITEM_ID_BUTTON1 + j - 1`, which reads `button_mapping[j-1]` (j 1-6; 7 and 8 are L3 and R3, `input_retro.cpp:1351-1407`) **[C]**: the layout in effect, profile or not.

### 2.3 MAME 2003-Plus

- Device types: RetroPad 1 (numbered B, A, Y, X, L, R, L2, R2, L3, R3), **Fightstick** 257 (B1 = Y, B2 = X, B3 = R, B4 = B, B5 = A, B6 = R2), 8-Button 513, **6-Button** 769 (Y X L / B A R) (`mame2003.c:101-111`, `:735-790`, `:~1100-1168`) **[C]**. `button_map_overlay_plan.md` §3.1 calls 257 "Modern"; the core calls it "Fightstick" **[C]**.
- It sends per-game descriptors from `src/controls.c` (918 `ControlInfo` entries: 917 games plus `generic_ctrl`), "Originally derived from controls.dat Version=0.141.1" (`controls.c:1-6`; `retro_describe_controls()`, `mame2003.c:824-930`) **[C]**. The entries also hold long `control_details` prose from controls.dat, which Thimsy never ships in any case.
- Its own input remaps are saved in MAME 0.78's binary cfg format, which the overlay won't read **[I]**.

---

## 3. Data sources and licences

### 3.1 What ships, what is generated, what is read at run time

| When | What | From |
|---|---|---|
| **Build time (generated on the host, shipped as data)** | Per-game panel class (stick ways, buttons, players, analog controls) | MAME `-listxml` for the shipped MAME version (`mame0289lx.zip`, official release asset). Its `buttons` attribute is the highest `BUTTONn` index for `joy`/`stick` controls but a plain **count** for every other type (`infoxml.cpp:1792-1815`) **[C]**: outrun reports `paddle buttons="1"` though its one button is BUTTON3. So listxml alone places buttons only for stick games; dial, paddle, pedal, gun and trackball games need the phase 3 port parser for button positions |
| | MAME per-game RetroPad order, profiles on and off | Parsed from libretro/mame `input_retro.cpp` at the shipped commit |
| | MAME button names | Parsed from MAME driver `INPUT_PORTS` blocks (`PORT_NAME`) at the shipped commit (phase 3) |
| | FBNeo per-game RetroPad map and names, per device type | A host harness built from FBNeo's libretro input code at the shipped commit (phase 2) |
| | MAME 2003-Plus per-game button counts and device tables | Parsed from its `controls.c` and `mame2003.c`; names from MAME's `PORT_NAME` for the same set name (D5); `controls.c` names only if the owner accepts that risk |
| | Clone → parent map | `-listxml` (`cloneof`), FBNeo's dat, mame2003-plus's `metadata/mame2003-plus.xml` |
| **Run time (read by Nano when the map opens)** | Which game and core | `launch_rom`/`launch_core`, or `content_history.lpl` (existing) |
| | Device type, button remaps | the effective `.rmp` (existing reader) |
| | MAME profiles on or off | the `.opt` chain (existing reader; add the key) |
| | User remaps made inside MAME | `saves/mame/cfg/<set>.cfg`, then `default.cfg` (phase 5) |
| **Run time (written by Nano at launch, phase 5)** | Device type for the few classes that need it | Thimsy-owned per-game `.rmp`, only where no user file exists (§6) |
| **Never** | Querying any website from the device; reading RetroArch's memory or log; a patched RetroArch | — |

Rejected ways to get the running core's labels **[C]**:
- RetroArch network commands: `GET_STATUS` gives only the state (PAUSED or PLAYING), system, content base name and `crc32`; no descriptors; `network_cmd_enable` is off and would open UDP 55355 (`command.c:424-488`, `:1034-1072`, status line `:1052-1066`; `config.def.h:1466`).
- RetroArch's log prints descriptors only at debug level with verbose logging (`runloop.c:2117-2160`, `verbosity.c:390-397`). The descriptor text is the core's own English; only the RetroPad button names are localised. Diagnostics only, and useless for MAME, which sends only generic names.
- A patched RetroArch: Thimsy ships the upstream signed APK; a fork means its own signing and upkeep.
- A Nano helper that loads the core with the user's ROM to capture descriptors: exact, but costs RAM and seconds, needs BIOS paths, and SELinux access to RetroArch's core folder is uncertain **[U]**. Kept as an idea, not planned.

### 3.2 Licence verdicts

| Source | Licence | Ship? |
|---|---|---|
| MAME `-listxml` summary (classes, buttons, players) | Generated by MAME (GPL-2.0+, many files BSD-3-Clause, e.g. `infoxml.cpp`); factual data | **Yes**, with a MAME credit in `NOTICE` **[I, legal judgement]** |
| MAME `PORT_NAME` button names | same | **Yes** (generated) |
| libretro/mame profile table | MAME fork; `input_retro.cpp` has no licence header, so the repo's GPL-2.0+ applies **[C]** | **Yes** (generated) |
| FBNeo-derived names and maps | FBNeo licence (`src/license.txt`): no monetary gain, "You must make public any changes you make to the source code", include the text verbatim, no donation requests **[C]** | **Yes**, separate data file with `LICENSE.fbneo.txt` beside it; free image only; the harness source is published with the build repo (it is built from FBNeo code). README, NOTICE and ATTRIBUTION have no donation links today **[C]** |
| MAME 2003-Plus `controls.c` names | the repo's `LICENSE.md` is the MAME 0.78 licence: non-commercial, and "You are not allowed to distribute a modified version" (https://github.com/libretro/mame2003-plus-libretro/blob/master/LICENSE.md) **[C]**; content from controls.dat, whose own licence is unknown | **Not by default (D5).** Names come from MAME 0.289's `PORT_NAME` for the same set name instead. Copying `controls.c` names needs the owner to accept the risk; fallback is counts only |
| controls.ini / controls.xml / controls.json, colors.ini | the original files are "devoid of any license"; only changes made in the kpshek repo are Apache-2.0 (https://github.com/kpshek/ledblinky-controls-colors); project dead since 0.141.1 (2011) **[C]** | **No** (build-time cross-check at most) |
| ArcadeDB (adb.arcadeitalia.net) | site terms: attribution, one connection per IP, no redistribution grant (https://adb.arcadeitalia.net/service_scraper.php) **[C]** | **No**; manual QA reference only |
| ScreenScraper, LaunchBox, HyperSpin | site terms; no per-button data found **[U]** | **No** |
| Batocera `roms.toml`, `mame_controls.toml` | LGPL-3.0+ from the repo licence; the `.toml` files have no header (the `.py` files do) **[C]** | **No**; test cross-check only |
| libretro-database (CC-BY-SA-4.0), RetroArch common-overlays (CC-BY-4.0) | free | Not needed |

Records to add (phase 1-3, in the same change as the data):
- `NOTICE`: MAME data (GPL-2.0+/BSD-3-Clause); FBNeo's licence text verbatim, for the data **and** for the `fbneo` core that already ships. Neither `NOTICE`, `ATTRIBUTION.md` nor `README.md` mentions FBNeo or MAME today **[C]**; `plan_remove_unlicensed_files.md` §1.4 only says non-commercial cores are "fine for a free image" **[C]**. That gap exists without this plan.
- `NOTICE`: mame2003-plus and the controls.dat project, only if the owner chooses to copy `controls.c` names (D5).
- `ATTRIBUTION.md`: the new panel drawings (project art, CC BY-NC 4.0 like the existing ones).

---

## 4. Identifying the game

1. **Key:** the lower-cased file name of the ROM, without folder and without `.zip`/`.7z`, from `launch_rom` or the newest `content_history.lpl` entry. Look it up **in the running core's own table**, so FBNeo names, MAME 0.289 names and MAME 0.78 names never need converting.
2. **The name is reliable for arcade:** FBNeo and MAME find the driver by the zip's name, so a renamed zip doesn't run anyway **[I]**. No CRC matching is needed. (That would mean shipping ROM CRCs, 15-300 MB per core.)
3. **Clones:** a clone whose controls equal its parent's is stored as `=parent`; the lookup follows one step. A clone that differs (some regional sets change buttons) has its own line.
4. **Not found:** FBNeo's console sets (`md_`, `cv_`… prefixes and folders), homebrew, or a core with no table. The panel keeps today's generic row. For the `neogeo` system the Neo Geo class still applies (it comes from the system, not the game). Nano's catalogue does know `neogeocd` / `neogeocdjp`, but with NeoCD, Geolith and MAME4droid as players and no fbneo, so `retropad.json`'s fbneo `neogeocd` variant is still effectively unused **[C]** (corrected 2026-12-01; the shipped `mods/nano-systems.txt` has only `arcade`, `fbneo` and `neogeo`).
5. **Standalone MAME (MAME4droid, user-installed):** the same MAME table applies when its MAME version is close; game name from Nano's launch (phase 6) **[I]**.

---

## 5. Layout classes and the default Cube mapping

### 5.1 How common each class is (MAME 0.289, parent machines with coin slots)

| Class | Games | Class | Games |
|---|---|---|---|
| 8-way stick, 1-2 buttons | 1,081 | Twin stick | 64 |
| 8-way stick, 3-4 buttons | 1,014 | Dial / paddle | 385 |
| 8-way stick, 5-6 buttons | 372 | Trackball | 132 |
| 8-way stick, 7-9 buttons | 41 | Light gun | 169 |
| 4-way stick | 262 | Analog stick (flight) | 190 |
| 2-way stick | 222 | Pedal (driving) | ~29 + wheel games counted as dial |
| Neo Geo (source file) | 162 | Mahjong / hanafuda | 857 |
| Keypad | 742 | Gambling | 1,305 |
| Buttons only | 1,520 | Positional / rotary | 27 |

From `lx_stats.py` over `mame0289lx.zip` **[C]**. `-listxml` gives control types, stick ways and button counts (a highest index for sticks, a count otherwise, §3.1), but **no button names and no genre** (`infoxml.cpp:240-256`) **[C]**. Players: 1 player 4,746, 2 players 3,529, 3-4 players 483 **[C]**.

### 5.2 Default Cube layout per class

"Core" means the core already does this with Thimsy's defaults (plus D1 for MAME); nothing is written. Detection order in the generator: light gun → driving (pedal, or paddle + pedal) → dial/paddle → trackball → twin stick (`doublejoy` or two joysticks for P1) → analog stick → keypad/mahjong/gambling → stick + buttons (Neo Geo by source file or FBNeo hardware). A small hand-kept override list fixes misclassified games.

| Class | Cube layout | FBNeo | mamearcade (D1 on) | mame2003_plus | Drawing |
|---|---|---|---|---|---|
| 1-4 buttons, 8-way | Stick or D-pad; B1 = S, B2 = E, B3 = W, B4 = N; Start; Select = Coin | core | core | core | `arcade1`..`arcade4` |
| Buttons only (no stick; quiz, some sports and puzzle games: 1,520) | As 1-4 buttons without the stick; 5-6 buttons as "Other 5-6 buttons"; more than 6 go to the table strip | core | core | core | `arcade1`..`arcade4` / `arcade6` with the stick marked unused |
| **6-button fighter** (SF style) | LP = W, MP = N, HP = L1; LK = S, MK = E, HK = R1. FBNeo adds 3x Punch = L2, 3x Kick = R2 | core (Classic, 6-Panel; any game with punch/kick inputs or CPS-2 with 5+ buttons) | core only for the 47 listed sets (no 3x macros); the other ~300 six-button games stay numbered | `.rmp` device 769 (phase 5) | `arcade6` with names |
| **Neo Geo** (D2 = mini) | A = W, B = S, C = N, D = E; FBNeo macros AB = R2, CD = R1, ABC = L2, BCD = L1 (Modern columns) | `.rmp` device 517 (phase 5) | core (profile), except the 11 layout B/C titles (§2.2): `.rmp` button remap (phase 5) | `.rmp` button remap (phase 5) | `neogeo` |
| Neo Geo (D2 = keep FBNeo Classic) | A = S, B = E, C = W, D = N; AB = R1, CD = L1, ABC = R2, BCD = L2 | core | `.rmp` button remap per Neo Geo game (phase 5), e.g. for the mini profile: Cube B → RetroPad Y, A → B, Y → X, X → A **[I]**; the 11 layout B/C titles get their own remap | core | `neogeo` |
| **Mortal Kombat** 1-3, UMK3, WWF | HP = W, LP = S, HK = N, LK = E, Block = L1, Run / Block 2 = R1 | core | core | `.rmp` remap (phase 5) | `arcade6` with names |
| Killer Instinct 1-2 | as the 6-button fighter row (MAME profile) | core: numbered B, A, Y, X, R1, L1, generic names (no special case) **[C]**; a Thimsy remap to match MAME is open question 1 | core | — | `arcade6` |
| **Tekken** 1-3 (4 limbs) | LP = W, RP = N, LK = S, RK = E | — (not in FBNeo) | core | — | `arcade4` diamond |
| Other 5-6 buttons (not fighters) | numbered; FBNeo B5 = R1, B6 = L1 but MAME B5 = L1, B6 = R1 | core | core | core | `arcade6` numbered |
| 7-10 buttons | FBNeo B7 = R2, B8 = L2; mame2003_plus B7 = L2, B8 = R2; MAME B7 = L3, B8 = R3 | core | core | core | `arcade6` + table strip |
| **4-way** (Pac-Man, Donkey Kong) / **2-way** (Galaga) | D-pad first; left stick works too. Header note "4-way stick" | core | core. `mame_mame_4way_enable` would be per game, but a per-game `.opt` replaces `MAME.opt` entirely, so it must copy every key (including D1's) **[I]**; not planned | core | stick + note |
| **Twin stick** (Robotron, Smash TV) | Left stick or D-pad moves; right stick fires/aims. MAME also fires with game buttons 1-4 (Y/A/X/B with profiles off) | core | core | **[U]** | `twinstick` |
| **Driving** | Steer with left stick X; gas R2, brake L2. Gear: FBNeo R1 (`retro_input.cpp:2306`); MAME the driver's own button (OutRun: button 3 = Y). L2/R2 are digital on the Cube (on/off throttle); MAME also ramps the pedals with game buttons 1 and 2 (B/A with no profile) | core | core (from the per-game data, not a fixed row) | **[U]** | `driving` |
| **Dial / paddle / spinner** (Arkanoid, Tempest) | Left stick X (rate-based), D-pad left/right; fire = S | core (`fbneo-analog-speed`) | core | core | `dial` |
| **Trackball** (Centipede) | Left stick as a 2D rate; fire = S | core | core | core | `trackball` |
| Positional / rotary (Ikari Warriors) | Right stick aims where the core supports it; L1/R1 rotate | core | **[U]** | **[U]** | stick + note |
| **Light gun** | Today: stick aims (core default). Phase 6: touch screen (tap = trigger) only when the game is on the Cube's own screen. When the game is on a monitor (External Only, Mirror's TV, or Dual Screen with the monitor as main screen), touch guns are not supported: the stick aims | core / `.rmp` 262 or 1029 (phase 6) | `.opt` `mame_lightgun_mode` (phase 6) | **[U]** | `lightgun` |
| Analog stick (flight) | Left stick; buttons numbered | core | core | core | `flight` |
| Mahjong / hanafuda / keypad | Not playable on the pad. Table plus "needs a keyboard" | keyboard keys | MAME keyboard defaults | — | table only |
| Gambling / mechanical | "Not supported on a controller" | — | — | — | table only |

Evidence: §2.1-2.3 **[C]**; Batocera's schemes (`batocera_launch_libretro_mame`, `mame_controls.toml`: `sfsnes`, `mksnes`, `neomini`, `twinstick`, `qbert`) agree on the SF, MK and NEOGEO mini layouts **[C]**, so the recommended rows are the community consensus, not a Thimsy invention.

ABXY Swap is not involved: arcade layouts are by position, and the overlay's `PadModel` already handles the swap and remaps when it labels positions (`controller_layout_plan.md` §0, `button_map_overlay_plan.md` §4.2) **[C]**. The map is drawn for the pad that pressed the chord (`HOTKEYS.md:68`, `bmap_dev`) **[C]**, so an external pad gets its own positions; §10.1 tests both.

Limits:
- **Rotated games.** The map assumes the game's stick is not rotated. FBNeo's "Vertical mode" (`fbneo-vertical-mode`) rotates only the picture; `retro_input.cpp` has no rotation handling **[C]**. Whether MAME's `mame_rotation_mode` also turns the stick directions is **[U]**; if it does, the panel adds a "Rotated" note.
- **3-4 player games** (483 in MAME, e.g. TMNT, Gauntlet): the panel shows player 1 with the P2 note (D8); each extra pad is its own player **[I]**.

---

## 6. Per-game remaps and user overrides

### 6.1 What decides the layout, in order

1. **The user's own files always win.** A RetroArch game, content-folder or core remap (`<remapdir>/<library>/<set>.rmp`, `<folder>.rmp`, `<library>.rmp`; they don't stack, `button_map_overlay_plan.md` §3.1 item 4) **[C]**, MAME's own `cfg/<set>.cfg` (and `default.cfg`, for the game's own buttons only: review44 round 3, rr3-6), and a device type the user set in `retroarch.cfg` or a core, content-folder or game override (`input_libretro_device_p1` other than 1): RetroArch applies the game remap after the overrides, so an Auto device type of Thimsy's (517, 769) would replace it, and stands down instead (rr3-5). So do its button keys when that device type has the game's buttons elsewhere, as they are made for the plain RetroPad. Fight pad, which the user picks in Nano, is written.
2. **Thimsy-owned per-game remaps** written at launch (phase 5), only for: FBNeo Neo Geo games when D2 = mini (`input_libretro_device_p1 = "517"`), MAME 2003-Plus 6-button fighters (`"769"`), MK and Neo Geo button remaps for MAME 2003-Plus, button remaps for mamearcade's 11 layout B/C Neo Geo titles, and for all mamearcade Neo Geo games if D2 = keep Classic. Later, touch guns and turbo (phase 6).
3. **Core options:** `mame_buttons_profiles = "enabled"` in `MAME/MAME.opt` (D1).
4. **The core's built-in per-game logic** (FBNeo special cases, MAME profiles).

### 6.2 Rules for anything Thimsy writes

- Nano writes only when RetroArch is not running, just before the launch, and only if **no** user remap exists at any of the three levels for that core. Otherwise a Thimsy game file would silently hide a user's folder or core remap **[C, remaps don't stack]**.
- At every launch Nano also checks for the reverse case: a Thimsy-owned game file left from an earlier launch while the user has since saved a folder or core remap. Then Nano deletes its own game file (it still matches the sidecar record), so the user's file takes effect.
- A game without a remap of its own gets its content folder's. For a game beside `sf2.zip` in a folder `sf2` that is Thimsy's `sf2.rmp`, which would undo Core default and the user's device type or core remap there; Nano deletes it before such a game starts, and writes it again at the next start of `sf2`.
- Each write is recorded in the ownership sidecar `/data/system/nano_pads_owned.json` (file, keys, their values, hash), as `controller_layout_plan.md` §11 proposes, keyed `retroarch-remaps/<library>/<set>.rmp` (`remapRecordKey`), so the record follows the remap folder when Move Emulator Files takes it to the card and back (review44 round 3, rr3-2). Nano changes or deletes only a file that is still its own: its content still has the hash, or (review44 round 2, OWNER_DECISIONS_44.md rr2-1) it still sets the recorded values and otherwise only what RetroArch's own save on exit adds as it was in force (`remap_save_on_exit` is on by default and rewrites the file whenever a game closes). A file the user changed is theirs.
- If Merge Controllers' core `.rmp` (`controller_layout_plan.md` §9.3) lands, one writer must compose merge keys and arcade keys into the same per-game file.
- A remap with only the device key and no button keys leaves the buttons unchanged: `input_remapping_load_file` first calls `input_remapping_set_defaults(false)` and then changes a button only when its key is present (`configuration.c:6162`, `:6191-6198` at v1.22.2) **[C]**.
- A Thimsy `.rmp` may also carry turbo: 1.22.2 reads `input_turbo_enable`, `_mode`, `_bind`, `_button`, `_period` and `_duty_cycle` from the remap file itself (`configuration.c:6259-6265`) **[C]**.
- Thimsy never writes a per-game `.opt`: it replaces `MAME.opt` entirely, so it would drop D1's key unless every key were copied **[I]**.
- **Not written:** thousands of pre-made `.rmp` files in the payload, and MAME `.cfg` files (Batocera writes them at every launch, `controllers.py:234-276` **[C]**; MAME rewrites the cfg on exit together with DIP switches, which makes ownership hard **[I]**). Kept as a later option for 3x Punch on L2 in MAME and an SNES-style Killer Instinct layout.

### 6.3 D1: how profiles get turned on

- New images: `mame_buttons_profiles = "enabled"` in the payload's `RetroArch/config/MAME/MAME.opt`, added by a `mods/` step like the other RetroArch provisioning **[I]**.
- Existing installs: **"add only if absent" would do nothing.** At core deinit RetroArch writes every option's current value to the active `.opt` (`runloop_deinit_core_options`: `core_option_manager_flush` then `config_file_write`, `runloop.c:1033-1080`; also `core_options_flush`, `:5297`) **[C]**. So on any install where mamearcade has run once, `mame_buttons_profiles = "disabled"` is already in the file, and "disabled" can't be told apart from "never chosen" **[C/I]**.
- So the migration **overwrites `disabled` with `enabled` once**, when RetroArch is not running, in the release that ships D1, and records that in the sidecar. It never runs again: a player who turns profiles off afterwards keeps that. A per-game or folder `.opt` the user saved is not touched. The release notes say so. The owner accepts this as part of D1 (the alternative, new images only, leaves existing installs numbered).
- **The overlay always reads the effective value** from the `.opt` chain (game `.opt` → folder `.opt` → core `.opt`, P:14917-14920) **[C]**, so the map is right either way. A per-game `.opt` replaces the core `.opt` rather than merging **[I]**; the reader already follows that.

**D1 and D2 in time.** D2 must be decided before phase 1 ships, because D1 (phase 1) moves MAME's Neo Geo games to the mini layout straight away, while the Thimsy remap files that even the cores out come in phase 5:
- D2 = mini: from phase 1 to phase 5, MAME uses mini (except the 11 layout B/C titles) and FBNeo stays on Classic.
- D2 = keep Classic: from phase 1 to phase 5, MAME's Neo Geo games leave Classic; phase 5 brings them back with owned button remaps.

In both cases the map is right for each core throughout (it reads the per-game data and the effective files). To close the gap sooner, the Neo Geo part of the phase 5 writer can move into phase 1 (about +2 days) **[I]**.

### 6.4 Settings

- Game Options (per game, phase 5): **Arcade layout**: Auto (the class default) / Core default (numbered) / Fight pad (FBNeo Modern, MAME 2003-Plus Fightstick). Choosing anything writes or removes only Thimsy-owned files.
- Settings → Gamepad Settings: **Neo Geo layout**: NEOGEO mini / Classic (FBNeo's default), defaulting to D2. It changes which owned `.rmp` files phase 5 writes for both cores.
- A global "Fight pad" option for players with 6-button external pads is an open question (§13 Q5).

---

## 7. Overlay changes

### 7.1 Data files

- **Changed in phase 1 (2026-12-01):** not a patch prebuilt. The tables (and from phase 2 `LICENSE.fbneo.txt`) are committed in the build repo under `mods/buttonmap-arcade/` and installed into `/system/etc/nano_xmb/buttonmap/arcade/{fbneo,mame,mame2003_plus}.tsv` by `mods/51-buttonmap-arcade.sh`, the way `50-nano.sh` writes `nano_xmb/daijishou`. A core lock refresh then needs no AOSP rebuild, the drift guard reads the headers directly, and the Linux build takes the same files. `/data/system/nano_xmb/buttonmap/arcade/` is checked first, like the other `nano_xmb` assets. Only `arcade_terms.txt` (phase 3) and the strings go into the patch.
- One game per line, **sorted by set name**, so Nano finds a line by binary search with `pread` and keeps nothing in memory.
- Header lines: `#core`, `#lockSha256` (the `.so.zip` hash from `mods/retroarch-cores.lock`, for the build check), `#soSize` and `#soSha256` (the unzipped `.so` the image ships, for the device check; "-" until `merge.py --cores` reads the cached zip), `#upstream` (commit), `#mame` (listxml version), `#generator`, `#licence`, `#columns`.
- Named layouts: `#layout sf6 y,x,l,b,a,r`, `#layout neo4 y,b,x,a`… (game button k → RetroPad id, `-` for none, plus macros such as `r2=3xP`).
- Game line: `set ⇥ parent ⇥ class ⇥ players ⇥ ways ⇥ buttons ⇥ layout ⇥ labels ⇥ extras`.
  - FBNeo: `layout` per device, `c:<name>;m:<name>;6:<name>`.
  - MAME: `on:<name>;off:<name>` (profiles on/off).
  - MAME 2003-Plus: per device 1/257/513/769 (these are fixed tables, so the game line needs only `buttons` and `labels`).
  - `buttons` = `N` when N is the highest button index (joy and stick controls; positions 1..N are the game's), `~N` when it is only a count (every other control type: phase 3 places those).
  - `labels` = `Jab Punch|Strong Punch|…` in game-button order; empty = generic. Trailing empty fields are left out.
  - `extras` = `l3=Service`, `pedal1=r2`, `dial`, `gun`…
  - A clone equal to its parent: `set ⇥ =parent`.
- Size: MAME's class summary alone is 903 KB JSON / 102 KB gzip for 19,224 games (`listxml_size.py`) **[C]**; FBNeo P1 names 297 KB JSON / 49 KB gzip for 9,753 games with 1,808 unique input lists (`fbneo_size.py`) **[C]**. TSV with shared layouts should total about 0.6-1.5 MB **[I]**. No JSON DOM is built.

### 7.2 How the reader composes the map

Over a `perGame` core with a known ROM, `readRetroArch` (P:~14900-15000) does:

1. Cube control → RetroPad: unchanged (binds, autoconfig, `.rmp` button keys).
2. RetroPad → game button: from the game's line, for the effective FBNeo device (`.rmp`, default Classic), MAME profile state (`.opt`), or MAME 2003-Plus device. Then MAME `cfg` remaps on top (phase 5).
3. Game button → name: the game's label if any, else the class vocabulary, else "Button n".
4. Drawing: the game's class drawing (§7.4); `neogeo` for Neo Geo hardware.

New pure module `nano/NanoButtonMapArcade.h/.cpp` (host-tested; C++17 and POSIX only, so drastic-nano, the host harness and the Linux build share it; it must not use tinyxml2, which drastic-nano does not link): `arcadeKey(romPath)`, `tableFor(core)`, `lookupArcadeGame(path, set, *out, *hdr)` (follows the parent one step), `layoutFor(game, header, core, device, profilesOn)`, `fbneoDevice(id)`, `classWords(cls)`; `mameCfgRemap(text, layout)` comes with phase 5. The tables' folder reaches the reader as `ReaderEnv.arcadeDir`, which `NanoMenuButtonMap.cpp bmapLoadAssets` fills; drastic-nano's `DnButtonMap` leaves it empty (no arcade layer). Without a `.rmp` the reader's device is 1 (`RETRO_DEVICE_JOYPAD`), which FBNeo treats as Classic (5). Game labels go into `EmuBind`'s existing `name` field, "the console's name for it when not the art's" (P:16250), as the reader already does for text rows with `bindFor(&res.binds, "", name)` (P:14978) **[C]**; no new field.

### 7.3 Labels

- Game labels as the core names them, "P1 " stripped: "Jab Punch", "Weak Kick", "Shot", "Bomb", "Button A".
- MAME 2003-Plus games use MAME 0.289's names for the same set name (D5) **[I: button numbers rarely change between versions; the generator flags sets whose button count differs and leaves those generic]**. Only if the owner chooses `controls.c` names: drop the core's "B1: " prefix.
- Labels longer than the art's label box go to the table strip, as today (layout tests cover it).
- MAME labels never borrowed from another core by default (open question Q3). **Changed 2026-12-02 (Q3 answered A, §15.6):** FinalBurn Neo's names label reviewed Capcom sets under MAME and MAME 2003-Plus where FinalBurn Neo provably numbers the buttons the same, and Thimsy's own names table labels popular games no source names; the header says where the names come from.

### 7.4 Drawings per panel class

New project drawings (CC BY-NC 4.0, generated with `work/controller-art`, following the anchor contract in `button_map_overlay_plan.md` §6.3). Class names follow ES-DE's controller badges (`joystick_arcade_no_buttons`, `joystick_arcade_no_buttons_twin`, `joystick_arcade_1_button` … `joystick_arcade_6_buttons`, `lightgun_generic`, `steering_wheel_generic`, `spinner_generic`, `trackball_generic`, `flight_stick_generic`; ES-DE `BadgeComponent.cpp`) **[C]**.

| Drawing | Anchors (new ones in bold) |
|---|---|
| `arcade1`..`arcade4` | `stick-l`, `btn-1`..`btn-4`, `btn-coin`, `btn-start` |
| `arcade6` (existing) | as today |
| `neogeo` (existing) | as today |
| `twinstick` | `stick-l`, `stick-r`, `btn-coin`, `btn-start` |
| `dial` | **`dial`**, `btn-1`, `btn-2` |
| `trackball` | **`trackball`**, `btn-1`..`btn-3` |
| `lightgun` | **`gun`**, `btn-1`, `btn-2` |
| `driving` | **`wheel`**, **`pedal-gas`**, **`pedal-brake`**, **`btn-gear`** |
| `flight` | `stick-l`, **`throttle`**, `btn-1`..`btn-4` |
| mahjong, keypad, gambling | table only |

- The reader's `anchorLike` prefixes (`:693`) gain `dial`, `trackball`, `gun`, `wheel`, `pedal`, `throttle`.
- Header notes: "4-way stick", "2-way stick", "Spinner: left stick", "Aim: right stick".
- If the ES-DE gamelist has a `<controller>` for the game (parsed by `NanoThemeEngine.cpp`, P:~71076 **[I]**), it may override the class (open question Q6).

### 7.5 Remaps shown

- `.rmp` button remaps and device: already read; now they also select the game layout.
- MAME `cfg/default.cfg`, then `cfg/<set>.cfg` over it (phase 5): each `<port type="P1_BUTTONk"><newseq type="standard">JOYCODE_1_BUTTONj</newseq>` is inverted through the active layout (a sequence without a `JOYCODE_1_BUTTONj`, such as NONE, a key or another pad, leaves the button off the pad; each `OR` alternative counts, one of two buttons held together is on neither, an input after `NOT` is no press, and a pad button that then presses two game buttons shows both; XML comments are skipped). Read capped at 256 KB; a file that is not a MAME cfg changes nothing. Badge note "MAME input settings: sf2.cfg".
- MAME 2003-Plus binary cfg: not read; noted as a limit.
- Unsaved changes made in RetroArch's menu are invisible (as for every core, `button_map_overlay_plan.md` §3.1 item 8).

### 7.6 Players, Coin, Start, Service

- The panel labels the pad in hand as player 1 (the reader uses `input_player1_*`).
- Select is **Coin** in all three cores (MAME COIN1 default includes `JOYCODE_SELECT_INDEXED(0)`, `inpttype.ipp`; FBNeo maps coin/select to Select; MAME 2003-Plus names it "Coin") **[C]**. New hint line: "Insert a coin with %s, then press %s".
- With two or more pads: "Each pad is its own player; its Select and Start are that player's Coin and Start" **[C for MAME]**. A P2 page is open question Q4.
- Service menu row in the hotkeys section: FBNeo "Hold Start" (from `fbneo-diagnostic-input`'s effective value). MAME's Service/Test are keyboard keys (F2 clashes with Thimsy's RetroArch save-state key, `HOTKEYS.md:219`) **[C]**: hidden for now, open question Q7.
- RetroArch's Select hotkey-enable chords (Select + L2/R2/R1) already appear in the hotkeys section. Select also inserts a coin when used that way; harmless **[I]**.

### 7.7 When data is missing

| Case | Panel |
|---|---|
| Game not in the table | Today's generic row; "Per-game layout" moved to the front of the notes (fixes the hidden-badge bug) |
| Game found, no names | Correct buttons, class words or "Button n" |
| No ROM path (launched outside Nano, no history) | Generic |
| Core has no table (MAME 2010, HBMAME, Geolith…) | No arcade layer; the existing "no map" path |
| Table built for a different core version | Shown, with the note "Made for an earlier version of this core" when the installed core's file size differs from the `#soSize` in the table header (§7.1). Nano only `stat`s the file, never hashes it. If Nano can't read RetroArch's core folder, no note **[I]** |

Badge sources replace "Per-game layout": "FinalBurn Neo's layout for this game", "MAME button profile", "Thimsy's layout for this game" (the effective `.rmp` matches its record in the ownership sidecar), "From your remap file" (any other `.rmp`), "Generic (game not in Thimsy's list)".

### 7.7a Which screen

Arcade adds nothing new here: the map opens where the existing overlay opens and is drawn at the same sizes (720x720 panel; centred on a monitor in External Only and Mirror, `button_map_overlay_plan.md:1018`). In Dual Screen it follows the controller's main screen once `dual_screen_43_plan.md` lands **[I]**. Phase 4's new drawings get the same size tests, and §10.1 has a monitor row.

### 7.8 Translation

- Game labels stay in English. A vocabulary of frequent terms is translated: Coin, Start, Service, Test, Weak/Medium/Strong Punch/Kick, Jab, Punch, Kick, Jump, Shot, Fire, Bomb, Attack, Special, Guard, Block, Run, Accelerate, Brake, Gear, Trigger, Reload, Pedal, Spinner, Trackball, Steering wheel, Stick.
- The generator counts label frequency and writes `buttonmap/arcade_terms.txt`; the terms join `uiStrings()` (P:12053) in a new arcade group; `i18n_check` enforces all 21 translation files (P: 21 `ps3xmb/i18n/*.json`) **[C]**; a unit test checks that `arcade_terms.txt` ⊆ `uiStrings()`.
- `bmap::translate` matches whole strings only; anything else stays as is. RTL goes through NanoBidi as today.
- New UI strings: the coin hint, "Player %s", "4-way stick", "2-way stick", "Spinner: left stick", "Aim: right stick", "Needs a keyboard", "Not supported on a controller", "MAME input settings: %s", "Button profiles off (core option)", and the badge sources above.

### 7.9 Cost on the device

- Lookup: about 20 `pread`s of 4 KB, under 2 ms; a MAME cfg read under 1 ms **[I]**. Nothing stays in memory.
- New SVGs 1-2 KB each; `controllers.json` grows about 30 KB **[I]**. Rendering unchanged (one raster per open).

---

## 8. Cores and emulators covered

| Core / emulator | Shipped | Coverage | How |
|---|---|---|---|
| FinalBurn Neo (`fbneo`) | yes | full, phase 2 | Harness table per device; names from the drivers |
| libretro MAME (`mamearcade`) | yes (default) | layouts phase 1, names phase 3 | Profile table + `-listxml`; `PORT_NAME` parser; MAME cfg reader |
| MAME 2003-Plus (`mame2003_plus`) | yes | phase 1 (layouts), phase 3 (names, D5) | `controls.c` counts + device tables; MAME 0.289 names |
| Flycast NAOMI / Atomiswave | `flycast` core ships (`retroarch-cores.txt:44`); NAOMI/AW aren't Nano systems | existing fixed row (`button_map_overlay_plan.md` §3.1) | Same pattern later, from Flycast's NAOMI input tables (phase 6) **[I]** |
| MAME4droid 2024 (standalone) | no (user-installed; offered per game, P:17677-18100; BIOS slot, P:5690-5712) | none until phase 6 ("no map", as today) | Phase 6: the MAME table plus its MAME XML cfg with the same parser; paths **[U]** |
| MAME 2010/2003/2000, HBMAME, FB Alpha 2012, Geolith, DICE, Supermodel, NEO.emu, SUPER3 | no | none | "No map" or the system's generic row |

---

## 9. Generators and keeping them in sync

- Location: `tools/arcade-inputs/` in the build repo: `mame_listxml.py`, `mame_profiles.py` (parses `input_retro.cpp`), `mame_portnames.py` (phase 3), `fbneo_dump.cpp` + `build_fbneo_dump.sh` (phase 2), `mame2003p.py`, `merge.py` (writes the TSVs).
- Run from `scripts/refresh_cores.sh` when `mods/retroarch-cores.lock` changes, on the host, never while an AOSP build runs.
- **FBNeo harness** (phase 2): compile FBNeo's `burn` drivers and `src/burner/libretro/` at the shipped commit, without the `link.T` export list (tens of minutes; host only, never during an AOSP build). No ROMs are needed: `retro_load_game` builds the inputs before any ROM is touched (`nMaxPlayers = BurnDrvGetMaxPlayers(); SetDefaultDeviceTypes(); InputInit(); SetControllerInfo();`, `libretro.cpp:2263-2272`; `BurnDrvInit` comes only at `:2417`) **[C]**. For each arcade driver, with a stub `environ_cb` capturing `RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS`:
  1. `nBurnDrvActive = i; nMaxPlayers = BurnDrvGetMaxPlayers(); SetDefaultDeviceTypes(); InputInit(); SetControllerInfo();` (`SetControllerInfo` sets `nMaxControllers`; without it `retro_set_controller_port_device` ignores the port, `retro_input.cpp:3582`) **[C]**.
  2. For Classic, Modern and 6-Panel: `retro_set_controller_port_device(0, id)`, then call `RefreshControllers()` directly. It is static, and the port call runs it only once `bControllersSetOnce` is set (`:3248-3257`, `:3586`) **[C]**, so the harness is compiled into the same unit or the function is exposed for it.
  3. Skip the load path's `BurnDrvIsWorking` check (`libretro.cpp:2240`), so non-working sets are covered too **[C]**.
  Fork per driver so a crash costs one game. Gun games come out wrong without a running driver (`BurnGunIsActive`); class them from their input names instead **[I]**. The harness source is published with the build repo, as FBNeo's licence requires for changes to its code **[C]**.
- **MAME names** (phase 3): a Python parser of `INPUT_PORTS_START` blocks (`PORT_START`, `PORT_INCLUDE`, `PORT_MODIFY`, `PORT_BIT`, `PORT_NAME`, `PORT_PLAYER`). 7,643 of 17,507 `IPT_BUTTONn` lines carry a `PORT_NAME` across 595 files **[C]**; the parser should be 85-90% right and misses device-slot ports **[I]**. It is checked against FBNeo's names for sets both have (test only). An exact alternative is a ~30-line patch to MAME's `infoxml.cpp` emitting `<field name type player>`, which needs a full MAME compile (hours) once per MAME version **[I]**; open question Q2.
- **Which upstream commit a core is:** read from the core zip as strings, never run: FBNeo `library_version` ("v%x.%x.%x.%02x GIT_DATE GIT_VERSION", `libretro.cpp:464-477`), MAME `build_version`, mame2003-plus `GIT_VERSION` (`mame2003.c:177-180`) **[C source]**. Whether buildbot nightlies fill these in is unknown **[U]**.
- **Drift guard:** each TSV header carries the lock SHA-256 (of the `.so.zip`) and the size and SHA-256 of the unzipped `.so`. `mods/10-update-emulators.sh` fails when a shipped core's lock hash and its table's header differ, with an `ALLOW_STALE=1` override. On the device, Nano compares only the installed `.so`'s size with `#soSize` (§7.7). FBNeo's special cases change often, so the tables are regenerated with every lock refresh **[I]**.

---

## 10. Phases

### Phase 0: fix what is wrong now (1 day, low risk)

- `retropad.json` fbneo Neo Geo variant: R1 "AB", L1 "CD", R2 "ABC", L2 "BCD" (Classic) **[C]**.
- Badge: show "Per-game layout" even when an override or remap note exists (join two notes, or put it first).
- `button_map_overlay_plan.md` §3.1: FBNeo Modern = 517 (261 is 6-Button Panel); MAME 2003-Plus 257 is "Fightstick".
- `controller_layout_plan.md` §10 CPS row: "HP R1, HK L1" is wrong; FBNeo Classic and the MAME profile give HP = L1, HK = R1 (`retro_input.cpp:65-66`, `input_retro.cpp:521-527`) **[C]**. The Neo Geo row needs updating after D2.
- Read the payload's `retroarch.tar.zst` for existing arcade `.opt`/`.rmp` files (read only).
- Owner decides D2 (and D1, D5) before phase 1 starts (§6.3).
- Tests: the arcade golden scene updated for the Neo Geo shoulders; a badge test with an override note.

### Phase 1: data, lookup, MAME layouts, D1 (4-5 days, low risk)

- Generators: `mame_listxml.py`, `mame_profiles.py` (the whole if / else-if chain in order, first match wins, name and parent), `mame2003p.py` (device tables, counts), `merge.py`; TSV format; licence headers. Phase 1 places buttons only for stick and buttons-only games; dial, paddle, pedal, gun and trackball games get their class and drawing but numbered buttons stay generic until phase 3's port parser (listxml's `buttons` is a count for them, §3.1).
- Nano: `NanoButtonMapArcade` lookup; reader composition (§7.2) with class words and "Button n"; `mame_buttons_profiles` in `optionKeys`; data dir in `ReaderEnv`.
- D1: `MAME.opt` in the payload and the one-time overwrite migration (§6.3).
- Tests (host): lookup (hit, clone → parent, miss, malformed line, unsorted file rejected); MAME profile on/off for `sf2`, `kof98`, `samsho2` (layout B), `samsho4` (layout C), `mk2`, `tekken3`, `pacman`; migration (no `.opt`, `.opt` with `disabled`, already migrated, user's per-game `.opt` untouched); generator unit tests on a small listxml and an `input_retro.cpp` excerpt; T2 extended: every `perGame` core has a table; goldens: `sf2` under MAME with profiles on and off, `kof98` under MAME.

### Phase 2: FBNeo table (4-5 days, medium risk: harness)

- `fbneo_dump.cpp` harness; Classic/Modern/6-Panel layouts and names; drift guard in `10-update-emulators.sh`.
- `NOTICE`: FBNeo licence text (for the core too); `LICENSE.fbneo.txt` beside the data.
- Tests: harness output compared with hand-checked games (`sf2`, `ssf2t`, `kof98`, `mslug`, `mk`, `kinst`, `robotron`, `outrun`); device switching from a fixture `.rmp` (5/261/517), including Neo Geo under 6-Panel; golden `sf2` under FBNeo Classic and Modern.

### Phase 3: names for MAME and MAME 2003-Plus; vocabulary (3-4 days, medium risk: parser accuracy)

- `mame_portnames.py` with a cross-check report against FBNeo names; it also gives button positions for dial, paddle, pedal, gun and trackball games (e.g. OutRun's gear on button 3). MAME 2003-Plus names from the same parser by set name (D5).
- `arcade_terms.txt` and the translations; `i18n_check`.
- Tests: parser fixtures (`PORT_INCLUDE`, `PORT_MODIFY`, missing names); label clean-up; long-label layout test.

### Phase 4: drawings and panel text (3-4 days, low risk)

- New SVGs (§7.4) and `controllers.json` entries; header notes; coin hint; P2 note; FBNeo service row.
- Tests: layout tests at all sizes for each new drawing; goldens for twin stick, dial, driving, light gun and a mahjong table.

### Phase 5: Thimsy-owned remaps, settings, MAME cfg (4-5 days, medium risk: user files)

- Launch-time writer (§6.2) with the sidecar; Neo Geo layout setting; Game Options "Arcade layout".
- MAME `cfg` reader (§7.5).
- Tests: writer never touches a user file at any of the three levels; an owned game file is deleted when a user folder or core remap appears; reset deletes only owned files; content-hash mismatch leaves the file alone; badge "Thimsy's layout" vs "From your remap file"; cfg inversion through each profile; a 256 KB cap test.

### Phase 6 (optional, 6-10 days)

- Light gun on the touch screen (FBNeo 262 / MAME `touchscreen`) only when the game is on the Cube's screen; on a monitor (any mode, Dual Screen included) touch guns are unsupported and the stick aims. Check Nano's two-finger gestures don't clash with FBNeo's two-finger "button 2".
- Turbo on R1 per game, in the Thimsy-owned per-game `.rmp` (1.22.2 reads the turbo keys from it, §6.2) **[C]**; no override `.cfg` needed.
- Mahjong touch panel (a Thimsy-drawn RetroArch overlay sending the cores' keyboard keys).
- MAME4droid cfg reader; Flycast NAOMI tables.
- An upstream libretro/mame change so the core sends real descriptors (then RetroArch's own Controls menu shows names too).

### 10.1 On-device test steps

For each game: launch it from Nano, open the map (Anbernic + bottom button), compare with the game's own behaviour, and for FBNeo and MAME 2003-Plus with RetroArch Quick Menu > Controls; for MAME with its own input menu (Tab via the keyboard or MAME's menu).

FBNeo rows launched from the `arcade` folder need FBNeo picked as that game's emulator (the folder defaults to mamearcade). "From" is the first phase whose build can run the row.

| From | Class | Games (set names) | Cores | Check |
|---|---|---|---|---|
| 0 | Neo Geo shoulders, badge | `kof98` with a RetroArch override saved | fbneo | AB R1, CD L1, ABC R2, BCD L2; "Per-game layout" still in the badge |
| 1 | 1-4 buttons, 8-way | `ffight` (listxml says 3 buttons, the `cps1_3b` ports), `1942` | fbneo, mamearcade | Attack S, Jump E |
| 1 | 6-button fighter | `sf2`, `ssf2t`, `sfa3`, `sfiii3` | all three (mame2003_plus from phase 5) | LP W, MP N, HP L1, LK S, MK E, HK R1; FBNeo 3xP L2 |
| 1 | 6-button fighter not in MAME's lists | `taotaidoa`, the 6-button set (FBNeo names its inputs Weak … Strong Punch/Kick; in no MAME profile) **[C]**. `taotaido` itself is the 2-button version: 3 buttons in both cores **[C]** (corrected in phase 2) | fbneo, mamearcade | FBNeo SF layout; MAME numbered; each map matches its core |
| 1 | Neo Geo | `kof98`, `mslug` | fbneo (neogeo folder, and arcade folder with FBNeo picked), mamearcade | D2 layout (FBNeo from phase 5 if mini); FBNeo macros on the shoulders |
| 1 | Neo Geo, MAME layout B/C | `samsho2`, `samsho4` | mamearcade | map shows the layout B / C order; after phase 5, the D2 layout |
| 1 | Mortal Kombat | `mk2`, `umk3` | fbneo, mamearcade | Block L1, Run R1 |
| 1 / 2 | Killer Instinct | `kinst` | mamearcade (1), fbneo (2) | MAME profile layout; FBNeo numbered B A Y X R1 L1 |
| 1 | Tekken | `tekken3` | mamearcade | 4-limb diamond |
| 1 | 4-way / 2-way | `pacman`, `dkong`, `qbert`, `galaga` | fbneo, mamearcade | "4-way stick" / "2-way stick" note (from phase 4) |
| 1 | Twin stick | `robotron`, `smashtv` | fbneo, mamearcade | right stick fires |
| 2 / 3 | Driving | `outrun` | fbneo (2), mamearcade (3) | R2 gas, L2 brake; gear R1 under FBNeo, Y under MAME |
| 1 | Dial | `arkanoid`, `tempest` | fbneo, mamearcade | left stick spins |
| 1 | Trackball | `centiped` | fbneo, mamearcade | left stick rolls |
| 1 | Light gun | `opwolf`, `ptblank` | fbneo, mamearcade | stick aim; touch in phase 6 |
| 2 | Shmup | `ddonpach`, `batsugun` | fbneo | buttons 1-3 on S, E, W; FBNeo names them "Button 1-3" (generic); since §15.6 Thimsy's own names "Shoot", "Bomb" on `ddonpach` (the header says "Button names written by Thimsy"); `batsugun` stays generic (its order in FinalBurn Neo is not proven) |
| 1 | 3-4 players | `tmnt`, `gauntlet` | fbneo, mamearcade | player 1 panel; P2 note (from phase 4); a second pad's Coin/Start work |
| 1 | Mahjong | `mjsister` | mamearcade | table + "needs a keyboard" |
| 1 | Not in the table | a homebrew zip in `fbneo` | fbneo | generic row, badge first |
| 1 | D1 migration | `sf2` on an install with no `MAME.opt`, one with `disabled`, and one with a user per-game `sf2.opt` | mamearcade | first two: profiles on after the update; the per-game `.opt` wins and the map says profiles off |
| 1 | User remap | `sf2` with a RetroArch game remap saved | fbneo | map follows the remap; Thimsy writes nothing |
| 1 | Device type | `sf2` with Device Type = Modern saved | fbneo | HP R1, HK R2 |
| 1 | External pad, ABXY Swap | `sf2` with an Xbox pad (chord pressed on it); then the Cube with ABXY Swap on | fbneo | map drawn for the pad that pressed the chord; positions, not letters, keep the layout |
| 1 | 6-button external pad | `sf2` with a 6-button pad (e.g. a Saturn-style USB pad) | fbneo | map follows that pad's positions (Q5) |
| 4 | Monitor | `sf2` and `robotron` in External Only, Mirror and Dual Screen | fbneo | map on the controller's screen, centred, nothing clipped |
| 5 | Owned remap lifecycle | `kof98` with D2 = mini: launch (owned 517 file written); quit (RetroArch saves it again); relaunch; save a core remap in RetroArch; relaunch; delete it; Game Options "Arcade layout" Core default | fbneo | owned file written, badge "Thimsy's layout", still Thimsy's after RetroArch's save; user's core remap wins and the owned file is gone; Core default removes only Thimsy's file of that game (no global reset: rr2-8) |
| 5 | MAME cfg | `sf2` with a button changed in MAME's menu | mamearcade | map follows `sf2.cfg` |

---

## 11. Corrections to other documents (to apply in phase 0)

| Document | Line / section | Correction |
|---|---|---|
| `controller_layout_plan.md` | §10, CPS row (`:558`) | HP = L1, HK = R1 (not R1/L1) **[C]** |
| `controller_layout_plan.md` | §10, Neo Geo row (`:557`) | Update after D2 |
| `button_map_overlay_plan.md` | §3.1, device subclass list | FBNeo Modern 517, 6-Panel 261; MAME 2003-Plus Fightstick 257 **[C]** |
| `button_map_overlay_plan.md` | §3.1, "Which core is running" | `GET_STATUS` does carry the content's base name (`command.c:1034-1072`); still off and without descriptors **[C]** |
| `button_map_overlay_plan.md` | §3.1, fbneo evidence bullet | Neo Geo macros on the shoulders; MAME profiles (D1) |
| `retropad.json` | fbneo `neogeo` variant | Shoulder macros (phase 0) |

---

## 12. Risks

1. **Nightly drift.** The tables are right only for the pinned commits. Mitigation: lock hash in each header, the build check, regeneration with every refresh. Users who update cores in RetroArch get the "earlier version" note when the installed `.so`'s size differs from the table's `#soSize` and Nano can read RetroArch's core folder (§7.7); otherwise no note **[I]**.
2. **FBNeo harness feasibility.** Some drivers may expect init state; fork per driver and fall back to generic for failures. Gun detection needs class data **[I]**.
3. **MAME name parser accuracy** (~85-90%) **[I]**. Mitigation: FBNeo cross-check; generic names when unsure.
4. **D1 changes gameplay** for every MAME player, not only the overlay. Players used to today's numbered layout will notice; the one-time migration overwrites a `disabled` value RetroArch wrote itself (§6.3).
5. **D2 changes FBNeo's Neo Geo layout** for existing players if mini is chosen.
6. **User files.** A Thimsy per-game `.rmp` must never hide a user's folder or core remap (§6.2).
7. **Licences.** FBNeo's and MAME 2003-Plus's non-commercial terms bind the whole image (already true for the cores). FBNeo's "publish changes" covers the harness. D5 avoids copying `controls.c`, whose licence forbids distributing a modified version.
8. **Invisible state.** Unsaved RetroArch menu changes, MAME 2003-Plus binary cfg remaps.
9. **Long labels** push more rows into the table strip; layout tests must cover them.
10. **Digital L2/R2** give on/off throttle in driving games; nothing the overlay can fix.
11. **Compiles in the refresh pipeline** (phase 2, optional MAME) must stay out of AOSP build windows.

---

## 13. Owner decisions and open questions

### Decisions

| # | Question | Options | Recommended |
|---|---|---|---|
| D1 | Enable MAME button profiles? | Yes in `MAME.opt`, with a one-time overwrite of `disabled` on existing installs / yes for new images only / keep off / Batocera-style MAME cfg per launch | **Yes, with the one-time overwrite** (§6.3) |
| D2 | Neo Geo layout (decide before phase 1) | NEOGEO mini (A = Y, B = B, C = X, D = A) everywhere / keep FBNeo Classic (A = B, B = A, C = Y, D = X) | **NEOGEO mini**. Either way Thimsy-owned `.rmp` files even out the cores in phase 5: FBNeo device 517 if mini, MAME button remaps if Classic, plus the 11 MAME layout B/C titles in both cases |
| D3 | Build-time generated data as the source | Yes / no per-game data | **Yes** |
| D4 | Ship FBNeo-derived data under FBNeo's licence | Yes / names only for MAME | **Yes**, and add FBNeo's licence to `NOTICE` regardless |
| D5 | MAME 2003-Plus names | MAME 0.289 `PORT_NAME` names by set name / copy `controls.c` names (MAME 0.78 licence: no modified versions; controls.dat licence unknown) / counts only | **MAME 0.289 names by set name** |
| D6 | Never ship controls.ini, ArcadeDB, ScreenScraper, LaunchBox data | — | **Agreed** |
| D7 | Thimsy-owned per-game `.rmp` at launch | Only where the cores need evening out (device types and button keys, §6.1) / never (overlay only) | **Only where needed**, with its own badge "Thimsy's layout for this game" |
| D8 | P2 on the panel | Note only / a P2 page with two pads | **Note only** |
| D9 | Mahjong and similar | Table + "needs a keyboard" / touch panel (phase 6) | **Table now** |
| D10 | Touch light guns | Phase 6 / never | **Phase 6** |

**Owner's picks (2026-12-01, "Yes, for build 44"): every decision as recommended.** D1 yes, with the one-time overwrite; D2 NEOGEO mini (A = Y, B = B, C = X, D = A) in both cores; D3 generated at build time from the shipped cores' sources and MAME's `-listxml`, nothing fetched at run time; D4 ship FBNeo-derived data under FBNeo's licence with its text beside it; D5 MAME 2003-Plus names from MAME 0.289's own names by set name, no copy of `controls.c`; D6 never ship controls.ini / controls.xml / colors.ini / ArcadeDB / ScreenScraper / LaunchBox data; D7 Thimsy-owned remaps only where the cores need evening out; D8 player 1 plus a note; D9 table plus "needs a keyboard"; D10 touch guns in phase 6. The open questions below take their recommended answers too (1: MAME's profile, no FBNeo remap for now; 2: the Python parser; 3: no borrowed names, reopened and answered A on 2026-12-02, §15.6; 4: no P2 page; 5: no global Fight pad option; 6: no ES-DE override; 7: hidden for now; 8: off; 9: not the overlay's call; 10: not now).

### Open questions

1. Killer Instinct: MAME's SF-style profile (nothing to do) or Batocera's SNES-port layout (Quick P/K on the shoulders)? And should a Thimsy `.rmp` give FBNeo's numbered `kinst` the same layout as MAME?
2. MAME names: Python parser (recommended) or a patched host MAME compile (exact, hours per MAME version)?
3. May MAME 2003-Plus or FBNeo names label `mamearcade` games when MAME has no `PORT_NAME` (marked "names from FinalBurn Neo")? **Reopened 2026-12-02** by the owner's request for descriptive names (§15.5). **Answered A (owner, 2026-12-02): "FBNeo names + Thimsy table"**, reversing the earlier "no borrowed names": FinalBurn Neo's names on the matching, reviewed Capcom sets under MAME, and under MAME 2003-Plus only where the button order provably matches (per set, by position, never by name), plus a Thimsy-written names table for about 100 popular games. Done in §15.6.
4. A P2 page when a second pad is connected?
5. A global "Fight pad" option (FBNeo Modern, MAME 2003-Plus Fightstick), possibly automatic for 6-button external pads?
6. May an ES-DE `<controller>` entry override the panel class?
7. MAME service/test: which key should a Nano "Service" action send, given F2 is RetroArch's save-state key?
8. Turbo: off with a per-game toggle, or on for shmups?
9. Should the default arcade core move to FBNeo for the games it covers? Not the overlay's call, but FBNeo gives RetroArch real names and MAME doesn't.
10. Offer libretro/mame an upstream change so the core sends descriptors?
11. To verify in source or on the device: per-game `.opt` replaces the core `.opt`; the MAME cfg path on the Cube; whether nightlies embed `GIT_VERSION`; whether the payload already has arcade `.opt` files; whether Nano can `stat` RetroArch's installed cores; whether `mame_rotation_mode` turns stick directions; how MAME 2003-Plus handles twin sticks, driving and guns. (Settled: a device-only `.rmp` leaves the buttons alone, §6.2 **[C]**.)

---

## 14. Build 44 progress (2026-12-01)

**Phase 0, done.** `retropad.json`'s fbneo neogeo / neogeocd variant puts FBNeo Classic's macros on the shoulders (R1 "AB", L1 "CD", R2 "ABC", L2 "BCD", `retro_input.cpp:2029-2038` at 85c8923); phase 5 moves FBNeo's Neo Geo games to Modern under D2. The badge bug is fixed in `readRetroArch`: the badge's source ("Per-game layout", and from phase 1 the arcade source) goes to the front of the notes, so an override or remap note no longer hides it (`NanoButtonMapArt.cpp` unchanged). `button_map_overlay_plan.md` §3.1 (FBNeo Classic 5, 6-Button Panel 261, Modern 517; MAME 2003-Plus 257 is Fightstick; `GET_STATUS` carries the content's base name; the Neo Geo macros and D1 in the fbneo bullet) and `controller_layout_plan.md` §10 (CPS HP = L1, HK = R1; Neo Geo NEOGEO mini per D2) are corrected. The payload check is in §1.1. Not done: the golden scene. `arcade.json` is a MAME scene, so the Neo Geo shoulders need a new `fbneo_neogeo` scene and blessed frames from the `nano-buttonmap` host tool of an AOSP host build; a reader test covers the rows instead.

**Phase 1, done in code, host-tested.**
- Generators in `tools/arcade-inputs/` (`fetch_sources.sh`, `mame_listxml.py`, `mame_profiles.py`, `mame2003p.py`, `merge.py`, `pins.txt`, README with the licences and the never-ship list; the survey scripts moved to `survey/`). `mame_listxml.py` keeps the drivers of libretro MAME's `arcade.flt` at 5f5a0774 (the mamearcade subtarget: 13,201 sets, 7,699 of them clones written as `=parent`), with coin slots, not devices, BIOSes or mechanical machines; Neo Geo by the source file's base name (`neogeo`, `neopcb`). `mame_profiles.py` reads `Input_Binding` as the if / else-if chain it is (14 branches at 5f5a0774; samsho2 hits layout B before the Neo Geo test). `mame2003p.py` takes the four device tables from `mame2003.c` and the highest `IPT_BUTTONn` of each `controls.c` labeller, never a name (6,022 sets).
- Tables committed in `mods/buttonmap-arcade/` (`mame.tsv` 353 KB, `mame2003_plus.tsv` 135 KB), installed by `mods/51-buttonmap-arcade.sh`, which fails the build when a table's `#lockSha256` is not the lock's (`ALLOW_STALE=1` overrides); `scripts/check_buttonmap_assets.py --arcade` checks the finished image (build.sh, source-built images). `#soSha256` is "-" until the cached core zips are in reach (`merge.py --cores`).
- Nano: `NanoButtonMapArcade.h/.cpp` (bounded 4 KB preads, the last block clamped to the file, lines capped at 1 KB, unsorted and malformed tables refused where the search reads them, one `=parent` step); `ReaderEnv.arcadeDir`; `readRetroArch` lays the game's layer over a perGame core's generic map (btn-k anchors on `arcade6`, btn-a..d on `neogeo`, else "Button k"; a game whose button positions are only a count keeps the generic map) and puts the badge source first: "MAME button profile", "Button profiles off (core option)", "Generic (game not in Thimsy's list)", or "Per-game layout" (MAME 2003-Plus, and FBNeo until phase 2); the class's words ("Spinner", "Needs a keyboard"…) follow it. `mame_buttons_profiles` is in mamearcade's `optionKeys`, so the effective `.opt` (game, folder, core) decides. 11 new strings in `uiStrings()` and all 21 translation files.
- D1: `MAME.opt` with the key in a new image's payload (`scripts/mame_opt.py` from `10-update-emulators.sh`, 1.4.4 base). On existing installs, `nanora::migrateMameProfiles` (beside `NanoRaConfig`, through `raEditFile`) turns `disabled` into `enabled` in `MAME/MAME.opt` of the default config's and the launch config's folders (the latter may be on the card), from `nanohotkeys::provision` under the RetroArch config lock, never while RetroArch runs, never in a per-game or folder `.opt`; recorded once in the new ownership sidecar `/data/system/nano_pads_owned.json` (`NanoOwnedFiles`), so a player who turns profiles off later keeps that. With no `MAME.opt` yet (MAME never ran) nothing is written and nothing recorded, so the first run after MAME has written one turns it on.
- Tests: `tests/unit/test_arcade_inputs.py` (generators on small excerpts, the committed tables, the forbidden sources; a slow test rebuilds the tables from `work/arcade-inputs`), `test_mame_opt.py`, `test_check_buttonmap_assets.py`, `tests/e2e/test_offline_mods.py` (51), and in the patch `NanoButtonMapArcade_test.cpp` (also the host PLAIN program `bmaparcade`), `NanoMameProfiles_test.cpp` (PLAIN `mameprofiles`), new `NanoButtonMapReaders_test` cases and `EveryPerGameCoreHasAnArcadeTable`.

**Not verified yet:** no AOSP build has compiled the patch's C++ (Soong tests, goldens) and nothing ran on the Cube. `NanoButtonMapArcade` and its test were built and run on Windows (MSVC, POSIX stand-ins: 13 tests pass; a lookup of all 19,223 sets in both shipped tables finds every one); `NanoOwnedFiles` ran there too; the readers, `NanoRaConfig` and `NanoHotkeys` changes were only syntax-checked with MSVC. The Linux host harness (g++, `tests/run.sh quick -k nano_units`) and the e2e mod test need Docker or WSL, which were down.

**Phase 2, done in code, host-tested.**
- Harness: `tools/arcade-inputs/fbneo/fbneo_dump.cpp` and `build_fbneo_dump.sh`. The script clones libretro/FBNeo at 85c89235 (blob-less, a real clone), copies the harness beside `retro_input.cpp`, and builds every object of the core's own Makefile with its own flags (`-std=gnu++98`, so the harness is C++98 and avoids stdio, which FBNeo's libretro layer maps to its VFS) into an executable: all objects but `retro_input.o` (the harness includes that file, to call its static `RefreshControllers`), without the shared-library flags and `link.T`. It refuses to start, and stops make, while `soong_ui` or `ninja` runs (by process name: FBNeo's `d_ninjakd2.cpp` matched a command-line test). Built in WSL (thimsy-aosp, g++ 11.4, -j14) with no AOSP build running, in about 10 minutes; Docker was down. Per driver, in a forked child: `nBurnDrvActive = i; nMaxPlayers = BurnDrvGetMaxPlayers(); SetDefaultDeviceTypes(); InputInit(); SetControllerInfo();`, then for 5, 517 and 261 `retro_set_controller_port_device(0, id)` and `RefreshControllers()` with the refresh flag set (the port call alone does nothing for Classic, the default); a stub environment callback captures `SET_INPUT_DESCRIPTORS`; each descriptor is tied to its input or macro by its description's pointer. 30,484 drivers dumped (5 device drivers crash: `cchip`, `midssio`, `nmk004`, `model1io`, `model1io2`, none a game); two runs give the same 47 MB output **[C]**.
- `merge.py fbneo` writes `mods/buttonmap-arcade/fbneo.tsv`: 8,815 arcade sets (3,036 own lines, the rest `=parent`), 246 KB. Consoles are left out by hardware code and name prefix, BIOS names (`neogeo`, which FBNeo also has as a second driver) and device drivers too; only the first driver of a name counts, as in FBNeo. Per set: buttons are the `p1 fire N` inputs (and a gun game's `mouse button N`), labels in that order with "P1 " stripped and FBNeo's generic "Button N" / "Button A" / "Fire N" left empty (the drawing's own name shows), a layout per device (`c:`, `m:`, `6:`) with the macros and numberless buttons as `pad=text` (3x Punch / 3x Kick, Neo Geo AB / CD / ABC / BCD, Neo Geo Select on L3, Rotate Left / Right, Accelerator, Brake, Gear Shift), and extras for analog axes (`r_x=Fire Left / Right` for a twin stick, `l_x=Steering`, `l_x=Gun X`) and `keyboard` for mahjong. Classes: Neo Geo by hardware code, mahjong by keyboard descriptors, guns by "Gun X/Y" names, twin stick by a right-stick axis, else MAME 0.289's class for the set, else from the input names. Ways from MAME's -listxml by set name.
- The hand-checked games all match §2.1 **[C]** (test_arcade_inputs.py `FbneoTable`): sf2, ssf2t, taotaidoa Classic Y X L1 / B A R1 with 3x Punch L2, 3x Kick R2, Modern HP R1, HK R2; kof98 and mslug Classic S E W N with AB R1, CD L1, ABC R2, BCD L2, Modern W S N E, 6-Panel W N L1 S with AB E; mk Y L1 X B A R1 ("Block 2" on R1, FBNeo's name); kinst B A Y X R1 L1; outrun R2 L2 R1; robotron the right stick; ddonpach S E W.
- Licence (D4): `mods/buttonmap-arcade/LICENSE.fbneo.txt` is `src/license.txt` at 85c8923 byte for byte (SHA-256 cb9529c1…, `-text` in .gitattributes), installed beside the table by `51-buttonmap-arcade.sh` (which refuses `fbneo.tsv` without it) and checked in the image by `check_buttonmap_assets.py --arcade`; NOTICE carries it verbatim for the data and for the fbneo core the image already shipped. README, NOTICE and ATTRIBUTION have no donation links (tested). The harness source is in the repo. The licence text names two upstream authors' e-mail addresses; they stay, since the licence must be included verbatim.
- Drift guard: `scripts/check_arcade_tables.py`, run by `10-update-emulators.sh` once the cores are unzipped: for each shipped arcade core, the lock's zip hash must be the table's `#lockSha256` and the shipped `.so` must have the table's `#soSize` (and `#soSha256` when it is not "-"); `ALLOW_STALE=1` ships anyway with a warning. `refresh_cores.sh` lists the arcade cores whose lock line changed, with the commands to regenerate their tables; it runs no generator (they need the new commits in pins.txt, and FBNeo's compiles).
- Nano: `layoutFor` takes the effective `input_libretro_device_p1` (1, no `.rmp`, and 5 are Classic; 517; 261); for a game in the table, the table replaces retropad.json's neogeo variant, which stays for a game the table lacks; the game's names go into `EmuBind.name` of the drawing's buttons (set after all binds exist; `build()` now prefers a reader's name for an anchor, which no other reader sets) or become the text row's name; macros and numberless buttons are text rows (the Neo Geo's Select goes to the drawing's Select, and RetroArch's Select becomes "Coin"); analog extras bind to their stick directions as text rows. Badge "FinalBurn Neo's layout for this game". The note "Made for an earlier version of this core" when `lstat` of `/data/user/0/com.retroarch.aarch64/cores/<core>_libretro_android.so` succeeds and its size is not `#soSize` (never read or hashed; no note when it can't be seen) **[U on the device]**.

**Phase 3, done in code, host-tested.**
- `tools/arcade-inputs/mame_portnames.py` reads MAME mame0289's drivers as text: comments stripped, the port macros interpreted (PORT_START, PORT_MODIFY, PORT_INCLUDE across files of a folder or a unique block, PORT_BIT / PORT_BITX and the dip, config and service fields, whose bits replace a button's after a PORT_MODIFY as in MAME's `field_alloc`; PORT_NAME, PORT_PLAYER, PORT_CONDITION), the drivers' own `#define` macros expanded (parameters, `#p`, `##`), and each GAME / GAMEL tied to its ports. Per set: player 1's buttons (a name that two fields disagree on, MAME's generic "P1 Button k" or no name is generic), the highest index and count, the pedals and analog controls. 31,538 GAME entries parsed in about a minute; 7,329 with at least one name. Ports from devices (the Neo Geo control port) are not seen.
- `mame.tsv` takes names and positions only where they agree with -listxml: a known highest index equal to the parser's, or -listxml's count equal to the parser's count (then the positions become known: OutRun's gear on button 3 = Y, its pedals `r2=Accelerate;l2=Brake`); otherwise generic. `mame2003_plus.tsv` takes the same parser's names by set name only where controls.c's highest button agrees (164 sets differ and stay generic); no `controls.c` names or prose (D5).
- Measured accuracy, against FinalBurn Neo's names for the 503 sets both tables name (`merge.py crosscheck`, a test output that never ships): same number of buttons 80.7%; same name at the same position 81.7% of 1,693 buttons; MAME's names also found among FBNeo's for the game (the emulators number some games' buttons differently: Defender's Thrust is MAME's button 2, FBNeo's 4) 92.0% of 1,741 **[C]**. The test holds 75% and 85%. Most disagreements are driving games (FBNeo makes the pedals buttons) and numbering.
- Vocabulary: `merge.py terms` writes `ps3xmb/buttonmap/arcade_terms.txt` (in the patch): the labels used by 100 or more games in the three tables, printed letters ("AB") left out, and the fixed vocabulary of §7.8: 54 terms. All are in `uiStrings()` (48 new, in a new arcade group, plus the badge and the note) and in all 21 translation files. `bmap::translate` stays whole-string. Nano's label clean-up (`cleanLabel`): "P1 ", "1P " and "B1: " stripped, spaces collapsed, 32 bytes at most, cut at a character boundary.

**Not verified yet (phases 2-3):** no AOSP build (the Soong unit, button map and golden tests); the C++ ran only in WSL with g++ and the repo's gtest shim (NanoButtonMapArcade_test 17/17, NanoButtonMapReaders_test 59/59, NanoButtonMap_test 30/30, NanoButtonMapLayout_test 16/17: `ButtonMapNavInput.ButtonsByPositionThroughThePadModel` fails there with or without these changes; LongArcadeLabels passes). `#soSha256` is "-" in all three tables (the cached 2026-11-27 core zips were not in reach); the `#soSize` values come from the earlier corrections and the build now checks them. Whether Nano can stat RetroArch's installed cores is **[U]**. Nothing ran on the Cube.

**Phase 4, done in code, host-tested.**
- Drawings: `tools/controller-art/arcade_panels.py` draws `arcade1`..`arcade4`, `twinstick`, `dial`, `trackball`, `lightgun`, `driving` and `flight` in the frame, tones and label rules of `arcade6` and `neogeo` (the script reproduces those two entries byte for byte from their geometry, `tests/unit/test_arcade_panels.py`), and writes them into `ps3xmb/controllers/` (`--check` finds a stale one). `work/controller-art` was not on the build machine, so the script is the pipeline for these ten. New anchors: `dial`, `trackball`, `gun`, `wheel`, `pedal-gas`, `pedal-brake`, `btn-gear`, `throttle`; anchorLike knows them. ATTRIBUTION.md credits them (CC BY-NC 4.0, the script MIT).
- Reader: `arcade::drawingFor` picks the class's drawing (by buttons for a stick or buttons-only game, `arcade6` from five up; the table only for mahjong, keypad and gambling). The stick and d-pad go on the spinner (left / right), the trackball, the gun or the wheel; the twin stick's right stick on the panel's; the driving panel's pedals and lever by the button's name (accelerator / gas, brake, gear / shift), MAME's pedal extras on the pedals. An anchor the drawing lacks becomes "Button k" (no anchor id is ever shown as a name).
- Header notes: `MapResult.headerNotes` → `bmart::Scene.notes`, one wrapped line under the badge joined with " · " (shared with drastic-nano's sceneFor and the golden scenes' JSON). `arcade::headerNotes`: "4-way stick", "2-way stick", "Spinner: left stick", "Aim: right stick" (MAME's twin sticks, or a right-stick axis named fire / aim / shoot / direction: not After Burner's throttle), "Needs a keyboard", "Not supported on a controller" (those two no longer repeat in the badge). build() adds the coin hint through the pad's labels ("Insert a coin with Select, then press Start"; the coin row is btn-coin, the Neo Geo's "Coin" row, or MAME's Neo Geo Select) and, with `ReaderEnv.players` ≥ 2, the players' note. Nano counts players with `bmap::playersFrom` (the connected pads; gammapad's merged virtual pad is one). Two-slot keys translate (`trFormat`; a translation may number its slots).
- Service row: FinalBurn Neo's `fbneo-diagnostic-input` (now in fbneo's `optionKeys`; default "Hold Start", values from `retro_common.cpp:230-251` at 85c8923) as a hotkey "Service menu", through the remap to the pad's buttons. MAME's is not shown (Q7). With the L3 + R3 hotkey combo RetroArch's menu is on Hold Start too (HOTKEYS.md).
- 18 new strings (panel, badge and the two settings) in all 21 languages; `i18n_check` passes apart from the old `panel` key. `check_buttonmap_assets.py --arcade` requires the panels in `controllers.json` with their SVGs.

**Phase 5, done in code, host-tested.**
- `NanoOwnedFiles`: file records (path as RetroArch's settings name it, owner, keys, their values, SHA-256 of the text written; a self-contained FIPS 180-4 SHA-256), `ownsText` the hash test. A sidecar that is there but cannot be read is never replaced, and no write makes it larger than a read takes (rr2-7). The remaps' test is `nanoarcade::ownsRemap` (the hash, or the values with RetroArch's save on exit: `setsOnly`, `raSaveValue`; rr2-1).
- `NanoArcadeRemap` (pure decisions, POSIX runner): `gameFacts` from the tables (MAME 2003-Plus asks MAME's table for the same set's profile: sf6, mk), `wantedRemap` per core, D2 setting and per-game choice, `buttonRemap` (a permutation of the RetroPad positions: layout B to mini is just B and X swapped), `planRemap`, and `beforeLaunch`: RetroArch's launch config (remap folder, `auto_remaps_enable`, the MAME `.opt` chain for profiles), the game / folder / core files, then write (making `remaps/<library>` like its parent, `raMakeDirLike`), keep, delete or nothing, through `raReplaceFile` / `raRemoveFileIf` (new in NanoRaConfig: no link followed, replaced only complete, the folder's owner), recorded in the sidecar after the write (a failed record takes the file out again, rr2-7). `removeOwned` is a full reset that no menu calls yet (rr2-8, the owner's call); Core default resets one game. Mortal Kombat under MAME 2003-Plus gets nothing (rr2-4): that core numbers its buttons Low Punch, Low Kick, High Punch, High Kick, Block, so its device 1 already is MAME's profile layout. Called by `nanohotkeys::arcadeRemap` beside `setLaunchGame` at the XMB launch, its recent row and the recent list, in the overlay's launch worker once the app under the overlay is closed (review44 round 3, rr3-1: before that a switch from a RetroArch game always found RetroArch running), and at both Quick Resume handoffs (rr3-7), under the RetroArch config lock taken without waiting (a busy lock leaves it to the next launch), skipped while RetroArch's process exists.
- Settings: Gamepad Settings → Buttons → Neo Geo Layout (`persist.gammaos.nano.neogeo_layout`, `mini` / `classic`, default mini) and Game Options → Arcade Layout (Auto / Core default / Fight pad, shown when the game's effective core is one of the three; stored per set in `/data/system/nano_arcade_layouts.json`; the choice runs the writer at once). Fight pad is FinalBurn Neo's Modern (517) and MAME 2003-Plus's Fightstick (257); libretro MAME has no device types, so there it is Auto, and the menu offers it Auto and Core default only (rr2-9).
- Neo Geo PCB sets (review fix): FinalBurn Neo marks `ms5pcb`, `svcpcb` / `svcpcba` and `kf2k3pcb` `HARDWARE_SNK_DEDICATED_PCB` (0x0504xxxx), which its libretro `HW_NEOGEO` leaves out: no macros, and Modern (517) reads the buttons where Classic does. `merge.py` classes them `neogeo` when MAME does (as `mame.tsv` has them), so they get the Neo Geo panel; `gameFacts` gives FinalBurn Neo games Classic's ids and `modernIsClassic`, and for those `wantedRemap` writes the NEOGEO mini layout as button keys instead of device 517 (D2 in both cores) **[C]**.
- Badge: "Thimsy's layout for this game" when the effective `.rmp` still matches its record (`ReaderEnv.ownedRemap`, filled by NanoMenuButtonMap; drastic-nano leaves it unset), "From your remap file" for any other, before the table's source.
- MAME cfg (the owner's "MAME has a controller config for each game"): `arcade::mameCfgFolder`, `parseMameCfg` (a bounded scan of the text: the `<system>` of the set, or `default`, each `P1_BUTTONk` port's standard sequence; not tinyxml2, which drastic-nano's shared filegroup does not link), `applyMameCfg` through `ArcadeLayout.joy`; badge "MAME input settings: %s". MAME 2003-Plus's binary cfg is not read.
- Goldens: the 11 new scenes' 77 frames are in `goldens.sha256`, blessed 2026-12-02 with `nano-buttonmap` built by Soong's own compile and link lines for it (resolved from the AOSP tree's build ninja) against the tree's Soong-built host libraries (libft2.nodep, libnanosvg_nano, libbase, libc++); that build reproduces all 88 earlier goldens bit for bit, so the earlier scenes are unchanged; the 77 new frames were checked by eye (`--keep`); 165 of 165 pass.
- Not done: Merge Controllers' composition (it has no writer yet; the note is in `NanoArcadeRemap.h`); nothing was compiled by Soong; nothing ran on the Cube.

**Not verified yet (phases 4-5):** the Soong tests and the whole gammaos-nano under its real toolchain. The menu files the hook and the settings touched (`NanoMenuPS3Menu.cpp`, `NanoMenuXmb.cpp`, `NanoMenuInput.cpp`, `NanoMenuOverlay.cpp`, `NanoMenuButtonMap.cpp`, `NanoMenuSettingsTree.cpp`, `NanoHotkeys.cpp`) were only syntax-checked with g++ against the AOSP tree's headers (errors from missing generated headers compared with the stage 2 files: none new). Whether Nano, as root, writing `remaps/<library>/` on `/data/media/0` gives RetroArch a folder it can read and write (the parent's owner and mode are copied, as `raEditFile` does for files) **[I]**; whether the MAME cfg is where §2.2 says on the Cube **[I]**.

**Android / Linux parity.** The Linux build (`linux_handheld_plan.md`) must ship the same `mods/buttonmap-arcade` tables, the same `NanoButtonMapArcade` (shared source, no Android header), and the same D1 (MAME's profiles on in a new image's `MAME.opt`, the one-time overwrite with the same sidecar record) and D2 (NEOGEO mini) behaviour, so an arcade game plays and is shown the same on both.

## 15. Descriptive button names, and RetroArch's Controls menu (build 44, 2026-12-02)

Owner's request (2026-12-01): "For the arcade controls the buttons should be descriptive ie "punch" "jump" ect. This should also be in the mame config." Asked which config, the owner chose **RetroArch's Controls menu**: Quick Menu > Controls for the MAME core should show the same names (Punch, Kick, Jump...) next to each button as the Button Map overlay.

### 15.1 What the sources give

Measured over the shipped tables (before this section's changes): libretro MAME names 1,643 of 12,720 sets with buttons (12.9%), FinalBurn Neo 1,323 of 8,496 fully (15.6%) and 187 partly, MAME 2003-Plus 350 of 5,623 (6.2%). The limit is the sources, not the parser: MAME's drivers seldom name buttons (`capcom/cps2.cpp`, `konami/tmnt.cpp`, `konami/simpsons.cpp`, `technos/ddragon.cpp` have no `PORT_NAME` at all, `snk/neogeo.cpp` none for a game button), and MAME master (2026-12-02) and libretro/FBNeo master name nothing more than the pinned versions in those drivers. Of about 60 popular titles MAME names about 12 (sf2, sfiii, mk, mk2, mk3, umk3, jojo, defender, nbajam, kinst ...), FinalBurn Neo about 35 (all the CPS-1 and CPS-2 fighters and beat-em-ups, 19xx, 1944, asteroid), MAME 2003-Plus about 12. Every Neo Geo game, the Konami beat-em-ups, Technos, Sega System 16 and most shmups are generic in every permitted source. A newer MAME or FBNeo adds nothing; widening the names needed the owner's answer to 15.5 (A, done in §15.6).

### 15.2 Overlay names (done)

- **CANON** (`merge.py`, generator "merge.py 3"): fewer names for the same action, applied to every label and extra before a table is written. Contextual groups first, renamed only when the whole group is on the game's buttons, each once: MAME's Jab / Strong / Fierce Punch and Short / Forward / Roundhouse Kick (and Quick / Strong / Fierce Kick, and tenthdeg's bare Jab / Strong / Fierce / Short / Forward / Roundhouse) become Weak / Medium / Strong Punch and Kick. The words are Thimsy's own vocabulary (VOCAB since §7.8; FinalBurn Neo's map happens to use the same ones), a hand-written renaming of MAME's own labels: no FinalBurn Neo text goes into the MAME tables, and the per-game data stays MAME's (still so after Q3's answer A: §15.6 adds only marks naming `fbneo.tsv`'s lines). "Strong Punch" alone is left alone: it is MAME's medium punch and the heavy one in Weak / Medium / Strong, so a player who switched cores saw the same word on different buttons. JoJo's Light / Medium / Strong become Weak / Medium / Strong Attack. **Not in `mame2003_plus.tsv`** except JoJo's group (review, 2026-12-02): RetroArch's Controls menu shows MAME 2003-Plus's own `controls.c` names ("B2: Strong Punch" on sf2's medium punch), so renaming Fierce to Strong there would put one word on two different buttons for the same game and core; that table keeps Jab / Strong / Fierce (redearth, sf2, sf2ce, sfiii, sfiii2, sfiii3), all translated terms. Whole-label synonyms of buttons map to terms already translated (Gas, Gas Switch, Accel, Accelerator Button / Pedal: Accelerator; Brake Switch, Brake Button: Brake; Turbo Button: Turbo; Shifter, Gear Change, Shift, Shift Gear: Gear Shift), and two spelling mistakes in FinalBurn Neo's names are fixed by word (Colect, Starrt). The analog pedals' names (extras on r2 / l2) are not merged: "Accelerate" (outrun, finallap, polepos, 280zzzap ...), "Gas Pedal" (chasehq, topspeed, speedrs ...) and "Brake Pedal" stay beside the "Accelerator" and "Brake" buttons, each a translated term, so a few driving games show an "Accelerator" button and a "Gas Pedal" axis. Merging them would change Nano's tested pedal names and is left for later. Unit tests cover each rule and the negative case.
- FinalBurn Neo's placeholder inputs are no names (`FB_PLACEHOLDER`: jojo and jojoba's "All Attacks (Fake)" and "Not in use 2" are gone); MAME's device tag is dropped from a `PORT_NAME` ("mainpcb:Gear Up" in f1en, f1lap, radm, radr, slipstrm). The three tables were regenerated in WSL from `/root/arcade-inputs` (the README flow; no core changed, so the `#lockSha256` values are the same): 65 lines of `mame.tsv`, 27 of `mame2003_plus.tsv` and 9 of `fbneo.tsv` changed. `merge.py crosscheck` now finds MAME's names among FinalBurn Neo's for the game for 96.4% of 1,741 buttons (92.0% before), the same position for 84.9% of 1,693 (81.7%). These are measured on the committed tables, after CANON, and the whole rise is CANON's: it gives MAME's labels the words FinalBurn Neo also uses (Light to Weak Attack, Gas to Accelerator ...). The same tables generated without CANON give 92.0% and 81.7%, unchanged, so the parser's own accuracy against FinalBurn Neo is the "before" figure (`test_arcade_inputs.py` notes this beside the floors). The review's CANON changes regenerated 2 more lines of `mame.tsv` (tenthdeg, f1gp2) and 7 of `mame2003_plus.tsv` (f1gp2 and the six Capcom sets); `fbneo.tsv` is unchanged.
- **Vocabulary**: the terms rule is now the labels used by 15 or more sets of game classes (gambling, mahjong and keypad sets don't count; printed letters, single characters, "Button ..." and placeholders never), plus VOCAB and a second fixed list (High / Low Punch and Kick, Turbo, Thrust, Hyperspace, Smart Bomb, Nitro, Shoot, Missile, Cancel, Throw, Weak / Medium / Strong Attack, Gear Shift, Shift Up / Down, Gun Trigger, Collect, Accelerator). 136 terms (54 before); the 78 new ones are in `uiStrings()` and all 21 translation files, and five older ones (Jab / Fierce Punch, Short / Forward / Roundhouse Kick) are terms again through `mame2003_plus.tsv`. Non-gambling label uses that are translated went from about 51% to about 72%. A label with " / " ("Shoot / Block", "Pass / Steal") is not a term: `bmap::translate` already translates such text by its parts, each part that is a term.
- `arcade::retroPadNames(game, layout)` (shared, `NanoButtonMapArcade`): what each RetroPad button does in the game, by the pad's names (b a y x l r l2 r2 l3 r3 select start up down left right l_x ...): the game button's name, else "Button k"; macros and buttons with no number; pedals; Coin and Start; the directions in words or the class's control (a dial's or a wheel's left and right, a trackball's or a gun's four). The reader's rows use it where the drawing has no anchor. The wrapper core (15.3) would send the same rows to RetroArch; it is not shipped, so RetroArch's Controls menu shows what each core reports.
- `arcade::installedArcadeCore(coresDir, core)`: the "Made for an earlier version of this core" note stats the core file itself, as the image installs it. Only should the wrapper (15.3, not shipped) be installed by hand would the file under the core's name be the wrapper (a regular file under 16 MiB with a real core in `cores/thimsy-real/`): then the core it loads is checked; a full-size file there (RetroArch's updater put a core back) is checked itself.
- Golden frames: the 165 earlier frames are unchanged (the scenes hold their own text); the new scene `arcade3_compound` (table view, "Turbo", "Shoot / Block", "Pass / Steal") adds 7, blessed 2026-12-02 with `nano-buttonmap` built by Soong's own compile and link lines (as in §14) and checked by eye.

### 15.3 RetroArch's Controls menu (the wrapper is not shipped)

**Owner, 2026-12-02: "Overlay names only".** The wrapper below is not shipped: the image build has no step, pin or warning for it (its install step, `ARCADE_WRAP_SHA256`, the payload paths and the NOTICE paragraph were removed), and RetroArch's Quick Menu > Controls shows what each core reports (libretro MAME's "A", "B" ...; FinalBurn Neo's and MAME 2003-Plus's own names). The source, its host test and its Docker build stay in `tools/arcade-core-wrap/` as a documented option. The rest of this section is the design as it was built, kept for that option.
Before anything ships the wrapper, work through its review first (PR 160's branch, `docs/reviews/linux-next-arcade-core-wrap-2026-12-22.md`): names that stay from
the game before, a core's own later names overwritten, a list of more than 1,024 names cut short.
Its host test needs the same first (same branch, `docs/reviews/linux-next-wrap-test-2026-12-22.md`): GitHub does not run it, and it does not check what the wrapper
passes on to the core (only that each call arrives once), a known game the core refuses, `default.cfg`, or, without `-fsanitize=address`, a list freed too early.

RetroArch 1.22.2 takes button names only from the running core's `RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS` (`runloop.c:2028-2167`: it clears the table and stores the core's pointers on every call); the Quick Menu > Controls value column reads that table for the RetroPad id a button is remapped to (`menu_cbs_get_value.c:787-822`), so a remap moves the names with the buttons. Remap files hold numbers only (`configuration.c:6140-6420`); no option, `retroarch.cfg` key or core info file carries the text. libretro MAME 5f5a0774 sends one fixed list ("Joy Left" ... "A", "B", "X", "Y", "L", "R" ... for ports 0-7) once, in `retro_init` (`libretro.cpp:816-851`), and never per game; no core option changes it. FinalBurn Neo (its drivers' names, re-sent on every device change) and MAME 2003-Plus (its `controls.c` names, "B1: Run") already fill the menu and need nothing.

So naming MAME's buttons needs code in the core's process. **Chosen: a Thimsy-built wrapper core** (`tools/arcade-core-wrap/`), not a patched RetroArch (Thimsy ships the unmodified APK) and not a Thimsy-built MAME (a 257 MB build of hours, rebased on every lock refresh):
- `wrap.cpp` (Apache-2.0, about 480 lines; only libretro.h's types are declared) is installed under MAME's file name and loads the unmodified buildbot core from `cores/thimsy-real/<the same name>` (RetroArch's core list is not recursive, `core_info.c:1408`), forwarding all 25 libretro functions unchanged (`retro_get_system_info` too, so library_name "MAME" keeps the remap, save and option folders).
- After the core's `retro_load_game` succeeds it sends one more list (RetroArch replaces MAME's): the set from the content path, `mame.tsv` from `/system/etc/nano_xmb/buttonmap/arcade/`, `layoutFor` with `mame_buttons_profiles` (GET_VARIABLE), MAME's `default.cfg` and `<set>.cfg` from `<GET_SAVE_DIRECTORY>/mame/cfg/` for player 1 (`applyMameCfg`), then `retroPadNames`, compiled from Nano's `NanoButtonMapArcade.cpp` as the patch has it. Ports up to the game's players get the names; ids the game does not use and further ports keep MAME's letters, so RetroArch's remap list still offers every id. Re-sent after `retro_set_controller_port_device`, and after the core sends its own list again.
- It sends nothing of its own when the table is missing or bad, the set is unknown, the core is not the table's build (its size is not `#soSize`), or the core's list is not the generic one (an upstream core that names buttons wins by itself). After a named game, a game without names gets the core's own list back. Strings live in the wrapper until RetroArch has the next list.
- RetroArch's run-ahead second instance: RetroArch copies the core file (here the wrapper) to `<cores>/retroarch_temp/<same name>` (`runahead.c`, `copy_core_to_temp_file`, v1.22.2 on Android) and loads that copy. No `thimsy-real/` is beside it, so the copy has no core and loads no game, and RetroArch goes on with one instance (to check on the Cube). Nothing else refuses (review, 2026-12-02): an earlier `dlopen(RTLD_NOLOAD)` refusal never met that copy, and since RetroArch closes and reopens the wrapper around every core load, a MAME that stayed loaded (thread_local destructors can hold it) would have made every later MAME launch in the process fail; a core still loaded is now reused, as the bare core would be.
- Install (`mods/10-update-emulators.sh`, after the drift guard, which checks the bare core): the core moves to `cores/thimsy-real/` (700 / 600, byte for byte the lock's), the wrapper takes its name, and `cores/mamearcade_libretro_android.lck`, RetroArch's own core lock, makes **Update Installed Cores** skip it (`task_core_updater.c:1042-1049, 1307-1320` at v1.22.2) so the updater can't put the bare core back. The payload repack takes the new folder and the lock. The build fails if the payload's `retroarch.cfg` turns `input_descriptor_label_show` off. `check_arcade_tables.py` checks `thimsy-real/` when it is there.
- Pinning: `ARCADE_WRAP_NAME`, `ARCADE_WRAP_SHA256`, `ARCADE_WRAP_URL` (the `app-mirror-1` release, with `-source.tar.xz` and `-build-manifest.json`, as hakuX). **The SHA-256 is empty**: the NDK build (`docker compose run --rm arcadewrap`, the hakuX image's NDK 29) did not run (Docker Desktop would not start on the build host 2026-12-02) and nothing was uploaded; until both are done the build ships the bare core with a warning (`REQUIRE_ARCADE_WRAP=1` fails instead), and RetroArch's menu keeps MAME's letters while the overlay has the names.
- Tests: `tools/arcade-core-wrap/build.sh test` (host g++: the wrapper, `test/fake_core.c` sending MAME's exact list, `test/wrap_test.cpp` as a frontend keeping pointers as RetroArch does; 101 checks: all 25 calls pass through once, sf2 with profiles off B A Y X L R = Weak / Medium / Strong Punch, Weak / Medium / Strong Kick and on Y X L / B A R, a clone, OutRun's gear, pedals and wheel, a cfg remap on player 1 only, the four fallbacks, a refused game, names outliving the game, the run-ahead copy in `retroarch_temp/` loading no game, the wrapper unloaded and reopened while the core stays loaded, and a missing core), run by `tests/run.sh slow -k arcade_core_wrap`; `tests/unit/test_arcade_core_wrap.py` runs the install step in a sandbox (pinned, not pinned, not had, no MAME, label_show off) and checks the order, the pin and the exports.
- Licence: the wrapper runs inside the GPL-2.0-or-later MAME process; its code is Apache-2.0, which combines with GPLv3-or-later code, and the source tarball ships beside the binary (a legal judgement, low risk; NOTICE).

Known differences, for the release notes: RetroArch shows the names in English (the overlay translates them); MAME 2003-Plus keeps showing its own `controls.c` names in RetroArch ("B1: ..."), while the overlay uses MAME's names for the same set (D5; Capcom's Jab / Strong / Fierce kept, so "Strong Punch" is the same button in both) — extending the wrapper to MAME 2003-Plus is a later option; a remap made in MAME's own menu for player 2 is not reflected.

**Follow-up (needs the owner's OK, it is public):** an upstream pull request to libretro/mame that sends `SET_INPUT_DESCRIPTORS` per game from `input_retro.cpp`'s `input_init` (`field.name()` per IPT_BUTTONn through `button_mapping[]`, about 80-150 lines). Its names are MAME's own `PORT_NAME`s, the same source as Thimsy's tables, and the wrapper steps aside by itself once the core's list is not the generic one.

### 15.4 Not verified

Nothing ran on the Cube or under RetroArch: Android's loader with a core that `dlopen`s another from its own folder (same app namespace; expected to work), the second-instance path RetroArch uses on Android, `setup.sh`'s ownership and SELinux labels of the new `cores/thimsy-real/` folder (it inherits the cores folder's), and the menu itself. No Soong build compiled the patch's changes (host g++ with the repo's gtest shim: NanoButtonMapArcade_test 25/25, NanoButtonMapReaders_test 65/65, NanoButtonMap_test 33/33; the goldens with Soong's compile lines, 172/172). The translations of the 78 new terms are the project's own and want a native speaker's look, as earlier ones did.

### 15.5 The owner's question (Q3, and a names table), answered A on 2026-12-02

Build 44 names every button a permitted source names. Popular games no permitted source names (Neo Geo, Konami, most CPS2 under MAME) stay generic. The owner is asked which extra sources may be used: **(A)** FinalBurn Neo's names on the matching, hand-reviewed Capcom sets under MAME and MAME 2003-Plus (reversing Q3's answer; the GPL table would carry only a marker, `names=fbneo`, never FBNeo's text, and only for a source file on a reviewed list, because FBNeo numbers some games' buttons differently: 3 of 26 stick parents and 21 of 29 driving parents disagree), plus a Thimsy-written names table for the ~100 most popular unnamed games (written by the project from knowledge of the games, never from controls.ini, controls.dat or ArcadeDB, D6; each entry reviewed); **(B)** only the FinalBurn Neo names; or **(C)** neither. **Answer (owner, 2026-12-02): A**, "FBNeo names + Thimsy table", with two binding refinements: under MAME 2003-Plus FinalBurn Neo's names apply only where the button order provably matches, checked per set by position and never by name (0c672ca showed that MAME 2003-Plus's "Strong Punch" can mean another button); and the Thimsy table is written by Thimsy from general knowledge of how each game plays, recorded per set or parent with its source marked "thimsy", never copied from controls.ini, controls.xml, colors.ini, ArcadeDB, LaunchBox, Batocera or any other unlicensed list (D6). Names follow each core's button positions, per device type and profile. Done: §15.6.

### 15.6 Names from FinalBurn Neo and Thimsy's own table (build 44, the answer A)

**Decision table.**

| Source | Where | Rule | Badge / note |
|---|---|---|---|
| The core's own (MAME `PORT_NAME`, FinalBurn Neo's input names, MAME 0.289's names for MAME 2003-Plus, D5) | every table | as before; always first | the layout badge only |
| FinalBurn Neo's names (mark `names=fbneo:SET`) | `mame.tsv`, `mame2003_plus.tsv` | MAME's `capcom/cps1.cpp` / `cps2.cpp` sets the core names none of, with FinalBurn Neo's own names and the same known button count, each button read from the same bit of the same input port by both (reviewed CPS-1 / CPS-2 port table); MAME 2003-Plus also by its own ports, and never a Capcom punch / kick group | header note "Button names from FinalBurn Neo" |
| Thimsy's names (`names=thimsy`, `tools/arcade-inputs/thimsy_names.tsv`) | all three | a set or parent in the table, the core naming none of its buttons, the same known count; MAME's numbering as written, another core reordered by where it reads each button, or not at all | header note "Button names written by Thimsy" |

**FinalBurn Neo's names.** The MAME tables hold only the mark naming `fbneo.tsv`'s set (its own line, or the parent line FinalBurn Neo writes for a clone), never FinalBurn Neo's text, so `mame.tsv` stays GPL data and FinalBurn Neo's names stay in the file that carries its licence; Nano reads them from `fbneo.tsv` beside the table (`arcade::namesFrom`, `borrowFbneoNames`), only with the same known button count and FinalBurn Neo's own names (not Thimsy's), and without `fbneo.tsv` the map keeps the generic names. The check is per set and by position, never by name: `fbneo_src.py` reads where FinalBurn Neo 85c8923 reads each "p1 fire k" (`CpsInp001+4`), `mame_portnames.py` gives each MAME P1 `BUTTONk`'s port and mask, and `button_order.py` ties them through a reviewed table (`merge.py FBNEO_NAMES_HW`: FinalBurn Neo's `CpsInpNNN` is the byte at the board's address NNN, MAME's 16-bit ports read the even byte as bits 8-15; CPS-1 `IN1` at 0x800000 and the CPS-B's extra buttons `IN2`; CPS-2 `IN0`, `IN1`, `IN2` at 0x804000 / 10 / 20, checked against both emulators' memory maps). Every button must sit on the bit of MAME's button with the same number. **[C]** for the 392 marked `mame.tsv` lines (65 own lines: `ssf2t`, `sfa`-`sfa3`, `xmcota`, `msh`, `xmvsf`, `mshvsf`, `mvsc`, `vsav`, `dstlk`, `ffight`, `dino`, `punisher`, `knights`, `captcomm`, `kod`, `wof`, `19xx`, `1944`, `strider`, `ghouls`, `mercs` ...); 17 sets FinalBurn Neo numbers differently are refused (`ddsom`: its 3 is MAME's 4; `mbombrd`, `mpumpkin`; `cybots`, `qndream` read a button from a bit MAME has none on); 21 lines have no names of FinalBurn Neo's own, 20 another button count, 6 a button off the reviewed ports. **MAME 2003-Plus:** `mame078_ports.py` reads MAME 0.78's own `INPUT_PORTS` (`m2003src`, a sparse clone of its `src/drivers` at the pin; no names), ties its ports to MAME 0.289's by player 1's joystick, coin and start, and requires the same bits as well; 8 sets numbered differently there are refused, and every set whose FinalBurn Neo names are a Capcom punch / kick group (155 lines: the Street Fighter, Darkstalkers, Marvel games) is left out, since MAME 2003-Plus's own RetroArch names call the medium punch "Strong Punch". 100 lines are marked (25 parents: `ffight`, `dino`, `punisher`, `captcomm`, `knights`, `kod`, `wof`, `19xx`, `1944`, `1941`, `mercs`, `ghouls` ...).

**Thimsy's table.** 98 parent sets, written by the project from how each game plays (Apache-2.0), one line each: set, buttons, names in MAME's numbering, and how that order was settled: `neogeo` (A-D, buttons 1-4 in every core: 30 sets, every KOF from 94 to 2003 "Light Punch / Light Kick / Heavy Punch / Heavy Kick", Garou, Fatal Fury 2 and Special, SVC Chaos, Samurai Shodown 1-2 "Light / Medium Slash, Light / Medium Kick" and 3-5 / V Special "Light / Medium / Heavy Slash, Kick", Last Blade 1-2 "Light Slash / Heavy Slash / Kick / Deflect", Art of Fighting 1-2 "Punch / Kick / Strong Attack / Taunt", Metal Slug 1-5 and X "Shoot / Jump / Grenade"), `one` (20 one-button games: Donkey Kong "Jump", Galaga "Shoot", Joust "Flap", BurgerTime "Pepper", Rally-X "Smoke" ...), `comment` (MAME's driver says what the button does, in the set's own `INPUT_PORTS` block: Nemesis "Power-Up / Missile / Shoot", Double Dragon 3 "Punch / Jump / Kick"), `game` (46 sets: Konami's TMNT, Turtles in Time, Simpsons, X-Men, Sunset Riders, Vendetta, Contra, Scramble; Double Dragon II "Attack Left / Jump / Attack Right" (the layout MAME's `technos/renegade.cpp` names on the same Technos ports: left attack on button 1, jump on 2, right attack on the extra port's button 3), Snow Bros "Shoot / Jump", Golden Axe, Shinobi, Gauntlet 1-2, Bubble Bobble, Rainbow Islands, Rastan, NewZealand Story, Elevator Action, Capcom's 1942, 1943, Commando, Ghosts'n Goblins, Black Tiger, Legendary Wings, Tiger Road, R-Type 1-2, and the shoot-em-ups' "Shoot / Bomb"; to be checked by playing, TODO test 44). `merge.py` writes the names, with `names=thimsy` in the extras, where a core names none of the set's buttons and has the same known count; MAME as written; FinalBurn Neo and MAME 2003-Plus as written for Neo Geo and one-button games, else reordered by where that core reads each button (`button_order.py`, tied by the joystick, coin and start), or not at all: Golden Axe and Shinobi under FinalBurn Neo read "Magic" on its button 1 (MAME's button 3, bit 0) and Nemesis under MAME 2003-Plus is renumbered the same way; Under FinalBurn Neo, Batsugun, Contra, Double Dragon II, Dogyuun, Rastan, Simpsons, NewZealand Story, Truxton, Twin Cobra and Vendetta stay generic (the order is not proven: MAME's ports for them are not read by the parser, or a button is on a port no anchor ties); under MAME 2003-Plus, Contra, Double Dragon II, Dogyuun, Golden Axe, Rastan, Shinobi, Strikers 1945 II, Simpsons, NewZealand Story, Truxton, Twin Cobra and Vendetta (order not proven), Batsugun, Gunbird, R-Type, Strikers 1945 and Snow Bros (another button count in that core) and Rainbow Islands (not in that core). A clone proves its own order (`merge.thimsy_order`); only a clone MAME 0.289 has no readable ports for (renamed since, as `bublbob1`, `gaunt2p`, `gngknight`, or behind a macro the parser does not expand, as `gradius`'s `KONAMI8_B132`) takes its parent's proof, and only when the core reads its inputs exactly as the parent's; a clone the core's sources don't have gets nothing. 734 `mame.tsv`, 927 `fbneo.tsv` and 400 `mame2003_plus.tsv` lines (clones included). Every name is a translated term: `merge.py terms` takes all of them; 18 new terms and the two notes are in `uiStrings()` and all 21 translation files (154 terms).

**Coverage** (`tools/arcade-inputs/survey/names_coverage.py`, sets with known button positions and at least one button; clones count): libretro MAME 1,643 to 2,769 of 10,156 named (16.2% to 27.3%; 392 by FinalBurn Neo's names, 734 by Thimsy's); FinalBurn Neo 1,510 to 2,437 of 8,496 (17.8% to 28.7%; 927 Thimsy's); MAME 2003-Plus 430 to 930 of 5,412 (7.9% to 17.2%; 100 and 400). The 65 popular titles with buttons in `survey/popular.txt` (a reconstruction of §15.1's list of about 60; Pac-Man and Robotron have none): MAME 13 to 62 named, FinalBurn Neo 32 to 59, MAME 2003-Plus 12 to 45. The list was rebuilt after Thimsy's table was written and holds many of the titles it targets, so these figures measure coverage of the targeted titles, not of popularity. Still generic: Real Bout Fatal Fury 2 and Double Dragon under every core (their button order was not certain enough to write), Kinst under FinalBurn Neo, and under MAME 2003-Plus the Capcom fighters (left out above) and the games whose order isn't proven there.

**Overlay.** The layout badge is unchanged; the header's notes line (§14 phase 4) adds "Button names from FinalBurn Neo" or "Button names written by Thimsy" when such names are shown (`arcade::namesNote`); the core's own names get no note. The golden scenes hold their own text, so no frame changed (no scene was added: the note is one more string in the existing header line, covered by the reader tests). RetroArch's Quick Menu > Controls stays as each core reports it (§15.3: the wrapper is not shipped).

**Tests.** Python (`test_arcade_inputs`): `ButtonOrder` (tied, renumbered, refused), `SourceReaders` (FinalBurn Neo input lists, MAME 0.78 ports), `ThimsyNames` (the file's rules, refused lines, each core's numbering, a clone's own proof), `FbneoMarks` (marked by position, every refusal, MAME 2003-Plus's punch / kick rule), `NamesInTheTables` (every mark names a FinalBurn Neo line with its own names and the same count; Thimsy's names the same set of names in each core). C++ (host g++, the gtest shim): `ArcadeNames` (where the names come from, borrowing, the note, Metal Slug under MAME profiles on / off, FinalBurn Neo Classic / Modern / 6-Button, MAME 2003-Plus devices 1 / 769), the readers' `NamesFromFinalBurnNeo` and `ThimsysNamesInEachCore`: NanoButtonMapArcade_test 29/29, NanoButtonMapReaders_test 67/67, NanoButtonMap_test 33/33, `test_nano_units` 23/23 (AOSP clang), `test_arcade_inputs` 70 with the slow ones (the regeneration test skipped: no `work/arcade-inputs` in the repo; the tables were regenerated in WSL from `/root/arcade-inputs`, the README flow).

**Review (2026-12-02).** Snow Bros was marked `comment` with "Jump / Shoot", but the `// jump` / `// fire` comments in `kaneko/snowbros.cpp` are Hyper Pacman's and Cookie & Bibi 2's, not in Snow Bros's own `INPUT_PORTS` (which has none): now "Shoot / Jump", `game`, as the table's rule for a two-button action game. Double Dragon II had Jump on button 3; on Technos's ports Jump is button 2 (`technos/renegade.cpp` names that layout, and Double Dragon II took over Renegade's left / right attacks): now "Attack Left / Jump / Attack Right". Double Dragon 1 is out of the table until it is played: Jump is likely button 2 too, but which button punches and which kicks is not certain. A clone no longer takes its parent's order proof when its own fails, or when the core reads its inputs differently from the parent (10 MAME 2003-Plus lines, such as `tmnt22p` and the Sunset Riders bootlegs, and FinalBurn Neo's `explorer2` and `ssridershs`, went back to generic names); `gradius` keeps `nemesis`'s proof (MAME's ports for it are behind a macro the parser does not read, FinalBurn Neo reads it as `nemesis`). A lock refresh now names every table made from the changed core's sources, not only the core's own (`check_arcade_tables.py` `DEPENDS`: FinalBurn Neo's refresh names `mame.tsv` and `mame2003_plus.tsv` for their `names=fbneo` marks, MAME's names `fbneo.tsv` and `mame2003_plus.tsv` for the order of Thimsy's names), and the README runs FinalBurn Neo's table first. That Thimsy's names are its own rests on how the table was written: `test_arcade_inputs` only checks that its lines name none of the forbidden lists, which can't detect copying. `test_arcade_inputs`, `test_check_arcade_tables` and `test_arcade_core_wrap`: 81 tests pass (the regeneration test skipped), and the quick suite; the tables were regenerated in WSL from `/root/arcade-inputs`; terms unchanged (154).

**Not verified:** the `game` entries' button order on real hardware or by playing (TODO test 44); nothing ran on the Cube; no Soong build.

## Sources

- FBNeo: https://github.com/finalburnneo/FBNeo (`src/burner/libretro/retro_input.cpp`, `retro_input.h`, `retro_common.cpp`, `src/license.txt`); docs https://docs.libretro.com/library/fbneo/
- libretro MAME: https://github.com/libretro/mame (`src/osd/modules/input/input_retro.cpp`, `src/osd/libretro/libretro-internal/libretro.cpp`, `libretro_core_options.h`, `retro_init.cpp`)
- MAME: https://github.com/mamedev/mame (`src/frontend/mame/infoxml.cpp`, `src/emu/inpttype.ipp`), `mame0289lx.zip` from the 0.289 release; cfg format https://docs.mamedev.org/advanced/ctrlr_config.html
- MAME 2003-Plus: https://github.com/libretro/mame2003-plus-libretro (`src/controls.c`, `src/mame2003/mame2003.c`); docs https://docs.libretro.com/development/cores/core-specific/mame-2003-plus/
- RetroArch v1.22.2: `command.c`, `runloop.c`, `verbosity.c`, `config.def.h`, `configuration.c`
- MAME 2003-Plus licence: https://github.com/libretro/mame2003-plus-libretro/blob/master/LICENSE.md
- FBNeo Killer Instinct driver: `src/burn/drv/midway/d_kinst.cpp`; MAME OutRun ports: `src/mame/sega/segaorun.cpp`
- ES-DE controller badges: https://gitlab.com/es-de/emulationstation-de/-/raw/master/es-core/src/components/BadgeComponent.cpp
- Batocera (reference only, LGPL-3.0+): `batocera_launch_libretro_mame`, `mame_controls.toml`, `roms.toml`
- controls.dat lineage: https://github.com/kpshek/ledblinky-controls-colors; ArcadeDB terms https://adb.arcadeitalia.net/service_scraper.php
- Community practice: https://knulli.org/configure/retroarch/controls/, https://github.com/christianhaitian/arkos/wiki/ArkOS-Emulators-and-Ports-information, https://retropie.org.uk/forum/post/276034
