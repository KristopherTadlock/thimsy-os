# Adversarial review: `tools/nano-tree/tests/test_nano_stubs.py`

Reviewed at queue base `373eaef6` (728 lines, 25 tests). Current `linux-next`
tip `b7f38abd` differs only by the DraStic rename inside three fixtures
(`jni.h` → `binder/ProcessState.h` as the popped `NOT_STUBBED` key, and
`drasticParkEnabled` → `removedFeatureEnabled` in the stubgen expectations);
every finding below stands at tip. Review only; no fixes.

Evidence: full read at base and tip, the three committed baselines
(`stubs-budget.txt` 405, `bionic-identifiers.txt` 13 names, `block-paths.txt`
one file), `nanotree/ratchets.py`'s `lex`/`shared_sources`, and the CI wiring
(`tests/run.sh nano` discovers this suite; `host-tests.yml` runs that mode
after composing nano, so `HAVE` is true there). Deduped against the
include_census, nanotree importer/prefs and test_nano_tree reviews: the
census scanner's own blind spots (conditional/macro includes, basename
classification, `rewrite_sources` eating lines) are already filed there and
are only cited where this file builds a second check on top of them. The
subject was read as plain text via the GitHub connector after a local fetch
tripped an execution-risk notice, so no test or probe was executed; parser
claims below are from tracing the tokeniser by hand.

## Verdict

Medium-high. The intent is exactly right — a stub budget that only shrinks,
dead-stub and unstubbed-header checks, and two ratchets nobody else owns —
but every guard is only as strong as a hand-rolled declaration parser and
three name/file-shaped baselines, and all three identities are coarser than
the things they guard. Stub surface, Bionic usage and raw block paths can
all grow inside the existing identities without any test noticing, and the
one parser the budget depends on is pinned by a single fixture.

## Medium-high

### 1. The budget counts a set of qualified names, so growth inside a name is free

`stub_count()` (`:209`) is the size of the union of `declared_names()` over
all stub headers, and the test demands equality with the baseline. That
identity makes whole classes of growth invisible:

- Overloads count once by design, but so do signature, return-type,
  default-argument and member-type changes; a stub function can widen
  indefinitely under one name.
- The same qualified name declared in a second header, or moved between
  headers, is free (union), so duplication across the stub surface never
  shows.
- Enumerators are qualified by the enclosing scope only — the enum's own
  name is dropped (`:165`, scope kind `enum` with name `""`), and the
  fixture enshrines it (`android::ui::R0`, not `Rotation::R0`). Two enums
  with the same enumerator names count once; moving an enumerator between
  enums is free.
- A macro counts as one name whatever it expands to: a stub header can
  define a macro that generates declarations in every includer for +1.
- Only `.h` files under `compat/stubs/include` are inventoried
  (`stub_headers`, `:59`). A `.hpp`/`.hh`/`.inc` header, a header in a
  symlinked directory (`os.walk` does not follow those), or declarations
  added to a stub `.cpp` are outside the budget entirely — and outside
  `test_every_stub_header_is_used` and the include-only check too, which
  share `stub_headers()`.

### 2. `declared_names` has silent blind spots, pinned by one fixture

The parser (`:67`) is the sole counter for the budget, and
`DeclaredNames` (`:322`) tests it against exactly one hand-written header.
Shapes it drops or mis-scopes, by tracing the tokeniser:

- `inline namespace v1 { ... }` — the head is not `namespace`-first, has no
  `class`/`enum`/`(`, so the whole block is consumed as an initializer
  statement (`:185`); every declaration inside is invisible.
- `struct alignas(16) Foo { ... };` — the head contains `(`, so the class
  branch is skipped and the body is treated as a function body; `alignas`
  is counted as a function and all members vanish. Same for a class head
  with any parenthesised attribute.
- `class [[deprecated]] Foo { ... }` — the token after `class` is `[`, so
  the class is unnamed and its members qualify without `Foo`, colliding
  with any other unnamed scope's members.
- `namespace a::b { ... }` records only `a`; nested-namespace identity is
  lost, so `a::b::X` and `a::X` are the same budget name.
- Multiple declarators: `int a, b;` counts only `b` (the last identifier,
  `:141`); `int a = 1, b = 2;` counts only `a`. Function-pointer members
  (`void (*cb)(int);`) count nothing — the name before the first `(` is the
  return type, a keyword. `friend` declarations and `using ns::Name;`
  re-exports return no name at all (`:117`, `:122`).
- Template specialisations share the primary template's scope name, so a
  specialisation's members collide with the primary's.

None of these shapes is in the fixture, so a parser regression — or a stub
header adopting one of these shapes — moves the count silently, and the
budget test then demands the baseline be *lowered* to match, blessing the
loss as shrinkage.

### 3. The Bionic and block ratchets record identity, not use

