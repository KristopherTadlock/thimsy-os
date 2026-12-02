# Arcade input tables

The Button Map overlay's per-game layer for arcade cores (`arcade_controls_plan.md`). These host
tools read the shipped cores' own sources and MAME's official game list, at the commits the locked
cores were built from, and write one sorted table per core into `mods/buttonmap-arcade/`.
`mods/51-buttonmap-arcade.sh` installs the tables (and FinalBurn Neo's licence beside its table) into
`/system/etc/nano_xmb/buttonmap/arcade/`, where Nano looks a game up by its zip name
(`NanoButtonMapArcade.cpp`). Nothing is fetched or generated on the device. The Python scripts read
their inputs as text and run nothing from them; the FinalBurn Neo harness is built from FinalBurn
Neo's own code, on the build host only.

| File | What it does |
|---|---|
| `fetch_sources.sh` | Fetches the inputs into `work/arcade-inputs/` (never committed), each checked by SHA-256 or by its commit: libretro MAME's and MAME 2003-Plus's files, MAME 0.289's `-listxml`, and MAME's drivers at tag mame0289 (a sparse clone, for the names) |
| `pins.txt` | The upstream commit and `.so` size of each shipped core |
| `mame_listxml.py` | Panel class, players, stick ways, buttons and parent per set, from MAME 0.289's `-listxml`, for the drivers in libretro MAME's `arcade.flt` |
| `mame_profiles.py` | libretro MAME's button profiles (`Input_Binding`, an if / else-if chain, first match wins) |
| `mame_portnames.py` | Player 1's button names and positions, pedals and analog controls per set, from MAME's drivers' `INPUT_PORTS` blocks (phase 3) |
| `mame2003p.py` | MAME 2003-Plus's device tables (`mame2003.c`) and button counts (`controls.c`, numbers only) |
| `fbneo/fbneo_dump.cpp`, `fbneo/build_fbneo_dump.sh` | FinalBurn Neo's per-device button map and names for every driver, from its own libretro input code (phase 2): the script clones FBNeo at the pinned commit, builds its drivers with the harness, and runs it |
| `merge.py` | Writes `mame.tsv`, `mame2003_plus.tsv` and `fbneo.tsv` (format in its docstring and in the plan, §7.1); beyond each core's own names (plan §15.6): FinalBurn Neo's names for reviewed Capcom sets under MAME and MAME 2003-Plus as a mark only (`names=fbneo:SET`: Nano reads the names from `fbneo.tsv`), where FinalBurn Neo reads each button from the same bit as MAME's button of that number (and, for MAME 2003-Plus, MAME 2003-Plus too, and never a Capcom punch / kick group, whose words that core's RetroArch names use for other buttons); and `thimsy_names.tsv`'s names (`names=thimsy`) where a core names none of a set's buttons, in that core's numbering, proven per set (a clone MAME 0.289 has no readable ports for takes its parent's proof only when the core reads its inputs exactly as the parent's; else left out); with CANON's names (fewer names for the same action, plan §15.2: MAME's Jab / Strong / Fierce become Weak / Medium / Strong, in Thimsy's own vocabulary, except in `mame2003_plus.tsv`, whose core shows Jab / Strong / Fierce in RetroArch; synonyms of translated terms for buttons, not the analog pedals' names; spelling; whole labels only, a contextual group only when all of it is on the game's buttons); `crosscheck` compares MAME's names with FinalBurn Neo's (a test output, never shipped); `terms` writes the vocabulary Nano translates (`ps3xmb/buttonmap/arcade_terms.txt` in the patch: labels used by 15 or more sets of game classes, plus two fixed lists) |
| `thimsy_names.tsv` | Thimsy's own button names for about 100 popular games no shipped source names (plan §15.6; the owner's answer A, 2026-12-02): written by the project from how each game plays, never copied from controls.ini / controls.xml / controls.dat / colors.ini, ArcadeDB, LaunchBox, Batocera or any list without a licence to ship (D6). One line per parent set, in MAME's button numbering, with how that order was settled. That the names are Thimsy's own rests on how the file was written; the unit test only checks that the forbidden lists are not named in its lines |
| `fbneo_src.py` | Where FinalBurn Neo reads each player-1 button, per set, from its drivers' input lists (text only) |
| `mame078_ports.py` | Where MAME 2003-Plus (MAME 0.78) reads each player-1 button, per set, from its drivers' `INPUT_PORTS` (text only; no names) |
| `button_order.py` | Whether another emulator numbers a game's buttons as MAME 0.289 does: by the bit each button is read from, tied to MAME's ports by a reviewed table (Capcom CPS-1 / CPS-2) or by player 1's joystick, coin and start; never by a name |
| `survey/` | The planning surveys (counts in the plan's §2 and §5), kept for reference; `names_coverage.py` measures how many sets each table names, and by which source, overall and for `popular.txt` |

## Refreshing

With every core lock refresh (`scripts/refresh_cores.sh` names the arcade tables whose core changed,
and the tables made from that core's sources: `check_arcade_tables.py`'s `DEPENDS`), on the build
host and never while an AOSP build runs.

The tables depend on each other's sources, which no header records: `mame.tsv`'s and
`mame2003_plus.tsv`'s `names=fbneo` marks were proven against FinalBurn Neo's source and the
`fbneo.tsv` beside them (`--fbneo-table` names another), and `fbneo.tsv` and `mame2003_plus.tsv` order
Thimsy's names by MAME 0.289's ports. So a refresh of FinalBurn Neo regenerates all three tables, and
a refresh of libretro MAME regenerates all three as well; FinalBurn Neo's always first (step 3). The
MAME tables also need FinalBurn Neo's source (the harness's clone in `work/arcade-inputs/fbneo`) and
MAME 2003-Plus's drivers (`m2003src`, from `fetch_sources.sh`).

