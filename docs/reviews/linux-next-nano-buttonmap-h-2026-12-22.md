# Adversarial review: `nano/NanoButtonMap.h` (632 lines)

Queue base `373eaef6`. At linux-next tip `14b93135` the file is 711
lines (+114/−35: `parseHex`/`parseDeviceId` inlined, NanoSlots include,
padmerge56 slot identity, DraStic wording removed); none of the
findings below is addressed there — the defaults, sentinels and inline
helpers are unchanged in shape. Review only; no fixes.

Deduped against the `NanoButtonMap.cpp` review (Linux virtual-pad
seam, vid:pid identity, loader partial-success, package-namespace
context, dead `GamepadState::name`/`hideSource`, `uiStrings()` registry)
and the Readers/Art reviews; below is only what the header itself —
its defaults, sentinels, inline code and API contracts — adds.

## Verdict

As a declaration surface it is unusually well documented: nearly every
field says what fills it, what empty means, and which platform seam
owns it, and it pulls in no platform header. The weaknesses are that
the defaults quietly assert Android/gammapad facts, empty-string and
zero sentinels mean three different things depending on the field, and
the few inline helpers are less careful than the `.cpp` beside them.
It is also five modules' public surface in one header, included by
menu, seam and label headers, so any field change rebuilds most of
Nano.

## Findings

### Medium

1. **Default-constructed state asserts platform facts.** A bare
   `GamepadState` claims `merge`/`hideSource` on and an Xbox
   `045e:0b13` identity (`:112-114`) even with `running=false`;
   `ContextInputs` defaults `browserTabs=true` (`:343`, a capability
   asserted, not asked) and menu/function context; `ReaderPaths`
   defaults every path to Android's places (`:472-513`), so a platform
   that forgets a field silently reads Android paths rather than
   failing. This is the header-side mechanism behind the `.cpp`
   review's Linux-seam finding: "unset" and "Android" are the same
   value, so no caller can be checked for having filled the seam in.

2. **Empty/zero sentinels are overloaded past expressiveness.** `""`
   means "Android default" for most `ReaderPaths` fields, "none" for
   `portsSystem`/`flycastSystemMappings`/`raCoreCommitDir`, "any" for
   `CoreMap::Variant::option`, "keep the core's" for `Variant::drawing`,
   "same as action" for `BrowserRow::cursorAction`, "= systemId" for
   `Context::keySystem`, and "no user label" for `Row::labelUser` —
   so a platform cannot say "explicitly none, do not fall back", a
   variant cannot match an empty option value, and a user cannot clear
   a per-game label back to blank (`Row::label()`, `:395`: empty user
   label falls through to the shipped default; probe-verified).
   `ReaderPaths::padDev` has the same shape: unset and a real `0:0`
   device are indistinguishable, as are `players=0` "unknown" and
   zero players (`:534`).

3. **`Row::unbound()` ignores `keys`.** `phys.empty() && offPad.empty()`
   (`:395`) calls a chord-only row ("Select + L1" in `keys`, no single
   phys) unbound — probe-verified. The two callers disagree about
   compensating: `NanoButtonMapArt.cpp:137` adds `&& row.keys.empty()`
   before dimming, but `NanoButtonMap.cpp:1175` uses bare `unbound()`
   to gate `keysFormat`, so a chord-only row silently skips its format
   line. The predicate's name promises the row-level fact; one caller
   already had to patch around it.

4. **`PadModel::has()` indexes unchecked, and `kCount` is a legitimate
   value in this API.** `present[(int)p]` (`:183`) has no bounds check,
   while `labelOf` in the `.cpp` guards `(int)p >= kPhysCount`.
   `Phys::kCount` is the documented "none" return of `settingButton`
   and the default `PadSpec::Axis` half, so `has(settingButton(...))`
   is a natural composition that reads one past the array (intra-object
   today, so ASan-quiet; a cast/stale enum reads further). The header
   gives no precondition.

5. **`Input` equality is not normalized.** The factories leave the
   irrelevant fields at defaults, but the struct is public and equality
   compares all four fields (`:76-78`): a hand-built `Input::key(96)`
   with `dir=1` does not equal the factory one (probe-verified), and
   `physFor` matches by exact equality, so such a bind reads as
   unbound. Nothing rejects `axis(code, 0)`, negative codes, or
   `kOther` with a code set; `Kind` is a plain enum, implicitly
   convertible to int, unlike the `enum class`es around it.

