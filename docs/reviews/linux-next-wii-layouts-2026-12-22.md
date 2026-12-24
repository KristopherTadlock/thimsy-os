# Adversarial review: `tools/dolphin-wii/wii_layouts.py`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (511 lines). At current linux-next tip
`3f3bc53d` the file is 644 lines (+167/−31 in the file): multiplayer
profiles (Co-Star/Party/Racer/Excite Truck/ProStreet/Prime Trilogy/
Nunchuk Tilt/Classic No Pointer), per-player P2–P4 profile copies,
`others`, all four `WiimoteProfileN`/`SIDeviceN` lines, pad default
"Thimsy Player 1", and `bound_controls` also excluding constant values
and a sideways expression. The table/history/check/apply/fill machinery
below is otherwise unchanged, so the findings stand at tip unless noted;
tip's `files_of`/`apply_files` widen finding 1's surface to four copies
per profile. PR #164 does not touch the file.

Deduped against PR #160: the `NanoDolphinWii.cpp` review (fill kept
lines deleted next run, table-change orphans on device, first-section
INI reading/BOM in Nano, sidecar failures — cited, not re-raised), the
`NanoDolphinWii_test.cpp` review (lint category blindness, unpinned
game→profile mapping, `loadData`/`parseGames` validation including
duplicate id3s on the Nano side), and the `test_dolphin.py` review.
This file is the generator/lint/`--apply` side of the same data; where
a shape is the Python mirror of a filed Nano finding it is noted as
such, not counted again.

Evidence: file read in full at base, tip diffed; consumers read
(`mods/56-dolphin-wii.sh`, `tests/unit/test_dolphin_wii.py` Data/Image
tests, `games.json` shape: 33 games, 12 profiles, 29 game files, 166
actions, 47 history entries). Static review only: the local checkout tripped an execution-risk notice and relay resources went red (drive under 5% free, image build running; a light probe job was held and cancelled), so the file was read as plain text through the relay and nothing was built or run. Shapes below are by construction from the code paths cited.

## Verdict

The centre is right: one source of truth for the 12 profiles (three
bases written whole, variants as remove/change/add), the shipped texts
hashed into an append-only `history` so Nano can tell Thimsy's files
from the user's, `--check` tying the repository copies, the fixture
copy and the action lint together, and `--apply` producing the same
files for a device with no Nano step, manifest included. The weaknesses
are identity and validation at the hand-edited joins: the table, the
profile stems and the `--apply` arguments are trusted as names, paths
and INI text without ever being checked as such, `--check` proves the
files it knows about and nothing about the files beside them, and the
one destructive ordering (`--apply --wiimote`) writes before it refuses.

## Medium-high

### 1. Names are paths and INI text, unchecked: duplicate/traversing id3, unknown profile, duplicate stem

Nothing validates the hand-edited table or the profile table as
identities:

- `files_of` (`:286-293`) keys game files by `id3` in a dict: two games
  with the same `id3` collapse to the last one's text, history records
  one file, `--check` passes; `apply_files` writes the same
  `GameSettings/<id3>.ini` twice and lists it twice in the manifest.
  (Duplicate id3 was filed for Nano's parser; here the generator itself
  silently picks a winner before Nano ever sees the table, and
  `test_every_owner_game_is_in_the_table` counts games, not distinct
  id3s, so a duplicated row with a dropped game still reads 33.)
