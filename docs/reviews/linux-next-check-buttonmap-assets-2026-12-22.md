# Adversarial review: `scripts/check_buttonmap_assets.py` (642 lines)

Queue base `373eaef6`; byte-identical at linux-next tip `14b93135`
(diff checked via relay), so all findings stand at tip. Review only —
no fixes.

Deduped against earlier PR #160 findings: the image check being
content-blind (existence + non-zero size only, `"{}"` tables and
`"<svg/>"` drawings pass) and the `--callouts` Python model having
drifted from `NanoButtonMapArt` with only crossing/overlap as hard
failures are already filed (NanoButtonMapArt review, findings 10–11);
not repeated below except where this file's own mechanism is the cause.

## Verdict

The shape is right: one checker for the pre-mod image and the
post-mod `--arcade` image, wired into `build.sh` at both points,
fail-closed on a missing arcade source tree, empty files counted
missing, drawing paths confined to the controllers folder, and a
test suite that builds real ext4 images (including the shared-blocks
shape) rather than only mocking listings. The weaknesses are that
"present in the image" is weaker than "Nano can read it there", the
catalog is parsed with different semantics than Nano parses it, and
several hand-copied lists are checked only against themselves.

## Findings

### Medium-high

1. **Present ≠ readable: mode, owner and label are parsed, then
   thrown away.** `listing()` splits debugfs's
   `/inode/mode/uid/gid/name/size/` line and keeps only
   `mode.startswith("100")` and `size > 0`. A `pads.json` with mode
   `100000` (no read permission for anyone) passes (probe-verified
   against `listing()`); so does a root-owned `0600` table, a file
   under a directory without search permission (directories are
   never listed at all — only the leaf folders' contents), and a
   file carrying the wrong SELinux label, which debugfs could report
   but the checker never asks. The build gate therefore passes an
   image where every button-map file exists and Nano can open none
   of them — the exact failure the check exists to catch, one layer
   down. The mirror image also holds: a symlink to a real file
   (mode `120777`) counts as missing, though Nano's `fopen` would
   follow it, so a legitimately symlinked table fails the build.

### Medium

2. **The catalog is checked under different path/JSON semantics
   than Nano reads it.** `drawings()` normalises with
   `posixpath.join(CONTROLLERS, f)`, so an absolute
   `"/system/etc/nano_xmb/controllers/svg/x.svg"` is accepted and
   checked at that path (probe-verified) — but Nano opens
   `artDir + "/" + dr.file` (`NanoButtonMapArt.cpp:1431`), i.e.
   `controllers//system/etc/...`, which does not exist: checker
   green, drawing blank on device. Duplicate keys diverge the same
   way: Python's `json` keeps the last `"file"`/`"drawings"`, Nano's
   `njson::find` returns the first (`NanoJson.h:64`), so
   `{"file": "svg/missing.svg", "file": "svg/present.svg"}` is
   checked against `present.svg` and read from `missing.svg`.
   Invalid UTF-8 in the catalog is decoded with `"replace"` before
   parsing, so a mangled name can be checked under a spelling Nano
   never sees.

3. **Catalog-controlled text is interpolated into the debugfs
   request.** `check()` lists whatever folder a drawing path names
   via `debugfs(image, "ls -p " + folder)`. A drawing under
   `svg/my pad/` breaks the request's word splitting, and a path
   containing a newline is accepted by `drawings()` verbatim
   (probe-verified: `"svg/x.svg\nrm ..."` passes confinement), so
   catalog text can inject further debugfs commands into the `-R`
   string. debugfs is read-only without `-w`, so this cannot modify
   the image, but an injected `ls`/`cat` can make the listing the
   checker trusts be for a different folder than the one named.
   The image argument itself is passed unguarded, so a path
   starting with `-` is read as a debugfs option. There is also no
   timeout on the subprocess: a crafted image that makes debugfs
   spin hangs the build gate.

4. **debugfs error handling swallows mixed failures.**
   `debugfs()` suppresses *all* stderr lines if any one of them
   contains "File not found" (probe-verified with a mocked
   subprocess: "File not found by ext2_lookup" plus "Filesystem has
   errors" returns stdout as if clean). A listing that is partial
   because the filesystem is corrupt is then treated as
   authoritative. `listing()` likewise drops every line it cannot
   parse (a filename containing a newline, a future debugfs format
   change) with no count or complaint, and its `seen` flag makes
   "folder exists but nothing parsed" indistinguishable in shape
   from "folder missing" downstream.

5. **`arcade_tables()` and the installer disagree on what a table
   is.** The checker takes any `os.listdir` name ending `.tsv`;
   `51-buttonmap-arcade.sh` installs the bash glob `*.tsv`, which
   does not match dotfiles. Probe-verified: a `.hidden.tsv` in
   `mods/buttonmap-arcade` is required in the image by the checker
   and never installed by the mod, so `--arcade` fails every build
   until someone guesses why; a directory named `dir.tsv` is
   likewise required as a file. In the other direction the licence
   pattern `LICENSE\.\w+\.txt` misses hyphens, so
   `LICENSE.my-core.txt` — which the installer's `LICENSE.*.txt`
   glob does install — is never checked for presence in the image,
   weakening the D4 licence-beside-data guarantee the check was
   added for. Uppercase `.TSV` is invisible to both, consistently
   but silently.

6. **Hand-copied lists, checked against themselves.**
   `ARCADE_PANELS` is a manual copy of `drawingFor()`'s outcomes in
   `NanoButtonMapArcade.cpp` (classes plus `arcade1..4`/`arcade6`
   by button count); the module docstring already disagrees with
   the tuple (it omits `arcade6` and `neogeo`). The test builds its
   catalog from `cba.ARCADE_PANELS` itself, so adding a panel class
   in C++ without updating this file — the failure the check exists
   to catch — is green in the checker and green in its test.
   `BUTTONMAP_FILES` and `CHIP_KEYS`/`GRAZES`/`CALLOUT_SIZES` have
   the same shape (the layout test at least cross-references
   `CHIP_KEYS` in a comment; nothing compares the values).

7. **`--callouts` crashes or checks nothing on malformed catalogs.**
   Probe-verified: `{}` → `KeyError: 'drawings'`, a list
   `drawings` → `AttributeError`, an anchor without the full field
   set → `KeyError: 'viewBox'`, a zero viewBox →
   `ZeroDivisionError`, non-JSON → raw `JSONDecodeError` traceback.
   In the other direction, `{"drawings": {}}`, a catalog where
   every drawing is `labelMode: "dynamic"`, and drawings with no
   anchors are all silently skipped and the run prints "every
   drawing's callouts are readable" having checked nothing — there
   is no floor on drawings/sizes examined. A `labelMode` typo
   (`"dynamc"`) is treated as fixed and checked under rules Nano
   will not apply.

### Medium-low

8. **Callout model edges.** `fit_chips` strips at most 64 chips
   (one per loop iteration), so a drawing needing more strips
   returns still-colliding chips for `placed_problems` to report
   rather than a layout; its binary search floors at scale 0.01
   even when that box still exceeds the available area. `Lab.side`
   takes the first character of `side`, so `"E"`/`"east"`-style
   values other than lower-case `w/e/n` fall through to the south
   placement silently. `chip_text` cannot honour its cap when the
   keys plus the 4-character minimum label already exceed it (the
   test pins this), so "shortened to fit" is best-effort in a way
   the cap-step logic in `callout_layout` does not account for.
   `hard()` classifies by substring (`" cross"`/`" overlap"`) in
   the message text, so wording changes silently reclassify
   failures as approximate.

9. **Argument parsing.** Unknown flags are treated as the image
   path (`--arcde system.img` runs debugfs on a file named
   `--arcde`), `--arcade --arcade img` likewise, and
   `--callouts` on a missing file is a raw traceback. Usage errors
   exit via `sys.exit(__doc__)` — the whole module docstring as the
   error message.

## Cleared

- Drawing paths escaping the controllers folder (`../`, absolute
  outside, non-string `file`) are reported, and panel checks run
  only in `--arcade` mode as intended.
- Empty (zero-size) files count as missing, for tables and
  drawings alike; the fbneo licence is required beside its table.
- Missing arcade source tree fails closed in `main()` rather than
  checking nothing; `build.sh` wiring (pre-mod and post-mod calls,
  source-built only) is pinned by tests.
- Shared-blocks (read-only ext4) images are handled and tested.
- `segs_cross` shared-endpoint and parallel cases, keypad
  one-neighbour rule, D-pad arrow folding, and chip priority order
  are directly tested; shipped-catalog callouts have no hard
  problems under the model (per the suite).

## Gaps

Static review plus probes against a base extract (module imported
directly; `listing`/`debugfs` stderr behaviour probe-verified with
mocked subprocess output, not a crafted corrupt image). The unit
suite was read, not run whole (it imports `test_nano_units` and the
patch series); no AOSP tree, so `test_aosp_tree`'s shape was not
observed. Whether Nano's uid could in fact read a `0600` root-owned
table was not device-checked — finding 1 is that the checker does
not look, whatever the answer. Tip assessed by byte-identity of the
file.
