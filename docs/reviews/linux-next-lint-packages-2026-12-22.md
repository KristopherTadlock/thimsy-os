# Adversarial review: `linux/tools/lint_packages.py`

Queue base `373eaef6` (568 lines). Current `linux-next` tip `3f3bc53d`
grows the file to 617 lines (+51/−2: a `package/libretro/build-files.tsv`
check for cores and a Buildroot-own-variables refusal); every finding
below stands at tip. Review only; no fixes, no merges.

Evidence: full read of the file; dedupe against the `test_packages.py`,
`assets_allowlist.py` and `linux/build.sh` reviews already on PR #160
(their findings are cited, not re-filed); a base extract run (85
packages, 56 pending — the extract was partial, so its 6 errors are
extract artefacts, not tree findings); and synthetic scratch-tree
probes importing the base module, each labelled probe-verified below.

## Architecture verdict

Shape is right: one stdlib-only checker that separates errors from
"pending" (work waiting on a download or a lock), reads recipes as
data rather than running make, ties core pins to
`mods/retroarch-cores.src.lock`, regenerates `assets.list` instead of
trusting it, and can delegate to Buildroot's own `check-package`.
The weaknesses are identity and dialect: several checks bind to a
self-declared name or a substring rather than to the thing Buildroot
will actually download, the make parser recognises one spelling per
construct, and whole classes of "nothing there" pass as clean.

## Findings (new / materially extended only)

### Medium-high

1. **A core's download is not bound to its pin.** `site_repository`
   (:233) parses only owner/repo out of `$(call github,owner,repo,…)`;
   the macro's third argument — the ref Buildroot actually fetches —
   is never compared with `_VERSION` or the lock. Probe-verified:
   `_VERSION` and the lock at commit `a…a`, `_SITE = $(call
   github,libretro,foo,b…b)` lints clean, and the `.hash` line the
   checker demands names the `a…a` tarball, not the downloaded one.
   The committed recipes all write `$(<PKG>_VERSION)` there, so this
   is a hole in the gate, not a current wrong pin — but the gate is
   the only thing keeping the two in step. Identity is likewise
   self-declared: `core_name` (:244) trusts `<PKG>_CORE`, so any
   `libretro-*` recipe can claim to be `melondsds` and skip the lock
   entirely (probe-verified), or claim another core's lock line;
   duplicate core ids across packages are never checked.

2. **The make dialect is one spelling wide, and the bans are
   bypassable in ordinary make.** `Recipe` (:112) recognises plain
   `NAME op value`, `define`, and one exact `$(eval $(infra))` line.
   Everything else is invisible: probe-verified clean for
   `$(eval include ../evil/evil.mk)` (the BUILD-14 include ban only
   matches a raw `include` line), `$(eval OTHER_VERSION = 9)`,
   `OTHER_VERSION != echo hi`, `export OTHER_VERSION = 9`,
   `override FOO_VERSION = 9`, and an include inside a `define` body
   (bodies are skipped whole, so hook bodies can `$(eval …)` anything
   unchecked). The prefix rule, the include rule and the
   exactly-one-eval rule therefore hold only for recipes written in
   the dialect the parser already expects. (First-value-wins and
   flattened conditionals are already filed in the `test_packages`
   review; this is the constructs-never-seen half.)

3. **"Nothing there" passes.** `lint()` has no floor: a tree with
   only `package/libretro/libretro.mk` — zero packages — returns no
   errors (probe-verified), and a wrong `--repo` degrades core and
   asset checks to pending/notes and still exits 0. The menu check is
   one-directional and menu-blind: `srcs` is the union of both menus
   (:256), so a `gpl/package` recipe sourced from `package/Config.in`
   passes (probe-verified); a menu line sourcing a deleted package is
   never checked in reverse (probe-verified clean); and the same
   package name (hence the same `BR2_PACKAGE_` symbol) in both
   `package/` and `gpl/package/` passes (probe-verified). A renamed
   `package/` directory or a stale menu therefore fails at Kconfig
   time, not here. (Directories without `Config.in` being invisible
   is already filed in the `test_packages` review.)

4. **`--buildroot` can fail silently.** `check_package_tool` (:495)
   ignores the subprocess exit code entirely and keeps only output
   lines matching `:\d+:` or `: `; probe-verified: a `check-package`
   exiting 3 with no output, and one exiting 1 printing
   "something bad happened", both produce zero errors. It also passes
   only top-level files of each package dir, so version-folder
   `.hash` files and `patches/*.patch` are never given to
   check-package. Combined with the already-filed finding that CI
   never sets `THIMSY_BUILDROOT`, the one bridge to Buildroot's own
   recipe semantics neither runs in CI nor reports its own failure
   when run by hand. No timeout on the subprocess either.

### Medium

