# Adversarial review: `nano/NanoEmuSync.cpp`

Queue base `373eaef6` (668 lines; header 247). At current
`linux-next` tip `fe5b0e7ab` the only delta is the one-line
`drastic` row removal (`dad300a19`, already noted in the
test review). Every finding below stands at tip. Review
only — no fixes, no merges.

Deduped against the `NanoEmuSync_test.cpp` review (which
already filed this file's parser middle band: `isJsonList`
lexical/wrong-shape acceptance, `baseLoad` corrupt-line
acceptance driving deletions, `items()` pinned by name
only, `repoint` prefix/sibling rewrite, textual merge
identity, `unpackedTogether` false-positive band, plan
state gaps, `skipFile`/`hash`/`treeUris` test gaps) and
the `NanoSdMove.cpp` review (executor: symlink following,
adopted-card identity, stamp-only change detection,
signed-overflow UB in `sdSyncStamp`, deletion rechecks).
Items below are new subject-level issues those reviews did
not file.

Evidence: full read of the file and header at base, tip
diff, consumer call sites in `NanoSdMove.cpp` (sync loop,
`sdGrantsFrom`, split/whole plans), build wiring
(`nano/build/sources.txt`), and a probe program compiled
from a base extract under ASan/UBSan exercising the
behaviours marked probe-verified. No device run; real app
file dialects from the subject's comments, not captures.

## Architecture verdict

The pure-decision shape is right and unusually well
documented: `decide`, the merges, the plans and the path
forms are host-testable, the header states each contract,
and the executor (`NanoSdMove.cpp`) owns all filesystem
effects. The weaknesses are (a) this Android-shaped table
and namespace sitting in the shared core, and (b) three
small parsers (`prefsEntry`, `iniSections`, `treeUris`)
whose failure mode is silently doing nothing — the exact
shape that loses a setting without a log line.

## Findings (new only)

### Medium

1. **An XML comment (or any earlier `name="key"` that is
   not a real entry) disables the Dolphin local-key
   protection entirely** (`prefsEntry`, `:189-213`).
   The search finds the first `name="sysDirectoryVersion"`;
   inside `<!-- name="sysDirectoryVersion" -->` it derives
   tag name `!--`, looks for `</>`, does not find it, and
   returns `npos` — aborting the search instead of
   continuing to the real entry. Probe-verified:
   `dropLocalKeys` leaves the real entry in place and
   `staleLocalKey` returns false with `needs` missing, so
   a card copy can bring `sysDirectoryVersion` into a
   fresh Dolphin (the test-43 Sys-folder loss this code
   exists to prevent) and the stale-key repair never
   fires. Android's writer emits no comments, but the
   card copy is explicitly a file a PC may have edited,
   and any earlier attribute value or text node containing
   the literal `name="key"` with no matching close tag
   does the same. Fix: on a candidate that does not parse
   as an entry, continue searching from `at + 1` instead
   of returning `npos` (same for the `gt == npos` arm).

2. **Android-only table and paths in `[core]`, linked
   into the Linux build** (`items()`/`localKeys()`/
   `appPath`/`cardGroupsFrom`, `:44-88,158-187,256-262`;
   `sources.txt` line 140 is in `[core]`, line 455 in
   `[host]`). The file is `namespace android::emusync`,
   hardcodes Android package names, `/data/data/<pkg>`,
   `/data/media/0/Android/data`, `/storage/<id>`,
   `/mnt/media_rw/<id>` and the `sys.gammaos.card_groups.`
   property — and its only consumer is `NanoSdMove.cpp`.
   The pure decisions (`decide`, merges, plans) are
   genuinely shared; the table and path forms are not,
   and there is no seam between them, so Linux links the
   whole Android catalogue (same shape as the
   `NanoAppFiles.cpp` `[core]` finding, different file).
   If Linux ever grows emulator-settings sync, it inherits
   Android package identity instead of a per-platform
   table behind the shared decision core. Fix: split
   decisions (core) from the item/local-key tables and
   path forms (platform), or move the file to the
   firmware section until a Linux consumer exists.

3. **`mergeGames` drops indented sections and later
   duplicate sections** (`iniSections`, `:460-484`;
   `mergeGames`, `:578-594`). A section header must start
   at column 0 (after an optional BOM): probe-verified,
   an app copy with `  [sky]` merges to the card copy
   alone — the game is silently not kept, which is the
   one thing `mergeGames` exists to prevent, and a
   PC-edited scummvm.ini is a stated input. ScummVM's own
   parser trims leading whitespace, so the app copy is
   valid to ScummVM and invisible here; its settings also
   attach to the previous section for comment-ownership
   purposes. Duplicate sections in the app copy: the
   first is appended, the second skipped via `have`
   (probe-verified), while ini readers that merge or
   last-win would have shown ScummVM the second one's
   values. Fix: allow leading space/tab before `[`, and
   decide duplicate-section semantics explicitly (append
   both, or keep the last) rather than first-wins by
   accident.

### Medium-low

4. **`treeUris` truncates a grant path at the first
   character outside its charset, granting the parent**
   (`:431-458`). The scan stops at any character not in
   `[A-Za-z0-9%-_.~!'()*]`; probe-verified,
   `tree/1234-ABCD%3AROMs+Games` yields
   `{1234-ABCD, ROMs}`. `+` is percent-encoded by
   `Uri.encode`, so a well-formed grant is safe, but
   ScummVM's `/saf/` form and PC-edited settings are not
   guaranteed encoded, and the consumer
   (`sdGrantsFrom`) re-grants whatever folder is
   returned — a truncated path is a broader grant than
   the settings named, with no log. Volume identity is
   also case-sensitive end to end: probe-verified
   `treeUris` returns `1234-abcd` verbatim and
   `sdGrantsFrom` compares `u.first == cardId`, so a
   lower-case volume id in settings (valid hex per
   `isVolumeId`) silently gets no grant. Fix: treat an
   unexpected terminator as no-grant rather than a
   shorter path, and compare volume ids case-insensitively
   (or normalise in `treeUris`/`cardVolume`).