1. Put the new commits and `.so` sizes in `pins.txt` (the commit is in the core zip: libretro MAME's
   `build_version` "0.289 (5f5a0774)", MAME 2003-Plus's `GIT_VERSION`, FBNeo's `library_version`
   "... GIT85c8923"). A new MAME version also needs the new tag in `fetch_sources.sh`.
2. Update the hashes in `fetch_sources.sh` and run it.
3. FinalBurn Neo, by hand: `tools/arcade-inputs/fbneo/build_fbneo_dump.sh work/arcade-inputs`
   (compiles all of FBNeo's drivers, about 10 minutes on 14 cores; it refuses to start, and stops,
   while an AOSP build runs; a Linux file system builds much faster than a Windows mount; not needed
   when FinalBurn Neo's pin is unchanged and `work/arcade-inputs/fbneo_dump.txt` is its dump), then
   `python3 tools/arcade-inputs/merge.py fbneo work/arcade-inputs mods/buttonmap-arcade/fbneo.tsv`.
4. `python3 tools/arcade-inputs/merge.py mamearcade work/arcade-inputs mods/buttonmap-arcade/mame.tsv`
   and the same for `mame2003_plus`; add `--cores DIR` (a folder with the locked core zips, such as
   the build cache) to fill `#soSha256`.
5. `python3 tools/arcade-inputs/merge.py terms <patch tree>/ps3xmb/buttonmap/arcade_terms.txt
   mods/buttonmap-arcade/*.tsv`; a new term needs its string in `uiStrings()` and all 21
   translation files (the patch). A new spelling of a translated name goes in CANON (`merge.py`), with
   a test, rather than into the vocabulary.
6. `tests/run.sh quick -k arcade` checks the tables (and the cross-check thresholds);
   `tests/run.sh slow -k arcade` also rebuilds them from `work/arcade-inputs` and compares.

The build fails when a table's `#lockSha256` is not the lock's hash for its core
(`51-buttonmap-arcade.sh`), or when the shipped `.so` is not the table's `#soSize` / `#soSha256`
(`10-update-emulators.sh`, `scripts/check_arcade_tables.py`); `ALLOW_STALE=1` builds anyway, with
the old table.

## Licences

- `mame.tsv`: derived from MAME 0.289's `-listxml` and its drivers' button names (MAME is
  GPL-2.0-or-later, many files BSD-3-Clause) and libretro/mame's `input_retro.cpp` (the repository's
  GPL-2.0-or-later). Credited in `NOTICE`. Its `names=fbneo:SET` marks hold no FinalBurn Neo text.
- `thimsy_names.tsv` and the `names=thimsy` labels in the three tables: the Thimsy project's own
  work, Apache-2.0 like the rest of the repository.
- `mame2003_plus.tsv`: numbers (button counts, device tables, classes) from MAME 2003-Plus's
  `controls.c`, `mame2003.c` and `metadata/mame2003-plus.xml`. No button names and none of
  `controls.c`'s prose are copied (decision D5): its licence forbids distributing a modified version,
  and its names came from controls.dat, whose licence is unknown. Its button names are MAME 0.289's
  for the same set name, where the button counts agree.
- `fbneo.tsv`: derived from FinalBurn Neo's drivers and libretro input code; ships under FinalBurn
  Neo's licence (non-commercial, no donation requests, changes to its code published), with
  `LICENSE.fbneo.txt` (its `src/license.txt`, verbatim) beside it and in `NOTICE`. The harness in
  `fbneo/` is that published change.

## Never shipped (decision D6)

No data from these sources goes into the image, not even reformatted; at most a build-time
cross-check that leaves no trace in the output:

- controls.ini, controls.xml, controls.json, controls.dat, colors.ini (the LEDBlinky / controls.dat
  project: no licence)
- ArcadeDB (adb.arcadeitalia.net): site terms grant no redistribution
- ScreenScraper, LaunchBox, HyperSpin: site terms
- Batocera's `roms.toml` and `mame_controls.toml`: reference only

`tests/unit/test_arcade_inputs.py` checks that `mods/buttonmap-arcade/` holds only the generated
tables and FinalBurn Neo's licence, and nothing from these sources.
