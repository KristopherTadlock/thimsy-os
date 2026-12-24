# Adversarial review: `nano/NanoLaunch.cpp`

Queue base `373eaef6` (629 lines). At current `linux-next`
tip `14b93135d` the file gains only `resumableCore` (+5
lines, after `isValidRepoName`); none of the findings below
is fixed, so they stand at tip. Review only — no fixes, no
merges.

Deduped against the `NanoLaunch_test.cpp` review, which
already filed the empty `{file.uri}`/`{file.path}` tokens,
unknown placeholders passing through literally, unvalidated
`joinAmArgs` flags, the package/component/repo grammar
samples (`..`, `.a`, digit-led, `-x`), one-sided respelling
boundaries, `safTree` fallback shapes (`../evil`, empty
path), and the v2-recents malformed-line policy (extra/short
fields, unknown escapes, CRLF header); and against the
comprehensive/laptop-pass reviews (the same-uid trust
boundary stored launch templates inherit). Items below are
new subject-level findings in this file.

Evidence: full read of the subject, `NanoLaunch.h`,
`platform/seams/StorageNames.h`, and `nano/build/sources.txt`
placement, all at base, plus the tip diff. Static review
only: an execution-risk notice on the local checkout limited
this pass to plain-text reading via the GitHub connector;
nothing was built or run, and no device, SAF provider, `am`
parser, or MAME4droid splitter was observed. Behavioural
claims are by construction from the named code paths.

## Architecture verdict

The pure-helper shape is right and the security posture is
unusually deliberate: substitution happens inside already
split tokens so a value can never add tokens, quoted
(MAME4droid) spans get their own well-formedness and
value rules, shell output quotes everything but plain
option words, the launch-ID reader is `O_NOFOLLOW` +
`O_NONBLOCK` + regular-file-only + capped, and recents
escaping is symmetric. The storage-names seam is real —
respelling reads its prefixes from `nanoseam::storage`.

The weaknesses are that the seam stops at the names: the
file is `[core]` (`sources.txt:147`, linked into Linux)
but most of its semantics are Android's — the SAF
authority and tree/document URI grammar, `am` argument
dialects (tabbed intent file, `-es`→`--es`), package/
component validation, the Flycast plain-app table, the
YabaSanshiro template migration. Linux carries all of it
dead, and a Linux launch dialect has nowhere to go but
another file beside this one. Inside the helpers, the
recurring gap is success-without-a-subject: several
builders return true/empty for inputs that name nothing,
and `safTree` fabricates a `primary:` tree for paths that
are on no volume it recognises instead of refusing.

## Findings (new / materially extended only)

### Medium

1. **Android launch semantics live in `[core]`; only the
   storage names are seamed** (`safTree`/`safContentUri`
   `:107-171`, `joinAmArgs` `:433-451`,
   `isValidPackageName`/`isValidComponent` `:453-474`,
   `kPlainApps`/`plainApp*` `:476-505`,
   `migrateYaba2Intent` `:507-527`, `sources.txt:147`).
   The genuinely shared helpers (quoting, percent-encoding,
   token safety, launch IDs, recents) are interleaved with
   the `com.android.externalstorage.documents` authority,
   `am start` flag spelling, Android package grammar, a
   per-app Android component table, and a stored-template
   migration for one Android app — all compiled into the
   Linux build, where none of it can run. This is the
   NanoEmuSync shape again: a platform catalogue and
   dialect inside the shared core, with the seam
   (`StorageNames`) covering only the prefixes. It also
   means the Linux launcher cannot reuse the template
   engine without inheriting `am` token rules. Fix: split
   the file — generic text/URI/recents helpers stay core;
   SAF/`am`/package/plain-app/migration move behind the
   firmware seam, with the template engine taking its
   dialect (quoted-span rules, option spelling) from the
   platform.

2. **`safTree` fabricates a tree for paths it does not
   recognise, and accepts volume names its sibling
   rejects** (`:107-164`, vs `volumePrefixLength`
   `:173-188`). A path on no known prefix falls through to
   a `primary:` tree built from its own leading dirs (or
   `ROMs/<fallback>`), so a ROM on an unrecognised mount
   silently launches against a same-named folder on
   internal storage — the wrong game, or a provider
   refusal that reads as a missing file — rather than
   failing the launch. The external arm likewise takes the
   first segment as the volume id unchecked: it does not
   apply the `notVolumes` exclusion `volumePrefixLength`
   has, so `/storage/self/primary/ROMs/x.zip` (a spelling
   `internalWithSelf` exists precisely because readers meet
   it) becomes tree `self%3Aprimary%2FROMs`, and
   `/storage/emulated/ROMs/x.zip` becomes
   `emulated%3AROMs` — both invalid provider trees built
   with full confidence. A bare volume root
   (`/storage/<UUID>`, no file) misses the external arm's
   slash test and also degrades to a `primary:` tree.
   `.`/`..` segments in the directory and file name are
   percent-encoded only for their other characters — dots
   are unreserved — so they enter the document id
   verbatim for the provider to normalise. Fix: return
   failure (or an empty tree the caller must check) for
   unrecognised prefixes and `notVolumes` ids, and reject
   `.`/`..` segments, instead of minting a plausible URI.

