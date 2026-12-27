# Adversarial review: `linux/tools/thimsy-import/thimsy_import/cli.py`

Reviewed at queue base `373eaef6` (638 lines). Byte-identical at
current linux-next tip `14b93135d` (same blob `cc1ca186`), so every
finding stands at tip. Review only — no fixes. Evidence: static review
plus host probes against a base extract; the full `thimsy_import`
suite passes at base (129 tests OK, run from the extract with its
fixtures). Deduped against the `thimsy_import/firmware.py` review
(firmware collection/model findings there are not re-raised) and the
`linux/tools/catalog.py` review (duplicate firmware paths downstream).

## Architecture verdict

The orchestration shape is right: build the whole file set in memory
(`Result.files`), let `emit.sync` make the two managed directories
equal to it, guards and conformance checked before anything is
written, exit codes documented and mostly honoured. The readers it
drives are individually fail-closed.

The weakness is the seams between them, which this file owns:
identity is derived by string surgery with no uniqueness check
anywhere, several inputs are optional in a way that makes a typo
indistinguishable from "not provided", and the error contract
(0/1/2/3/4) leaks tracebacks with exit 1 — the code `--check` uses
for "differences found". A second theme: facts are read from the
base config / first match / first directory when the effective value
is decided later or elsewhere, so the import can be confidently
about a slightly different device than the one being built.

## Medium-high

1. **Product identity can collide, and the collision silently
   overwrites a device.** `product_id` (`:65-69`) strips leading SoC
   tokens from the DTB name; `Result.add` (`:55-58`) is a plain dict
   assignment with no duplicate check. Probe-verified:
   `rk3566-anbernic-rg-arc-d` and `rk3566s-anbernic-rg-arc-d` both
   become `anbernic-rg-arc-d`, so in `build` both products are
   catalogued with the same `id` and the same
   `devices/<pid>.json` (`:427`), and the second device's document
   silently replaces the first in `Result.files`. The same shape in
   `--list-only` (`:536-570`): two DTBs in one family whose names
   differ only in the SoC token get the same entry `id`; a DTB
   listed twice in one image gets the same suffixed `eid` twice
   (`counts[f]` counts occurrences, the suffix is the image name,
   so both copies are identical); two image names that normalise
   alike (`Foo Bar`, `foo-bar`) collide the same way. Nothing in
   `build`, `list_only` or `emit.sync` ever asserts that ids — or
   output paths generally — are unique, so any future duplicate
   (a second vendor directory writing the same `dts/<sub>`, a
   repeated patch destination) is last-wins with no report line.
   `patches.flatten` does check its own duplicates; the device and
   catalog paths, which are this file's own derivation, do not.

2. **A mistyped `--fragment` silently disables the conformance
   gate.** `_thimsy_fragment` (`:517-533`) returns `(None, None)`
   when the path does not exist or is an empty/non-`*.fragment`
   directory, exactly as it does for "no fragment configured", and
   `main` only fails on violations `if res.fragment_used` (`:626`).
   Probe-verified: `--fragment /nonexistent/frag` imports with exit
   0, conformance violations printed in the report but not acted
   on, while the generated `defconfig.fragment` still points
   Buildroot at `board/<family>/linux.d` (`:479-481`) — a directory
   whose contents were never checked. The same silent-optional
   shape: `--kernel-src /nonexistent` is accepted (exit 0;
   `resolve_model` just never finds the file, `:248-250`, `:276`),
   and `--list-only --family RK3566` silently ignores the family
   although the help says "not with --list-only" (`:580`, `:606`).
   Contrast `--linux-firmware` and `--extra-firmware`, which are
   checked and stop with exit 2: the input contract is inconsistent
   in exactly the direction that turns an operator typo into a
   green import.

3. **The documented exit codes leak tracebacks, and they exit 1.**
   `main` catches only `GuardStop` and `ImportError_` (`:612-617`).
   Probe-verified tracebacks (exit 1, indistinguishable from
   `--check` finding differences): `--whence` naming a missing
   file (`:310`, unchecked where `--linux-firmware` is checked),
   `--critical` naming a missing file (`:503`), `--schema` naming
   a missing file (`:340`), and a malformed recorded
   `guards.json` (`guards.load` catches only `FileNotFoundError`).
   Any `OSError` from `emit.sync` (unwritable `--out`, a managed
   path that is a file where a directory is needed) takes the same
   path. A caller scripting on the documented codes reads a crash
   as "differences found" under `--check`, and as an unexplained 1
   otherwise.