### Medium-low

6. **Out-parameter contracts are unstated.** `parseDeviceId`,
   `padSpecFromJson`, `loadCatalog`, `parseContentHistory`,
   `physFromId` take raw out-pointers with no null precondition and no
   statement of whether `*out` is touched on failure (in fact it is
   left untouched, which callers may or may not rely on). No
   `[[nodiscard]]` on the bool parsers, so ignoring a failed
   `loadCatalog` and using the half-filled catalog compiles clean —
   compounding the `.cpp` review's partial-load finding.

7. **One header, five domains, wide blast radius.** Pad model,
   catalogue/art, context resolution, reader paths/env, settings
   migration and translation share one header, included (directly or
   via `NanoMenuUtils.h`/`NanoButtonLabels.h`/seam headers) by the
   menu, PS3 menu, platform seams and tests. `<map>`, `<functional>`
   and the `std::function` members of `ReaderPaths`/`ReaderEnv` are
   paid by every includer, and adding a reader path rebuilds the menu
   TUs. The seams the comments describe are not reflected in the
   include graph.

8. **Android is the core's native vocabulary.** The shared header
   lives in `namespace android::bmap`, exports `akey`/`aaxis` Android
   constant tables, an Android content-history path constant
   (`kContentHistoryPath`, `:616`), and Android-default reader paths;
   Linux is expressed as overrides of Android defaults throughout.
   Same root as the `.cpp` review's package-namespace finding, at the
   type level: a Linux-only concept has nowhere to go but another
   override field.

9. **Catalogue types carry no validity contract.** `Anchor::side` is a
   free string ("w"/"e"/"n"/"s" by comment), `vb`/`labelBounds`/
   `aspect` are bare floats (NaN/zero aspect unremarked),
   `Drawing::find` returns a pointer into `anchors` that any later
   catalogue mutation invalidates, and duplicate drawing/system/core
   ids in the `std::map`s resolve by assignment order in the loader
   with no header-level statement. `Phys` order is likewise load-
   bearing (parallel id/label tables, array indexing) with no
   `static_assert` tying `kPhysCount` to those tables; a mid-enum
   insertion shifts every table silently.

10. **`Translator` lifetime/null contract unstated.** It returns
    `const char*` (`:625`) with no statement of who owns it or whether
    null means "untranslated" (the `.cpp` treats null as no match);
    `uiStrings()` returns a reference to a static registry whose
    entries' lifetime is fine but whose completeness is, per the
    `.cpp` review, unchecked in the produced→listed direction.

## Checked and cleared

- No platform headers, no mutable globals, no inline I/O; the only
  inline logic is factories, equality, `has`, `label`, `unbound`,
  `prop_` — small enough to audit, findings 3–5 notwithstanding.
- Field documentation is genuinely good: provenance, empty-meaning
  and platform owner are stated for nearly every member, including
  the subtle ones (`raAutoconfigDir` precedence, `padKeys` numbering,
  `keySystem` vs `systemId`).
- `enum class` for `Phys`/`Trigger`/`Where`/`BrowserState`/`Source`;
  `kCount` sentinel is consistent; `Input` factories cover all kinds.
- Probe (base header, ASan/UBSan): chord-only `unbound()==true`,
  non-normalized `Input` inequality, cleared label falling back to
  default, `axis(code,0)` accepted — all as filed above.

## Refactors, leverage order

1. Make "unset" distinct from "Android": `std::optional` (or an
   explicit filled-by-platform flag) for `ReaderPaths` paths,
   `padDev`, `browserTabs`, and `GamepadState` identity — kills
   finding 1 and half of 2, and lets a test assert every platform
   filled its seam.
2. Fix the inline helpers: `unbound()` accounts for `keys`, `has()`
   bounds-checks (or asserts), `Input` normalizes in factories and
   equality ignores kind-irrelevant fields — findings 3–5.
3. Split the header along its documented seams (pad / catalogue /
   context / reader-env / settings) so menu TUs stop rebuilding on
   reader-path changes — finding 7.
4. State the out-param and `Translator` contracts; `[[nodiscard]]`
   on parsers — findings 6, 10.

Gaps: static review plus the small header probe above; no device run,
no full build; tip assessed by diff, not re-probed; dedupe by prior
report text.