- `id3` is interpolated into paths unsanitised (`:292`, `:466-469`):
  `"../../evil"` writes outside `GameSettings/` in `--apply` (the file lands two levels up, outside `OUT_DIR`'s game folder) and
  puts a traversing name in `history` and the manifest's device path.
  A profile name or stem with `/` does the same on the profile side
  (`:322`, `:459-462`); `card` and `pad` are interpolated into the
  manifest and the INI text the same way, so a newline in either
  injects manifest lines / INI keys.
- A game naming a profile that is not in `PROFILES` and not
  `"default"` is written happily: `game_text` emits
  `WiimoteProfile1 = Thimsy Nope`, history hashes it, and
  `action_problems` only notices if the game has actions (then as
  "not bound by Thimsy Nope", `:360-370`); with no actions `--check`
  passes and the shipped game file points at a profile that does not
  exist. The C++ test `EveryGameNamesAShippedProfile` catches this in
  the unit suite, but the generator's own gate — the one
  `56-dolphin-wii.sh` runs at image build — does not.
- Two profiles sharing a file stem collide in `wanted` (`:321-322`):
  the dict keeps the last text, `--check` compares that one file,
  history still records both display names, and the image installs one
  profile's text under the shared stem while `games.json` lists both
  profiles pointing at it. At tip each collision is four
  P1–P4 files.
- `sidevice0` is `%d`-formatted (`:273`): `true` writes `SIDevice0 = 1`
  (plugging a pad in, the opposite of the documented 0), `0.5` writes
  `0`, and a string crashes with a traceback instead of a lint problem.
  A newline in `profile` injects arbitrary `[Core]` lines into the
  game file the same way.

### 2. `--check` is a subset proof: extra files ship, and the build gate skips the fixture copy

`check` (`:378-388`) compares exactly the paths in `wanted` and nothing
else. A profile `.ini` left in `mods/dolphin-wii/profiles/` after a
rename/removal is not flagged, and `56-dolphin-wii.sh` installs
`profiles/*.ini` by glob — so the retired profile ships in the image
even though `games.json` no longer lists it, the generator-side half
of the device-orphan finding already filed for Nano. The same holds
for extra files in the fixture copy and, in `--apply`, for stale files
already in `OUT_DIR` (the manifest does not list them, but nothing
says the folder is clean). And the one caller that gates the image,
`56-dolphin-wii.sh:22`, runs `--check` with no `NANO_DIR`, so the
fixture copy is not checked there at all; only the unit test compares
it, and only for the stems `PROFILES` currently names.

### 3. `--apply --wiimote` writes everything, then refuses

`apply_files` writes all profiles and game files first (`:456-469`)
and only then reads the `--wiimote` file and exits if Wii Remote 1
already binds something (`:470-474`). The refusal message says the
file is "left as it is", but `OUT_DIR` has been mutated and
`manifest.txt` has not been rewritten — a stale manifest from a
previous run still describes the folder, now with new profile/game
files beside it (refusal after `RMC.ini` written, stale
manifest untouched). The TODO workflow pushes by manifest, so the
stale-manifest state is exactly the one that misleads. Reading and
filling the wiimote first costs nothing; the ordering is the bug.

### 4. `variant()` remove is silent, and the profile data has no schema

`variant` asserts on `change` keys the base lacks and on `add` keys
already present (`:151`, `:156`), but `remove` of a key the base does
not have is a silent no-op (removing `"Butons/A"` leaves
`Buttons/A` bound, length unchanged). A typo in a remove list — the
one edit whose whole purpose is unbinding a control (IR in NSMB/Skyward,
shake in Other M, D-Pad in Prime 3) — ships the control still bound,
and `--check` passes because the generated file matches the generator.
Beyond that, nothing validates the profile lines themselves: duplicate
keys in a base are emitted twice (`change` rewrites both copies;
Dolphin reads one), a misspelled key (`Butons/A`) is emitted and then
counts as a bound control for the action lint (`bound_controls`,
`:337-347`), and expression values (backticks, `toggle()`, `&`/`|`)
are never parsed. The asserts that do exist vanish under `python3 -O`.
The C++ lint in the unit tests checks categories of the shipped
profiles; it cannot see a key that was meant to be removed or a key
Dolphin does not know.

### 5. `fill_wiimote1` identity is first-match and case-exact (Python mirror)

The `--apply` fill is meant to mirror Nano's `fillWiimote1`, and it
inherits the filed first-section/BOM shapes; the Python-specific
residue, by construction:

- Duplicate `Extension` lines both survive (`has` only suppresses the
  appended one): `Extension = Nunchuk` then `Extension = Classic`
  stays, so whichever Dolphin reads last wins and the fill does not
  guarantee the Nunchuk it claims to make. Duplicate `Device`/
  `Rumble/Motor` have the same shape.
- A custom IMU binding (`IMUAccelerometer/Up = \`Button A\``) is
  neither a bind that refuses the fill (`BIND_PREFIXES`, `:405`, has
  no IMU prefix) nor dropped (only Dolphin's exact default text is,
  `:429`): the fill proceeds and keeps it, so a remote the user had
  partly bound by motion is treated as binding nothing.
- `Source = 0` is kept and never set: a Wii Remote 1 Dolphin has
  switched off stays off after the fill, with the full layout written
  under it. (Nano's classifier excludes `Source`; whether Nano's fill
  sets it is the C++ side — the mirror does not.)
- Lowercase `buttons/a = ...` is not a bind prefix, so the fill
  proceeds and appends the layout beside it; a `[ Wiimote1 ]` header
  or a BOM before `[Wiimote1]` is not recognised and a second section
  is appended (the BOM half is the filed Nano shape; here it also
  means the bound check never sees the real section).

## Medium

- **The lint crashes on the shapes it exists to catch.**
  `action_problems` assumes dicts and strings: a non-dict action or an
  integer `control` raises `AttributeError`/`TypeError`
  instead of a problem line; a game missing `id3`/`profile` raises
  `KeyError` in the lint, in `files_of` and in `apply_files`. A typo'd
  `"actionz"` key silently means no actions and no lint. Group and
  member controls overlap freely (`Shake` and `Shake/X` both pass) although "named twice" is the stated rule, and the action
  text rule accepts punctuation/digits/non-English within 1–3
  whitespace-separated tokens.
- **`--write` does not lint.** `main` runs `action_problems` only for
  `--check` (`:495-499`); `--write` happily regenerates `games.json`
  (and history) around bad actions, an unknown profile or a duplicate
  id3, and reports success. The check gate catches it later, but the
  history hashes for the bad texts are already recorded and stay
  forever by design.
- **History trusts its own shape.** `updated_games` (`:296-310`) keeps
  existing entries verbatim: duplicate `(name, version)` pairs, a
  hash recorded under the wrong name, or a non-integer version all
  pass through (duplicate version 1 entries are kept; the unit
  test checks uniqueness on the shipped file, the generator does not
  enforce it). Renaming a profile starts its history at version 1
  under the new name while the old name's entries remain — intended
  for recognition, but combined with finding 2 the old `.ini` also
  remains in the tree and ships.
- **Writes are truncating and partial.** `write` (`:391-395`) rewrites
  every file in place, unchanged ones included, with no temp file,
  fsync or ordering guarantee: a crash or a bad `NANO_DIR` midway
  leaves `games.json` rewritten but profiles/fixtures stale (or a torn
  `games.json` the next run cannot parse). `check` treats `OSError` as
  stale but a non-UTF-8 profile raises `UnicodeDecodeError` as a
  traceback. Duplicate keys or `NaN` in hand-edited
  `games.json` are accepted by Python's `json` and re-emitted
  (`dumps`, `:313-314`) in a form Nano's parser may not accept.
- **CLI parsing is positional pairing.** `--apply` options are
  `dict(zip(argv[4::2], argv[5::2]))` (`:485`): a repeated `--pad`
  silently takes the last, a value that looks like a flag is consumed
  as a value, and there is no `--pad=` form. `--check` reports action
  problems *or* stale files, never both (`:496-502`).
- **`ROOT` follows the invoked path, not the real file** (`:42`):
  `abspath` without `realpath`, so running through a symlink in
  another tree reads/writes that tree's `mods/dolphin-wii`. The
  in-tree callers use the real path; a copied/symlinked tool is a
  footgun with `--write`.
- **Base-profile facts taken on trust.** `CLASSIC` binds no `IR/*`
  keys and no remote `Buttons/*` (tip adds `IR/Hide` only in the
  No-Pointer variant, implying the base Classic pointer sits wherever
  Dolphin defaults it); `Device = Android/1/...` with rumble on
  `Android/0/Device Sensors` is asserted in every profile and pinned
  by the LF test's first line, but nothing here ties the index or the
  axis/button spellings (`Axis 18+`, `Select`, `@(Select+...)`) to
  Dolphin's or the pad's actual names — that tie is the unit-test
  lint's categories, filed there.

## Cleared

- Hash/history design: SHA-256 over the `@PAD@` LF text, append-only,
  version increments per name, current text always recorded; the
  shipped 47 entries cover the 12 profiles + 29 game files.
- `variant` change/add assertions and Rumble-stays-last ordering;
  re-adding a removed key (Skyward IR) works as intended.
- `bound_controls` setting-key exclusion and the upright-expression
  rule (tip extends both correctly); the shipped 166 actions lint
  clean and every game has actions.
- `--apply` manifest shape, default-profile games getting no file,
  `SIDevice0` only where the table says so; fill keeping the owner's
  device/extension/rumble lines and refusing a bound remote (the
  exact shapes the tests present).
- LF/no-BOM output, `newline="\n"` on writes, deterministic ordering
  (dict order, sorted history).

## Refactors, in leverage order

1. One `table_problems(games)` validation used by `--check`, `--write`
   and `--apply`: id3 shape/uniqueness, profile known-or-default,
   `sidevice0` in {0, null}, stem uniqueness, action shapes as
   problems not exceptions. Most of findings 1 and the lint crashes
   die here.
2. `--check` as an exact-set proof over `mods/dolphin-wii/profiles/`
   (and the fixture dir when given), and `56-dolphin-wii.sh` passing
   the nano dir or the fixture check moving into the unit gate it
   already effectively is.
3. `apply_files`: read/fill the wiimote and validate card/pad/id3
   before writing anything; write the manifest last to a temp name
   and rename, or refuse a non-empty `OUT_DIR` without a flag.
4. `variant` asserting remove keys exist (and bases having no
   duplicate keys), plus a known-keys/expression sanity list shared
   with `bound_controls` so a misspelled key cannot become a bound
   control.
5. Atomic `write` (temp + rename) and `realpath` for `ROOT`.

## Gaps

Static review only (see Evidence); no Dolphin/device run, so which duplicate
key/section Dolphin reads last, whether `Source = 0` survives a
profile load, and the Classic pointer default are assessed from the
INI conventions in the tree, not observed. Tip assessed by diff, not
re-run. The `--check`/`--apply` counts (12 profiles, 29 game files, 41 manifest lines) are from the table and the unit test, not a run here.