## Medium

4. **CFG80211-dependent guards and firmware are decided from the
   base config, not the effective one.** `cfg80211` is read from
   ROCKNIX's base config (`:160`) and decides whether
   `mk.guard_blocks` includes the cfg80211 blocks (`:163`) and
   whether `cfg_block` is named for the firmware collect
   (`:296-297`). Thimsy's fragment is merged later (`:314-317`)
   and can flip `CONFIG_CFG80211` either way: fragment-enables-it
   means the imperative block that then runs in ROCKNIX's build is
   neither hash-guarded nor attributed in `firmware.json`;
   fragment-disables-it guards and attributes a block that no
   longer applies. The merged config already exists in this
   function — it is just computed after the two decisions that
   needed it. `_thimsy_fragment` is also called twice (`:315`,
   `:504`), so the firmware merge and the conformance check can
   read different fragment contents if the tree changes mid-run,
   and `fragment_used` describes the second read.

5. **Dynamic options are silently read as absent, and the defaults
   then assert facts.** `Options.get` returns the default for a
   dynamic (shell-computed) value. This file reports ignored shell
   *lines* (`:141-142`) but never the dynamic keys it consumed:
   a dynamic `FIRMWARE` becomes no firmware packages (`:299-301`),
   a dynamic `KERNEL_TARGET` becomes `"Image"` and
   `BR2_LINUX_KERNEL_IMAGE=y` is emitted (`:483-484`), dynamic
   `LINUX`/`TARGET_CPU` become `""` (`:135-136`) — the latter
   substituted into patches as `@TARGET_CPU@` by
   `patches.flatten`. Each is a plausible upstream edit (wrapping a
   value in `$(...)`) turning into a silently different import;
   `options.json` records the dynamic keys, but nothing in the
   report or exit code says a consumed one was dynamic.

6. **Recorded-state reading is trusting in both directions.** The
   BUILD-12 refreshed-series guard (`:184-195`) treats a malformed
   recorded `rocknix.json` as "not refreshed" (`except ValueError:
   was = None`) — probe-verified, the import then overwrites a
   refreshed series with the unrefreshed one and exits 0 — while a
   well-formed but wrong-shaped marker (`"refreshed": "yes"`)
   crashes with `AttributeError` on `was.get` (probe-verified).
   The malformed-`guards.json` traceback (finding 3) is the same
   seam: state this tool wrote earlier is parsed with neither a
   shape check nor a "recorded state is unreadable, stop" path,
   although stopping is the safe answer for both files.

7. **Device-tree identity is by bare file name, first directory
   wins.** The out-of-tree walk (`:227-236`) writes every
   `.dts`/`.dtsi`/`.h` under its relative path, but registers it in
   `oot` by `p.name` only, and `DtsSource.add` is `setdefault`:
   `vendor-a/rk3566-foo.dts` and `vendor-b/rk3566-foo.dts` are both
   shipped, while model/joypad resolution (`:269-275`) sees only
   the first in sorted order. The custom-vs-intree computation has
   the matching flaw: `custom` holds relative paths minus `.dts`
   (`:488`), `intree` holds `<prefix>/<dtb>` (`:489`), so a custom
   tree at `dts/rk3566-foo.dts` (no vendor subdirectory) or under a
   subdirectory that is not the DTB prefix does not remove
   `rockchip/rk3566-foo` from `BR2_LINUX_KERNEL_INTREE_DTS_NAME` —
   the DTB is then built from both the custom folder and the
   kernel tree, which is the duplicate the comment at `:486-487`
   says is being avoided.

8. **Model resolution's failure modes are indistinguishable, and
   two of them guess.** A name-match with more than one candidate
   (`:284-289`) falls through to "no model … pass --kernel-src",
   the same report as no candidate at all, although the fix is
   different and `--kernel-src` may not help. A unique name-match
   returns empty `dfacts` even when a device tree for the DTB was
   read for the LED scan, so a `rocknix-joypad` in that tree
   contributes no pad unless an InputPlumber composite matches.
   And `comp = next(c for c in composites if model in c.models)`
   (`:366`) takes the first composite claiming a model; a model
   claimed by two composites (a copied device directory) silently
   gets the first one's pad facts. Unresolved devices still import
   with exit 0 and a `model: null` catalog entry — that may be the
   intent, but combined with the above, "imported" covers
   name-guessed, first-claimed and unresolved alike, distinguished
   only by report lines and `model_source`.