3. **`tokenSafe` permits whitespace its own splitter
   treats as separators** (`:231-235`, `isSpace` `:237-239`,
   checks at `:395-397` and `:441-442`). The contract
   rejects tab/CR/LF/NUL, but form feed and vertical tab
   pass — while `splitTemplate` in this same file splits
   templates on exactly those characters, and the
   downstream parsers this feeds (Java-side intent-file
   parsing, `am`) split on `\s`, which includes both. A
   file name or extra-arg value containing `\f`/`\v`
   therefore travels as one token here and can arrive as
   two there, the second free to start with `-`. Other
   control bytes (ESC, DEL) likewise pass into the intent
   file and any log that prints it. Fix: reject all C0
   controls except none — the launch values have no
   legitimate use for any of them — in `tokenSafe`, so
   the one predicate every join checks is the whole rule.

4. **Builders report success for launches that name
   nothing** (`buildLaunchIntent` `:348-399`,
   `joinAmArgs` `:433-451`). An empty or whitespace-only
   template with empty extra args returns true with zero
   tokens — the empty-`{file.content}` refusal exists
   precisely because "`-d` with nothing after it takes the
   next option", but a template that produces no component
   at all is a success the caller can only catch by
   re-checking emptiness itself. `joinAmArgs` is the same
   shape one level down: an `AmArg` with an empty flag
   joins to a leading separator plus its values (tabbed:
   a line starting with a tab; shell: a bare quoted value
   where `am` expects an option), and a flag that requires
   values (`-es`, `-n`, `-a`) with none emits the flag
   alone to consume whatever follows. The flag-validation
   half is already filed; the arity/emptiness half is the
   subject accepting a malformed argument list as built.
   Fix: `buildLaunchIntent` fails on zero tokens, and
   `joinAmArgs` fails on an empty flag (value arity stays
   the caller's, but an empty flag never is).

### Medium-low / low

- **The quoted-span dash check looks at the value, not
  the argument** (`:375-381`): a span template
  `'-{file.content}'` or `'-{file.path}'` passes every
  check (value non-empty, no quote, not dash-led) and
  produces the argument `-sky` / `-/sdcard/…`, read as an
  option by the app — the exact outcome the check's
  comment promises to prevent. The unquoted form has no
  dash rule at all: a standalone `{file.content}` token
  is safe only because `launchFileId` refuses dash-led
  IDs, a property of one producer, not of
  `buildLaunchIntent`'s contract. Check the assembled
  argument's first character for spans, and record which
  placeholders may stand alone unquoted.
- **`diskSpelling` picks an arbitrary case-variant and
  scans whole folders** (`listedName` `:192-205`,
  `diskSpelling` `:207-225`): when the exact name is
  absent and two entries differ only by ASCII case (a
  case-sensitive games partition, a FUSE view), the first
  in `readdir` order wins — nondeterministic across
  mounts, and possibly the folder without the game. Each
  segment also lists its entire parent folder with no
  cap, so a launch under a folder with tens of thousands
  of entries pays a full scan per segment on the launch
  path. A NUL in the path truncates the `opendir` prefix
  at the NUL while the returned spelling keeps the full
  string, so the listing can be of a different folder
  than the one spelled. Prefer an exact-then-unique
  rule (ambiguous case-variants keep the given spelling),
  and reject NUL up front.
- **`migrateYaba2Intent` rewrites only the first
  occurrence, unassociated with the component**
  (`:507-527`): a stored template carrying the old
  `-e …FileNameUri {file.path}` twice keeps the second,
  and the replacement is found by substring anywhere in
  the string once the component token is present — the
  same substring inside another extra's value would be
  rewritten instead of the real one. Stored templates are
  single-space normalised, which bounds this today; loop
  the replacement and anchor it to a token boundary.
- **Recents: NUL is not escaped, legacy truncation is
  accepted, size is unbounded** (`escAppend` `:541-551`,
  `parseRecents` `:592-627`): a field containing a NUL
  serialises raw, so any C-string reader of the file sees
  a truncated line while this parser round-trips it —
  writer and reader disagree about the same file. A
  legacy entry cut off mid-record (crash during the old
  writer's save) parses as a record with empty trailing
  fields instead of being dropped, and `max` caps record
  count but not bytes: one line can allocate without
  bound in `splitEscapedLine`. Escape or refuse NUL on
  write, require all seven legacy lines to be present,
  and cap line length.
- **`fileUri` does not enforce its absolute-path
  contract** (`:71-78`): a relative path becomes
  `file://etc/passwd` — host `etc`, path `/passwd` — a
  different URI than any caller means, and `.`/`..`
  segments pass through for the consumer to normalise
  against a base the caller did not choose. The header
  says "for an absolute path"; nothing checks it. Refuse
  or absolutise at the seam.
- **`readLaunchFileId` follows parent symlinks and opens
  whatever the path names** (`:258-274`): `O_NOFOLLOW`
  covers the final component only, so a symlinked folder
  on the card redirects the read to any regular file the
  process can open; the result is charset-capped to a
  launch ID, which bounds the leak to "the first line of
  that file, if it looks like an ID" — small, but the
  regular-file check happens after `open`, so a device
  node is opened (with `O_NONBLOCK`) before being
  refused. Acceptable today; worth a comment that the
  path is trusted to the folder level.
- **`plainAppActCommand` trusts resolver output shape**
  (`:500-505`): `tail -1` of `resolve-activity --brief`
  is taken as the component; the caller's `case */*`
  guard (per the header) is the only validation, so a
  resolver line with spaces or a trailing annotation
  becomes a quoted `-n` value that fails at `am` rather
  than here. The package argument itself is shell-quoted
  but never validated, so an empty package resolves
  against `''` and fails downstream. Validate `pkg` with
  `isValidPackageName` and let the empty case be empty
  here.
- **`replaceAll` expansion is unbounded** (`:39-47`):
  each occurrence grows the string by `to.size() -
  from.size()` with no cap; a caller replacing a short
  needle in untrusted text (a downloaded list, a file
  name) with a long value allocates proportionally to
  occurrences × value. No in-file caller; the export's
  contract does not mention a limit.

## Cleared

- Token substitution discipline: values are substituted
  inside pre-split tokens, placeholder text inside a value
  is not re-expanded, and the token-safety check is scoped
  to placeholders actually used.
- Quoted-token well-formedness (span placement, single
  spaces, closing-quote rules) and the value rules inside
  a span (non-empty, no quote, not dash-led) as far as
  they go; malformed templates clear the output tokens.
- `shellQuote` splicing and `joinShell`'s plain-option
  rule (`-`, `--`, `-5`, `-a=b` all quoted); `urlEncode`
  is exactly the RFC 3986 unreserved set, byte-wise.
- `internalRawPath` boundary handling (name itself or
  name + `/`, so `/sdcard2` and `emulated/01` do not
  respell) and `volumePrefixLength`'s `notVolumes`
  exclusion — the model `safTree` should match.
- Launch-ID charset/length/dash rules, BOM handling, and
  the reader's FIFO/directory/symlink refusals and 4 KB
  cap.
- Recents escape symmetry for backslash/tab/CR/LF,
  header-lookalike fields, and empty-`romPath` skipping
  in the v2 arm.

## Refactors, in leverage order

1. Split the file at the platform line: generic
   quoting/encoding/token/recents helpers stay `[core]`;
   SAF, `am` dialects, package/component, plain-app table
   and the Yaba migration move to the firmware seam, and
   the template engine takes its dialect from there.
2. Make `safTree` refuse instead of fabricate:
   unrecognised prefix, `notVolumes` id, bare volume
   root, and `.`/`..` segments are failures the caller
   sees, not a `primary:` guess.
3. Close `tokenSafe` over all C0 controls so the
   predicate matches every downstream splitter.
4. Fail empty builds: zero-token `buildLaunchIntent` and
   empty-flag `joinAmArgs` return false; check the
   assembled span argument, not just the value, for a
   leading dash.

## Gaps

- Static review only (execution-risk notice on the local
  checkout): nothing built or run; the NanoLaunch_test
  suite's 42/42 and its probe results are the prior
  review's evidence, not re-run here.
- No device run: SAF provider behaviour for `self`/
  `emulated` tree ids and `.`/`..` document ids, the
  intent-file parser's whitespace set, and MAME4droid's
  splitter are taken from the header comments and the
  prior review's copied oracle.
- Callers were read through the header contracts, not
  traced: whether any caller already rejects empty token
  lists, non-storage ROM paths, or `\f`/`\v` in values
  before calling is not established here — findings are
  stated against this file's own contracts.
- Tip `resumableCore` (+5) read in the diff only; its
  callers and the core-path confinement it assumes were
  not reviewed.
