# Adversarial review: `installer/engine/crates/thimsy-installer/src/main.rs`

Queue base `373eaef6` (567 lines). At current `linux-next` tip
`3f3bc53d` the file differs by +2/−2 (a Preseed help-comment rewording);
all findings stand at tip. Review only; no fixes.

Evidence: full read of the file at base, `cli.rs`/`events.rs`/`tools.rs`
seams it calls, `pack.rs`/`bundle.rs` behind the `dev` commands, the
protocol contract in `installer/docs/engine-protocol.md`, the binary's
integration tests (`crates/thimsy-installer/tests/cli.rs`, 10 tests), and
the maintainer scripts that consume `dev` output
(`installer/tools/make-thimsy-build.sh`, `installer/README.md`). Built
from a base extract (`installer/engine` + `installer/catalog`) and
probed: `cargo test -p thimsy-installer` **10/10 passed**; the probes
below ran against that binary.

Deduped against PR #160: the `cli.rs` review's findings (bl31 third
failure channel, clean preview/selection mismatch including the
`--path` "only these items" help, storage `ok:true`, `detect --watch`,
panic breaking the protocol, drivers error re-running `setup`, bare
`mode`/`profile` strings in the library API) are cited where this file
feeds them, not re-raised. The `tools.rs` review's parent-gone and
process-tree findings and the PR #212 unlock-consent finding likewise.
What follows is the binary boundary itself: argument validation, the
`dev` path that bypasses `cli::run`, and output/exit semantics.

Verdict: the app-facing shape is right — a thin clap layer over
`cli::Command`, `--mode` required with no default, sdcard
`--confirm-size` required, global `--json`/`--lang`/`--catalog`,
`out()` treating a closed pipe as parent-gone instead of panicking,
`watch_parent` armed before dispatch, GUI subsystem with console
attach on Windows. The weaknesses are at the edges the app never
touches: `dev` commands validate after writing, numeric and identity
arguments are passed through unvalidated, and the `dev` path speaks
none of the protocol the global flags promise.

## Medium-high