## Medium-low

9. **Generated Buildroot values are interpolated unescaped.**
   Kernel version, tarball URL, family, patch directories and DTB
   names go into quoted `defconfig.fragment` values (`:466-495`)
   and `CONFIG_EXTRA_FIRMWARE` (`:330-336`) with no validation that
   they contain no quote, newline or `$(...)`. The readers constrain
   most of these in practice (a quoted assignment ends at its
   quote), but a version or URL containing a space or `$` survives
   `linuxmk.version` — dynamic values are not rejected there — and
   is emitted verbatim into a file Buildroot parses as make
   syntax. `linux.hash` similarly takes the URL's last path
   component as the file name (`:496-498`), empty if the URL ends
   in `/`.

10. **Text is decoded with replacement and written back as fact.**
    The kernel base config and device trees are read via
    `tree.read_text` (UTF-8, `errors="replace"`) and written to
    `gpl/generated/<family>/linux/config` and `dts/<sub>`
    (`:214-215`, `:233-235`): a non-UTF-8 byte in either becomes
    U+FFFD in the shipped file with no report line, where the
    patch series beside them is carried as bytes. `_spdx_of`
    (`:93-99`) likewise reads only the first line, so an SPDX line
    after a leading comment records the file as
    "GPL-2.0 (no SPDX line)" in PROVENANCE.

11. **Report and precedence details.** `Result.say` deduplicates
    exact messages (`:60-62`), so the same quirks rejection for
    five devices reports once with no count. Guard diffs and
    conformance failures are reported before `--check` differences
    are computed (`:619-629`), so `--check` on a tree with both a
    guard change and file differences exits 3 and never says which
    files differ — defensible, but the documented "1: --check
    found differences" is then unreachable in that state, and
    `--accept-guards --check` is the only way to see the diff.
    `--arch` is a free string (`:600`) fed to the config-file name,
    patch-arch fallback and firmware collect with no check against
    the family's own `TARGET_ARCH`.

## Checked / cleared

Guards and conformance are evaluated before `emit.sync`, so a stop
writes nothing; `--check` writes nothing; the managed-directory
contract is enforced in `emit.sync` for every produced path;
firmware problems remove `firmware.mk` from the produced set (and
therefore from disk) rather than leaving a stale one; the
refreshed-series marker is recorded per patch with its paths;
schema failures stop the import naming the device; output ordering
is deterministic (sorted walks, ordered dicts); the suite passes
129/129 at base including golden imports for both fixture families.

## Refactors, in leverage order

1. Assert identity uniqueness where it is derived: `Result.add`
   should stop on a duplicate path, and `build`/`list_only` on a
   duplicate product/entry id, naming both sources. This closes
   finding 1 and the whole last-wins class behind it.
2. Make explicit inputs fail when they name nothing: `--fragment`,
   `--kernel-src`, `--whence`, `--critical`, `--schema` given but
   missing/empty is exit 2; only the defaults may be absent.
   Reject `--family` with `--list-only`. Wrap the remaining
   `OSError`/JSON/shape errors from recorded state and `emit.sync`
   into `ImportError_` so exit 1 means only `--check` differences.
3. Compute the merged kernel config (base + fragment, read once)
   before the guard and firmware decisions, and decide CFG80211
   from it.
4. Report consumed dynamic options by name, and stop (or at least
   report) when `FIRMWARE`/`KERNEL_TARGET`/`TARGET_CPU` is dynamic
   rather than defaulting it.
5. Key device trees by relative path, resolve models against the
   path the DTB prefix implies, and compute the intree exclusion
   from DTB names rather than relative paths.

## Gaps

Static review plus probes on the fixture tree; no real ROCKNIX tree
beyond `rocknix-mini`, so whether any collision or dynamic-option
shape is live in the currently imported families was not checked
against the committed generated output. Buildroot's handling of a
duplicated intree/custom DTB name and of the unescaped fragment
values is from the documented semantics, not a Buildroot run.
Dedupe by prior report text.