- `bionic-identifiers.txt` is a set of names. A new shared file using an
  existing identifier (say `gettid`) is free; only a brand-new name trips
  the test, even though the failure message prints files as if files were
  tracked (`:677`). The pattern (`:243`) is a curated list, so a Bionic
  identifier nobody added to it — the next `__android_*` or property API —
  is invisible until someone remembers to extend the regex. Identifiers
  formed by token pasting, or named only inside a string (stringification),
  are blanked by `lex` before matching.
- `test_bionic_identifiers_have_shims` checks that each name occurs as a
  word *anywhere* in the concatenated shim text (`:686`, `_shim_text`
  `:298` walks every file under `compat/include`, any extension, comments
  included). A mention in a comment, a declaration with no definition, or
  an unrelated macro of the same name satisfies it; nothing checks the
  shim actually provides the identifier on Linux/host.
- `block-paths.txt` is a file list: a second, third, tenth raw block path
  inside the one listed file (`NanoScreenCal.cpp`) is free. Detection is
  string literals matching `/dev/block` or `mmcblk` (`:259`, `:289`), so a
  path built by concatenation (`"/dev/" "block/..."`, `std::string`
  appends), an escaped literal (`"/dev\x2fblock"`), a char array, or a
  macro defined in an excluded `compat/` header never registers.
  `test/` files are excluded from the block check by prefix, so the
  exclusion is exactly as wide as whatever lives under `nano/test/`.
- Both ratchets scan `shared_sources` minus `compat/` (`:276`), inheriting
  that definition's exclusions (fork-only globs, `platform/`) — a shared
  header that lands in a fork-only glob leaves both ratchets at once.

### 4. The update commands bless whatever is in the tree, and one bypasses the budget rule

`--update-bionic` and `--update-block` rewrite their baselines from the
current tree unconditionally (`:712`, `:716`): run after an accidental
change and the ratchet ratifies it, with the diff of a generated file as
the only review surface. `--update-budget` refuses to raise, but the
undocumented `--init-budget` (`:708`) writes the current count whatever it
is, and `--update-budget` with the budget file missing does the same
(`old is None`). The "only ever lowers" property in the module docstring
is a convention around a flag that is one typo away. `read_budget`
(`:213`) takes the first all-digit line in the file, so a stray number in
the header comment would silently become the budget. `write_list` writes
in place, non-atomically.

## Medium

### 5. Skips can turn the whole layer-2 guard off quietly

`Stubs` and `SplitTest` are `skipUnless(HAVE)` where `HAVE` is "stubs
include dir exists *and* `nano/Android.bp` exists" (`:36`). Renaming or
deleting either turns off the budget, dead-stub, unstubbed-header, split
and hand-decision tests while the suite stays green; there is no count
floor or "skipped means failure in CI" guard. CI composes nano first, so
this is latent there, but any sparse/partial checkout gets a green run
that checked almost nothing. `test_gbm_backend_defines_them_as_declared`
similarly skips if `DrmBuffersGbm.cpp` is absent (`:444`) — the very file
whose definitions are the contract — while the companion test still
asserts the stubs do not define them, so deleting the backend passes both.

### 6. The hand-off checks are regexes over raw or partly-lexed text

- `test_backend_functions_declared_not_defined` matches definitions as
  `name(...) {` over `.h`/`.cpp`/`.c` only (`:426`): a definition with an
  attribute or `noexcept` between `)` and `{`, in a `.cc`/`.cxx`/`.S`
  file, or generated, is missed. The declaration side reads the header
  *unlexed*, so a commented-out declaration satisfies it.
- `test_gbm_backend_defines_them_as_declared` compares parameter lists by
  splitting on commas and stripping the last identifier (`:455`): a
  function-pointer or template parameter splits wrongly, and an unnamed
  `unsigned int` parameter has `int` stripped as if it were the name —
  the same mangling on both sides can mask a real mismatch. The
  `AHARDWAREBUFFER_` declared set is regexed from raw text, so a name in
  a comment counts as declared (`:468`); the used set scans only
  `platform/linux` `.cpp`/`.h`, lexed, so `.c`/`.hpp` uses and
  stringified names are unseen.
- `test_defined_stubs_log_once` only looks at top-level `src/*.cpp`
  (`os.listdir`, `:505`) and only at names shaped `[A-Z]\w+_\w+`, so
  stub sources in a subdirectory and C++-style definitions (the binder
  surface) are unchecked; `NANOSTUB_ONCE()` anywhere in the body —
  including a dead branch — passes, and any `*_delete`/`*_close` is
  exempt by suffix.
- `test_rgb_follow_is_defined_once` and `test_stop_process_returns` pin
  exact source shapes (a one-line empty body; body exactly
  `NANOSTUB_ONCE();`). That is the intent, but it means a semantically
  identical reformat fails while a same-shaped wrong definition passes;
  neither checks the declaration side or the callers.