5. **`mergeById` keeps duplicate ids already on the
   card, and `replaced` then misreports** (`:596-623`).
   `byId.emplace` keeps the first card entry for the
   comparison, but both card entries stay in the output;
   probe-verified, card `[{id:a,v:1},{id:a,v:2}]` with app
   `[{id:a,v:2}]` returns the card text unchanged with
   `replaced=true` — so the consumer writes a `.bak` of
   an app copy that is in fact present, and WatermelonDS
   still sees two layouts with one id. The test review
   filed duplicate ids in the app copy; the card-side
   duplicate is the mirror and is unhandled. Fix: dedupe
   card entries by id in the merge (first or last,
   matching Gson's list handling), or at least compare
   against every card entry with the id before setting
   `replaced`.

6. **`baseSave`/`baseLoad` have no escaping, so a
   tab/newline in a relative name corrupts the base
   silently** (`:287-313`). Keys are
   `cardId\x1femu\x1frel` written raw, tab-separated, one
   per line. Probe-verified, a rel of `a\tb\nc` round-trips
   to a different key set (the load still returns one
   entry, under a truncated key). Filenames with tab or
   newline are legal on the internal ext4 side
   (`shared_prefs`, `files/controls`, profiles) even if
   FAT/exFAT forbids them on the card, and the failure
   mode is a base that quietly stops matching — which
   `decide` reads as never-synced (card wins) or, with a
   surviving fragment, as a deletion. This extends the
   test review's `baseLoad` finding from corrupt input to
   the writer's own output. Fix: escape or length-prefix
   the key, or reject control characters in rel at list
   time.

7. **Case-sensitive suffix/prefix identity on
   case-insensitive storage, decided nowhere**
   (`skipFile` `:167-177`, `staysInternal` `:103-112`).
   Probe-verified `skipFile("x.BAK")` and `("x.TMP")` are
   false while `x.bak`/`x.tmp` are skipped, so an editor
   or app writing upper-case leftovers syncs them as
   settings (and a later deletion propagates). The test
   review noted this as unpinned; as a subject finding,
   the card side is FAT/exFAT where `X.BAK` and `x.bak`
   are the same file, so the two sides can disagree
   about whether a file is in the sync set at all.
   `staysInternal` has the same shape for `HDD` vs `hdd`
   (noted in the test review's plan gaps). Fix: fold case
   in `skipFile` (and decide `staysInternal` explicitly).

### Low

- **`keepLocalKeys` trusts `rfind("</map>")` and the
  app entry's shape** (`:222-243`): a `</map>` inside a
  string value is escaped by Android's writer, so this
  is PC-edit-only; and if the app entry is not alone on
  its line it is re-indented but its inner text is taken
  verbatim. Acceptable, but the failure is silent
  (entry dropped when no `</map>` — filed in the test
  review).
- **Unbounded nesting/memory in the JSON scan**
  (`jsonValueEnd` `:505-535`): probe-verified a
  200,000-bracket list is accepted; `open` grows to the
  nesting depth and `mergeById` copies every entry into
  a map and a set. `layouts.json` is small and the
  consumer caps settings-file size, so this is a
  robustness note, not a live risk.
- **`unpackedTogether` tie-break and `minCount == 0`**
  (`:639-653`): equal bursts resolve to the earliest
  minute (map order, strict `>`), and `minCount == 0`
  returns the densest burst rather than everything or
  nothing. Neither is documented; the only caller uses
  the default.
- **`linkFormFor` ignores `current` for any `groups`
  other than -1/0/1** (`:276-281`): unreachable through
  `cardGroupsFrom`, which only produces those three.

## Checked and cleared

- `decide`'s matrix, including delete-vs-edit and
  both-changed card-wins, matches the header contract;
  no state combination returns a deletion of a present
  file on the side that changed.
- `repoint` does not rewrite the current card's id, a
  non-volume hex run, or an `emulator_config` mention
  without a preceding volume id (sibling-prefix rewrite
  already filed in the test review).
- `cardVolume`/`storageForm`/`linkForm` round-trip both
  card forms and leave non-card paths untouched;
  `linkFormFor` never chooses the direct mount without
  both `cardDirect` and groups == 1 (or a current direct
  link while unpublished).
- `planSplit`/`planWhole` never plan a copy or swap when
  the link target is unreadable / the card is out
  (state-combination gaps already filed).
- Tip delta is exactly the `drastic` row removal; no
  other behaviour moved between base and tip.

## Refactors, in leverage order

1. Make `prefsEntry` continue past non-entry candidates
   — one-line change, removes a silent protection loss.
2. Split the shared decision core from the Android
   table/path forms, or move the file out of `[core]`.
3. `iniSections`: leading-whitespace headers and an
   explicit duplicate-section rule.
4. `treeUris`: fail closed on unexpected terminators;
   case-insensitive volume identity across
   `treeUris`/`cardVolume`/`sdGrantsFrom`.
5. Escape the base-file key; fold case in `skipFile`.

## Gaps

- No device run; whether ScummVM trims leading whitespace
  before section headers and how WatermelonDS/Gson
  handles duplicate-id layouts are from documented
  parser behaviour, not observed on device.
- Consumer reachability read from `NanoSdMove.cpp` at
  base; the executor's own findings are the
  `NanoSdMove` review's, not re-traced here.
- Probe program exercised the named behaviours only;
  no mutation pass over this file (the test suite's
  mutation gaps are the test review's).
