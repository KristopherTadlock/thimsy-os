# Arcade input tables

The Button Map overlay's per-game layer for arcade cores (`arcade_controls_plan.md`). These host
scripts read the shipped cores' own sources and MAME's official game list, at the commits the
locked cores were built from, and write one sorted table per core into `mods/buttonmap-arcade/`.
`mods/51-buttonmap-arcade.sh` installs the tables into `/system/etc/nano_xmb/buttonmap/arcade/`,
where Nano looks a game up by its zip name (`NanoButtonMapArcade.cpp`). Nothing is fetched or
generated on the device, and nothing here runs code from the files it reads.

| File | What it does |
|---|---|
| `fetch_sources.sh` | Fetches the inputs into `work/arcade-inputs/` (never committed), each checked by SHA-256 |
| `pins.txt` | The upstream commit and `.so` size of each shipped core |
| `mame_listxml.py` | Panel class, players, stick ways, buttons and parent per set, from MAME 0.289's `-listxml`, for the drivers in libretro MAME's `arcade.flt` |
| `mame_profiles.py` | libretro MAME's button profiles (`Input_Binding`, an if / else-if chain, first match wins) |
| `mame2003p.py` | MAME 2003-Plus's device tables (`mame2003.c`) and button counts (`controls.c`, numbers only) |
| `merge.py` | Writes `mame.tsv` and `mame2003_plus.tsv` (format in its docstring and in the plan, §7.1) |
| `survey/` | The planning surveys (counts in the plan's §2 and §5), kept for reference |

FinalBurn Neo's table (phase 2) comes from a host harness built from FBNeo's own input code.

## Refreshing

With every core lock refresh (`scripts/refresh_cores.sh`), on the build host and never while an
AOSP build runs:

1. Put the new commits and `.so` sizes in `pins.txt` (the commit is in the core zip: libretro MAME's
   `build_version` "0.289 (5f5a0774)", MAME 2003-Plus's `GIT_VERSION`, FBNeo's `library_version`).
2. Update the hashes in `fetch_sources.sh` and run it.
3. `python3 tools/arcade-inputs/merge.py mamearcade work/arcade-inputs mods/buttonmap-arcade/mame.tsv`
   and the same for `mame2003_plus`; add `--cores DIR` (a folder with the locked core zips, such as
   the build cache) to fill `#soSha256`.
4. `tests/run.sh quick -k arcade` checks the tables; `tests/run.sh slow -k arcade` also rebuilds
   them from `work/arcade-inputs` and compares.

The build fails when a table's `#lockSha256` is not the lock's hash for its core
(`51-buttonmap-arcade.sh`; `ALLOW_STALE=1` builds anyway, with the old table).

## Licences

- `mame.tsv`: derived from MAME 0.289's `-listxml` (MAME is GPL-2.0-or-later, many files
  BSD-3-Clause) and libretro/mame's `input_retro.cpp` (the repository's GPL-2.0-or-later). Credited in
  `NOTICE`.
- `mame2003_plus.tsv`: numbers only (button counts, device tables, classes) from MAME 2003-Plus's
  `controls.c`, `mame2003.c` and `metadata/mame2003-plus.xml`. No button names and none of
  `controls.c`'s prose are copied (decision D5): its licence forbids distributing a modified version,
  and its names came from controls.dat, whose licence is unknown. Button names for these games come
  from MAME 0.289's own names by set name (phase 3).
- FinalBurn Neo's data (phase 2) ships under FBNeo's licence, with `LICENSE.fbneo.txt` beside it.

## Never shipped (decision D6)

No data from these sources goes into the image, not even reformatted; at most a build-time
cross-check that leaves no trace in the output:

- controls.ini, controls.xml, controls.json, controls.dat, colors.ini (the LEDBlinky / controls.dat
  project: no licence)
- ArcadeDB (adb.arcadeitalia.net): site terms grant no redistribution
- ScreenScraper, LaunchBox, HyperSpin: site terms
- Batocera's `roms.toml` and `mame_controls.toml`: reference only

`tests/unit/test_arcade_inputs.py` checks that `mods/buttonmap-arcade/` holds only the generated
tables and nothing from these sources.