- `test_fork_only` samples four paths (`:519`). A new stub header or
  source that no fork-only glob covers passes, and would then be treated
  as shared code by the ratchets above and by the importer.

### 7. Split and stubgen tests lean on the current tree and one fixture dialect

- `test_unstubbed_header_must_be_decided` pops a hard-coded key from
  `NOT_STUBBED` and expects `Split` to raise (`:568`). It only works
  while some [core] file still reaches that header — tip already had to
  change the key from `jni.h` to `binder/ProcessState.h` — and it mutates
  the module-global table and reuses the class census, so its result
  depends on `Split` not caching on the census.
- `test_hand_decisions` pins the exact `[drm]` list and a sample of media
  files (`:552`); `test_every_firmware_file_has_a_reason` checks only
  that a reason string is non-empty. `test_rewrite_keeps_the_rest` uses
  one fake split shape (the census review already filed
  `rewrite_sources`' own holes).
- StubGen runs on two canned `nm` files in one dialect (ELF, Itanium
  demangled). `test_parse_nm` presents one shape: weak-undefined, common,
  absolute, versioned (`@@`), clone-suffixed (`.isra.0`) and mapping
  symbols are unpresented. `test_generate` asserts substrings and a
  `NANOSTUB_ONCE` count, not that the generated text compiles (the
  docstring defers that to `selftest.sh`, which this suite does not run).
  `test_scope_selects_without_from` asserts only non-empty and prefix, so
  a generator that emits one of many scoped symbols passes.
  `test_symbol` enshrines that `operator==` raises `GenError` — the
  generator cannot stub operator symbols, and the test pins the limitation
  rather than the behaviour a dropped file with operators would need.
  `test_dropped_definitions` is an exact list over a hand-maintained
  fixture, so it detects fixture edits, not parser regressions on shapes
  the fixture lacks.

### 8. Smaller items

- `_read` decodes with `errors="replace"` (`:54`): invalid UTF-8 in a
  stub header or shared file is silently mangled before every check.
- `test_every_stub_header_is_used` resolves stub-to-stub includes by
  literal path existence (`:404`), so a relative (`../`), macro or
  `include_next` include does not mark its target used (the census
  scanner's macro-include blindness is already filed; this is the second
  consumer). A header included only under a false `#if` still counts used.
- `test_stub_headers_include_only_stubs_shims_and_the_system` passes an
  empty sibling set to `classify_outside` (`:419`), so its verdicts are
  the census table's, with the holes already filed there.
- Any first argument starting with `--` is treated as an update command
  (`:724`), so `unittest` flags like `--verbose` print the docstring and
  exit 2 instead of running tests.
- `inventory()` is recomputed by `stub_count()` and again on the failure
  path; harmless, but the budget test re-reads every stub header twice.

## Cleared

- The budget test demands exact equality, so shrinkage without lowering
  the baseline fails — the ratchet cannot silently gain headroom.
- `test_core_reaches_no_unstubbed_android_header` covers `android`,
  `sibling`, `missing` and `unknown` needs for both [core] and [drm], so
  an unclassified header cannot slip through as merely unknown (subject
  to the census scanner holes already filed).
- The Bionic baseline test fails on names that *disappear* as well as
  appear, so the list cannot go stale in the permissive direction.
- `test_sources_txt_is_the_census_split` compares the whole file, not a
  sample, and `test_hand_decisions`' `[dropped-linux] ⊆ [firmware]`
  assertion is a real invariant, not a snapshot.
- StubGen's error paths (no declaration, ambiguous declaration) are
  presented at all, and `test_generate` checks that a symbol defined by
  the other object is *not* generated.

## Refactors, in leverage order

1. Give the budget a real identity: count (header, qualified name, kind,
   signature-ish) tuples, include `.hpp`/`.inc` and symlinked dirs, and
   pin `declared_names` with a fixture per shape in finding 2 — or count
   with the compiler (`-fdump` / AST) and delete the parser.
2. Make the ratchets record use, not identity: Bionic as (identifier,
   file) pairs with a shim check that looks for a definition, block paths
   as (file, literal) pairs, and derive the Bionic pattern from the shim
   headers instead of curating it by hand.
3. Remove or gate `--init-budget`, and make `--update-*` print a diff and
   refuse when the change grows a baseline without an explicit flag.
4. Fail, don't skip, when `HAVE` is false in a composed tree (assert the
   stub tree exists once nano is present), and drop the GBM skip.
5. Walk stub sources recursively with the same extension set everywhere,
   and check `is_fork_only` for every stub file, not four samples.

## Gaps

Static review only: the subject and its fixtures were read as plain text
and not executed (local fetch tripped an execution-risk notice), so parser
claims are hand-traced, no mutation run was done, and current pass/fail
state of the suite at base or tip was not verified. `include_census.Split`
caching behaviour and `gen.py` internals were read only through this
file's use of them; `selftest.sh` coverage was not checked.