1. **`dev bundle --part-size 0` never terminates and creates part
   files without bound.** `--max-asset`/`--part-size` are bare `u64`
   (`:240-243`) passed straight to `bundle::make`, whose split loop
   takes `len = left.min(part)`; with `part = 0` it copies 0 bytes,
   writes `out.001`, `out.002`, … forever. Probe-verified:
   `dev bundle --out x.tar --max-asset 0 --part-size 0 <file>` created
   **60,700 part files in ~30 s** before being killed. The same
   boundary accepts the rest of the bundle contract violations, all
   probe-verified exit 0: no files at all (a 1024-byte empty tar with
   a printed sha256), duplicate base names (two `pack.json` members;
   `bundle-list` shows one, the index is last-wins), `--out` naming
   one of the input files (the input is truncated by `File::create`
   before it is opened, and bundled as a 0-byte member — the original
   is destroyed and success is reported), and no `pack.json`
   presence or first position despite the help text ("from FILES,
   pack.json first"). A maintainer script that computes a part size
   (or a typo'd `0`) fills the disk/inode table instead of failing;
   the empty/duplicate/self cases produce a package-shaped artifact
   whose printed sha256 a release script will happily record.
   Validate at the boundary: `part_size >= 1` (and a sane floor, and
   `part_size <= max_asset` when both are given), non-empty files,
   unique base names, `out` not among the inputs (canonicalised),
   `pack.json` first if that is the contract.

2. **`dev pack` refuses the wrong official firmware only after
   writing the complete package.** `pack::make` creates `out`,
   writes the system image, every delta and `pack.json`, and only
   then does this file compare `r.source_sha256` against the catalog
   and `bail!` (`:472-482`). The README says "`dev pack` refuses
   official firmware other than the catalog's for the device" — but
   the refused package is left on disk complete with a manifest that
   names the device/profile/release, indistinguishable from an
   accepted one except by the exit code of a run that already
   finished. `make` also never cleans `out` (`create_dir_all`, then
   writes), so artifacts from a previous pack in the same directory
   survive beside the new manifest; the README's manual flow bundles
   `rgcube-*.bsdiff` by glob, which would sweep the stale deltas in.
   The sha check needs no pack output — hash the source (or compare
   before `make`) and refuse before anything is written, and either
   require an empty/nonexistent `out` or clear it. Related identity
   gaps at the same boundary: `--profile` is checked only to exist
   in the catalog, not to be a profile the device has a package for,
   so a manifest can be labelled with a profile the device never
   publishes; `--release`, `--system-name` and `--short` are
   unvalidated strings, and the last two are interpolated into
   `out.join(format!("{system_name}.img.zst"))` /
   `"{short}-…-delta.bsdiff"` paths in `pack::make`, so a value
   containing `/` or `..` writes outside `out` (maintainer-supplied,
   but the values arrive from script variables in
   `make-thimsy-build.sh`).

3. **The `dev` path accepts the global protocol flags and then
   speaks none of the protocol.** `--json` is global, so
   `--json dev …` parses — but success output is plain text or
   pretty-printed multi-line JSON via `println!` (`check-catalog`,
   `pac-list`, `lp-list`, `bundle-list`, `source` prints a bare
   path, `pack`/`bundle` print pretty JSON), while `Reporter`
   progress/error events honour `--json` on the same stdout.
   Probe-verified: `--json dev bundle` emits a one-line progress
   event followed by a multi-line JSON object; `--json dev
   check-catalog` emits `catalog … ok: …` as plain text; errors
   emit a JSON `error` event with no final `result` and exit 1.
   `dev` also bypasses `cli::run` entirely, so it gets no run log
   and no panic capture — and `println!` panics on a closed pipe:
   probe-verified `dev check-catalog | head -c0` exits **101** with
   a broken-pipe panic, where the app path's `out()` deliberately
   records parent-gone and the protocol defines only exit 0/1/2.
   This matters beyond tidiness because scripts parse this output:
   `make-thimsy-build.sh` redirects `dev bundle` stdout to
   `bundle.json` for `apply_pack.py`, so the stdout contract is
   load-bearing and currently differs per subcommand and per flag.
   Either reject `--json` for `dev` (clap conflict) and document the
   text contract, or route dev output through the same
   `out()`/result shape; in both cases replace `println!` with the
   broken-pipe-safe writer.

## Medium

4. **Every `dev` command loads the catalog, language and host —
   including the ones that use none of them.** `dev_command` starts
   with `cli::setup(g)?` and discards the host (`let (cat, _)`,
   `:448`). `pac-list`, `lp-list`, `bundle` and `bundle-list` never
   touch `cat`, yet probe-verified `--lang xx dev bundle-list` and
   `--catalog /nonexistent dev bundle-list` both fail before listing
   anything, and a bogus `--host` fails them too. A maintainer with
   a broken catalog checkout cannot list a PAC to debug it. The
   converse also misleads: `dev check-catalog` ("Validate a catalog
   directory") takes no directory argument — it validates whatever
   `--catalog` or the bundled catalog `setup` loaded, so running it
   bare validates the embedded copy, not the directory the maintainer
   is editing. Load setup lazily per subcommand (only `pack`,
   `source`, `check-catalog`, `i18n-strings` need the catalog; none
   needs the host), and give `check-catalog` an explicit path or
   rename the help.

5. **The hidden `--host` test flag ships in the release binary and
   drives real decisions.** `--host` is `hide = true` but always
   compiled (`:27-29`), unlike the `test-hooks` feature whose
   Cargo.toml comment says "never in release artifacts". The
   pretended host is not cosmetic: it feeds catalog host support,
   `resolve::require_host` in flash, driver install/status, and
   flash's Windows wait parsing. Probe-verified on Linux:
   `--json --host macos drivers --device anbernic-rg-cube --install`
   exits 0 with "No driver needed on this computer", silently
   skipping the Linux udev-rule install the real host needed;
   `--host windows` makes a Windows-only device pass the host gate
   on Linux/macOS. The app never passes it, so this is a
   support-script/footgun surface rather than an app bug — but a
   flag whose only purpose is testing, in a binary whose other test
   hooks are feature-gated out of releases, should be gated the same
   way (or restricted to read-only commands).

6. **The `Cmd` → `cli::Command` mapping is hand-mirrored and
   essentially untested at this layer.** Two enums with the same
   variants and fields (`:34-207` vs `cli.rs:22-124`) are copied
   field by field in `main` (`:333-443`). The compiler checks
   variant exhaustiveness but not same-type field identity: swapping
   `storage --roms`/`--bios`, `clean --downloads`/`--image`,
   `preseed --device`/`--profile`, or `sdcard-write --image`/`--drive`
   all compile. The binary's integration tests cover catalog,
   resolve, build, space, clean (dry-run), flash mode and language —
   prepare, unlock, drivers, bl31, preseed, storage, sdcard-write
   and every `dev` command have no binary-level test, and `main.rs`
   itself has 0 unit tests, so a transposed pair in an uncovered
   command ships green. Deriving clap on `cli::Command` directly
   (or a `From` conversion generated from one definition) removes
   the mirror; short of that, one dispatch test per command with
   distinguishable field values pins the mapping.

7. **`dev i18n-strings` overwrites its output non-atomically and
   unconfined.** `std::fs::write(&path, body)` (`:531`) truncates
   the existing `en.yaml` first; a crash or full disk mid-write
   leaves a partial source-strings file (which then fails the i18n
   unit test with a confusing diff). The engine already has
   `util::write_atomic` for exactly this. `--out` is also accepted
   anywhere — including over a catalog file or a source file — with
   no confirmation; the intended target is a checked-in file, so
   the blast radius is a dirty tree, but atomic write plus refusing
   an `--out` inside `--src` costs little.

## Medium-low / low

- **Help text misattributes the flash description.** The doc
  comments for both Prepare and Flash sit above `Prepare`
  (`:105-121`), so `--help` lists `prepare` as "Install a finished
  build on the device. Get a finished build ready…" and `flash`
  with no description at all (probe-verified). Flash is the
  destructive command; its one-line summary is the one a terminal
  user reads first.
- **`parse_kv` accepts empty keys, empty values and duplicates.**
  `--set =v` reaches resolve and fails there with "setting  can't
  be changed"; `--set nano.theme=` is accepted and reported as a
  user setting with value `""`; duplicate `--set nano.theme=a
  --set nano.theme=b` silently keeps the last (all probe-verified).
  The app never sends these, but the CLI is also a direct-use
  surface: reject empty key/value and duplicate keys in `parse_kv`
  or at the `set` argument.
- **Untrusted names are printed to the terminal raw.**
  `bundle-list` member names, `pac-list` entry id/file and
  alias/version, and `lp-list` partition names come from
  firmware/archive bytes and go through `println!` unescaped;
  probe-verified a tar member named with ESC sequences and a
  newline prints them verbatim, forging extra listing lines. These
  are maintainer tools run on downloaded firmware — escape control
  characters (the engine's `display()` quoting for tool commands is
  the existing pattern, itself filed in the `tools.rs` review).
- **Success is reported even when the result could not be
  delivered.** `out()` records parent-gone on write failure but
  `main` still exits with `cli::run`'s code: probe-verified
  `--json catalog | head -c0` exits 0. For the app that is the
  documented parent-gone path (only tool runs act on the flag, per
  the protocol), but for direct CLI use a result that went nowhere
  should not exit 0. The `--lang` help list is also a hand copy of
  `i18n::LANGUAGES` (`:24` vs `i18n.rs:10-13`) and will drift
  silently when a language is added.
- **`confirm_*` identity arguments are optional at this layer.**
  `--confirm-root-id` (storage) and `--confirm-serial` /
  `--expect-sha256` (sdcard-write) may be omitted entirely, in
  which case the preview-to-write identity binding the app flow
  relies on simply does not happen for a direct CLI run. That is
  arguably the direct-use contract (the size confirmation is still
  required), but nothing in the help says omitting them disables a
  check; the empty-string-means-none convention is documented only
  in the argument help, not enforced as distinct from a real empty
  serial/root id downstream.

## Checked / cleared

- `--mode` for prepare/flash is a clap value parser over
  `full`/`update` and required — no default erase choice; missing
  or invalid mode exits 2 with usage on stderr and no JSON, per
  protocol (pinned by `flash_mode_is_required`).
- Global flags work after the subcommand (`catalog --json`
  probe-verified) and repeated `--json` is a clap error, not a
  silent toggle.
- `out()` flushes per line and converts broken pipe to
  parent-gone rather than panicking (contrast finding 3's `dev`
  `println!` path).
- `watch_parent` is armed after parse but before any command runs;
  its Windows no-op matches the protocol's documented
  Linux/macOS-only parent-death detection (the `tools.rs` review
  covers the semantics).
- Version/help come from clap derive; `--host` is hidden from help
  (its presence in release is finding 5, its visibility is fine).

## Refactors, in leverage order

1. Validate `dev` inputs at the clap boundary (ranges for
   `--part-size`/`--max-asset`, non-empty/unique bundle files,
   `out` ∉ inputs, plain-name `--system-name`/`--short`) and move
   the `dev pack` source-sha refusal before `pack::make` writes
   anything, with an empty-or-cleared `out`.
2. Give `dev` one output contract: either `--json` conflicts with
   `dev`, or dev results go through `out()` with a final `result`;
   replace all `println!` with the broken-pipe-safe writer and
   route dev through the run-log/panic handling or document why not.
3. Load catalog/language/host lazily per dev subcommand; gate
   `--host` behind `test-hooks` like the other test surface.
4. Collapse the `Cmd`/`cli::Command` mirror (clap derive on the
   library enum) or add one dispatch test per command.

## Gaps

Built and probed on Linux only: the Windows GUI-subsystem/
`AttachConsole` path, `.exe` naming and Windows driver branches were
read, not run. `dev pack` refusal-after-write is by construction from
`pack::make` + the bail order, not probe-verified with real PACs (no
official/reference pair in the extract). The part-size-0 probe ran
against the debug build; the loop shape is profile-independent.
Whether any release script passes `--json` or `--host` was checked
in-tree (`make-thimsy-build.sh`, `verify-drafts.sh`, `e2e.sh`) only.
Extract under `~/workspace/projects/installer-main-review/` cleaned up
after posting.