5. **Hash-file exemption is by substring and method name, not by
   download.** `_SITE_METHOD = local` exempts a package from a
   `.hash` file whatever `_SITE` says — probe-verified clean with
   `local` plus an `https://` site and no hash file (the
   THIMSY_GIT_SHA version rule only fires for sites inside the tree).
   `is_buildsh_extra` (:338) is `"$(THIMSY_GIT_SHA)" in
   _EXTRA_DOWNLOADS`: any package mentioning the token anywhere in
   that value (probe-verified in a URL query string) is treated as a
   build.sh tarball package, loses its `.hash` requirement, and only
   needs an `extra-downloads.hash` whose lines are not tied to the
   downloads. `is_repo_tarball` is the same substring shape on
   `_SITE`. (Generic download validation — http sites, hash lines
   naming unrelated files, md5-only files — is already filed; this
   is the exemption logic itself.)

6. **`--sync-cores` crashes and rewrites blindly.** A core directory
   with `Config.in` but no `.mk` — a state `lint()` reports as an
   error — makes `sync_cores` raise `FileNotFoundError` (:525
   constructs `Recipe` unguarded; probe-verified). Its regex replaces
   every column-0 `<PREFIX>_VERSION = …` line including inside a
   `define` body (probe-verified), writes in place non-atomically
   (truncate-then-write, CRLF normalised tree-wide by the read), and
   never checks the recipe's repository against the lock line it
   takes the commit from, so it can pin a commit from a different
   repository than `_SITE` names and leave the error for the next
   lint. (Exact-spacing-only matching is already filed.)

7. **Malformed input crashes the whole lint instead of being
   reported.** Every file is `read_text(encoding="utf-8")` unguarded:
   one invalid-UTF-8 `.mk` raises `UnicodeDecodeError` and no package
   is reported at all (probe-verified); same shape for unreadable
   files and a `Config.in` that is a directory. `check_assets`
   (:462) imports `assets_allowlist` by inserting the tree's
   `linux/tools` into `sys.path` — an import failure there is
   uncaught (only `aa.build`'s errors are handled), and because the
   module is cached in `sys.modules`, a second `lint()` in the same
   process against a different tree silently reuses the first tree's
   allowlist code and constants (probe-verified: a stale
   `assets.list` in the second tree lints clean). That matters for
   the test suite, which imports this module and lints scratch trees
   in-process.

### Medium-low

8. **False positives in the same dialect.** `$(eval
   $(generic-package)) # done` and `$(eval  $(generic-package) )`
   are both "needs exactly one $(eval …) line" errors
   (probe-verified); an inline comment is kept in assignment values
   (`_VERSION = 1.0 # pinned` reads as the version, where make
   strips it), so canonical make spellings fail while the bypasses
   in finding 2 pass. `SOURCE_RE` likewise accepts only the exact
   `source "$BR2_EXTERNAL_THIMSY_PATH/…"` spelling.

9. **Partial-tree degradation is note-only.** If `ASSETS.md` or
   `nano/Android.bp` is missing, `check_assets` returns after a note
   — the keep-everything and replaced-original checks are skipped
   too, not just regeneration. If a repo-tarball folder
   (`libthimsy/`, `nano/`) is missing, licence-file existence is
   skipped silently. Both are the finding-3 shape at smaller scale:
   the summary still prints a package count and exit 0.

10. **Shared variables are open to every package.**
    `TARGET_FINALIZE_HOOKS`, `ROOTFS_PRE_CMD_HOOKS` and
    `LIBRETRO_CORE_NAMES` may be appended by any recipe, core or
    not; a bare `<PREFIX>_` variable name satisfies the prefix rule.
    Minor beside finding 2, but the allowlist is not scoped to the
    packages that need it (unlike `OTHER_PACKAGE_VARS`, which is).

## Delta to current `linux-next` (`3f3bc53d`)

+51/−2: `check_core_build` against
`package/libretro/build-files.tsv` and a refusal of Buildroot's own
`<PKG>_DIR`-style variables. Neither touches the findings above.
Two new instances of the same shapes: a missing `build-files.tsv`
silently skips the new check (`build_files = None`), and
`read_build_files` unpacks each line into five tab fields unguarded,
so a malformed TSV crashes the lint (finding 7's shape).

## Checked and cleared

Header block exactness; prefix rule for plain assignments; hash-line
format and per-algorithm hex length; placeholder lines reported
pending rather than passing; core `_VERSION`/repository against the
lock for the canonical recipe shape; version-folder hash files
refused beside a top-level one and tied to a `_VERSION` value;
`extra-downloads.hash` gated to build.sh packages in the canonical
shape; apostrophe refusal in licence fields across all assignments
(including `+=`); `assets.list` freshness and replaced-original
denial when the inputs are present; `--strict` failing on pending;
exit codes 0/1/2 for the paths that return normally.

## Gaps

No Buildroot tree was available, so check-package behaviour is
probe-verified with stand-ins, not the pinned tool; no Kconfig run,
so menu/symbol consequences are from the checker's shape, not
observed; the base extract was partial (no `nano/`), so the
committed-tree run's errors are extract artefacts and only its
package/pending counts are cited. Dedupe is against the local copies
of the PR #160 reports named above.
