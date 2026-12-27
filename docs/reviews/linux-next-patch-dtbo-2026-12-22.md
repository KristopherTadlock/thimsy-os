# Adversarial review: `scripts/patch_dtbo.py`

Reviewed at queue base `373eaef6` (1,110 lines). Byte-identical at current
linux-next `5567085d`; PR #164 (`af0ddc04`) doesn't touch it, so findings stand
at tip and survive #164. Review only — no fixes.

Deduped against the `tests/unit/test_dtbo.py` review (PR #160), which already
raised: build.sh's substring-tested slot write; shipped-image/merge oracles
skipping in CI; tautological FORBIDDEN test; partially unpinned device table;
zero-coverage refusal guards; single-valued footer fixtures; fixture
rev/custom/alignment fidelity; `check` certifying header-invalid images and
duplicate-property blind spots; jeita magnitude unchecked for unedited tables;
merge-check thinness; malformed-input tracebacks; non-atomic output / stale
dst / src==dst; footer first-vs-last-wins parsing. Those are cited, not
re-raised; extensions below are marked, with new probe-verified mechanisms.

Evidence: static review plus host probes importing the base file with the
base test fixture (`tests/fixtures/dtbo.py`), patching the stock fixture
entry (13 changes with thermal2) and mutating the result. No real stock
image, avbtool, fdtoverlay or device run.

## Verdict

The `patch` path is one of the most fail-closed in the tree: input sha256
allowlist (stock or listed patched images), footer partition/size and board
checks, exact old-or-new value for every edit, all-or-nothing c2c core set
including dock fix A, byte-for-byte FDT rebuild gate, re-sign-the-original
must reproduce the input, result prefix/length checks, and `--tested`
result sha256 pins. A wrong image is very hard to produce from a known
input. The weaknesses are in what `check` certifies about an arbitrary
image, and in a device table that looks generic while every profile
constant behind it is RG-Cube-specific.

## Medium-high

1. **`check` certifies the pre-merge overlay, not the merged tree — fixups,
   local fixups, `target-path` and extra properties can rewrite or disable
   what it just verified** (extension of test-review #8/#10, new mechanisms
   probe-verified). `check_entry` (`:794-820`) verifies connector/core/jeita
   values, FORBIDDEN names and PDO limits in the overlay as stored, but
   never validates `__fixups__` beyond fragment targets and the extcon move,
   never looks at `__local_fixups__` beyond the one vbus-supply cell, and
   `overlay_of` (`:570-583`) does not forbid `target-path` on a fragment it
   identified by label. Verified passes of `check_entry` on a patched
   fixture entry mutated with: a `__fixups__/evil` reference rewriting the
   connector's `sink-pdos` cell at merge time; a `__local_fixups__` entry
   rewriting `source-pdos`; `target-path` added to the PD fragment pointing
   it at another node; an extra `fragment@99` with `target-path` to the PD
   controller setting `status = "disabled"`; `status = "disabled"` on the
   PD overlay itself; extra properties on the pmic_typec overlay; a second
   `__fixups__` node; and `vddvbus`'s phandle (and every `vbus-supply`)
   zeroed. build.sh runs `check` with vendor_boot and requires fdtoverlay,
   and the merge check catches several of these (fixup phandle loop,
   expected connector values at the live path) — but not extra properties
   such as `status`, which no expected edit names, and standalone
   `check IMAGE` without vendor_boot catches none of them and does not say
   the merge half was skipped. Bounded by the patch path's sha pins (build
   patches the stock image itself; it never accepts a hand-made one), so
   this is `check` overclaiming as a standalone safety gate, not a route to
   a wrong shipped image today.

2. **`cmd_check` judges one entry by board id alone.** `device_entry`
   (`:823-829`) matches only `entries[dtbo_idx][2] == board_id` — rev/custom
   words and entry attributes are ignored (probe: rev changed to 7 still
   selects the entry), and no other entry is examined. Verified: an image
   whose entry 0 carries `sprd,support-fchg` and a 9 V sink PDO passes the
   `device_entry` + `check_entry` core of `cmd_check`. Other boards' entries
   are not applied on the Cube, but if bootloader matching ever uses
   rev/custom, `check` can certify an entry the bootloader would not pick
   (or miss the one it would); the docstring's "IMAGE … to be patched" does
   not state the one-entry scope. The attribute half is test-review #8's
   header point; the rev/custom/other-entries half is new.

## Medium

3. **`DEVICES` is generic in form, Cube-only in substance.** `cmd_patch`,
   `cmd_check` and `tested` iterate `DEVICES` as if per-device profiles
   existed, but connector edits (`:143-151`), c2c targets/labels
   (`:154-166`), JEITA full rates and tables (`:183-205`), PDO limits and
   the extcon move are module globals describing the RG Cube. Adding a
   second device row would silently apply the Cube's connector values,
   jeita tables and labels to it; only the `--tested` sha pin and the
   exact-old-value refusals would catch it, late and confusingly. Same
   shape: `PATCHED_INPUTS`' load-bearing invariant ("each has the stock
   jeita tables", `:118-122`) is comment-only — `cmd_patch` verifies a
   listed input's source offer (`:1003-1010`) but not its jeita variant, so
   a mislisted thermal2 image patched without `--jeita` would keep
   thermal2, unlike the stock patch, with no refusal outside `--tested`.

4. **FDT/dt_table parsers trust offsets they never bound** (extension of
   test-review #11's traceback class). `parse_fdt` (`:397-450`) never
   validates `off_struct`/`off_strings`/`off_rsv` against the blob, their
   alignment, or overlap with the header/each other; the strings block is
   silently truncated by slicing (`:414`), node names are read from the
   whole blob rather than the structure block (`cstr(blob, …)`, `:422`), and
   a property header or tag near a `size_struct` that runs past the blob
   raises `struct.error` instead of the file's own refusal style.
   `parse_table` (`:488-503`) accepts zero-size entries (probe-verified)
   and a huge entry count raises `struct.error` from the list
   comprehension. `patch_entry`'s rebuild gate catches most of this on the
   patch path; `check_entry` has no rebuild gate, and `vendor_boot_dtb` /
   merged-tree parsing inherit it.

5. **`vendor_boot_dtb` raw-FDT branch returns the whole dtb section.**
   When the section starts with FDT magic it returns `dtb` untrimmed
   (`:844-845`), unlike the dt_table branch which trims to the FDT header's
   size (`:851-857`). Probe-verified: a raw FDT with 512 bytes of section
   padding is returned padded and then refused by `parse_fdt` ("size 850 of
   1362") — a vendor_boot layout the docstring claims to support ("v3/v4",
   `:832-834`) fails the merge check. Header fields are likewise taken on
   trust: `header_size`/`dtb_size` read at fixed offset 2096 for both
   versions, `page` checked only nonzero (not a power of two), and the dtb
   offset formula (`:842`) assumes the v4 ramdisk layout for v3 too.

6. **Jeita handling requires every jeita node to carry all three edited
   kinds, and the report path can crash on what check refused.**
   `check_jeita` (`:296-314`) exits if any node with any `*-jeita-temp-table`
   lacks dcp/unknown/cdp (probe: an extra node with only an sdp table is
   refused for absent dcp), and `patch_jeita` (`:276-293`) likewise — a
   second battery/charger node with a subset of tables breaks both, though
   the docstring promises "every node … that has them". `jeita_report`
   (`:317-327`) does `len(rows)` where `jeita_rows` returns None for a
   malformed table (probe: `TypeError`); unreachable via `cmd_check`
   because `check_jeita` exits first, but the function is one reorder away
   from crashing the report. `jeita_variant` also keys recognition to the
   hardcoded `JEITA_FULL_UA`, so a table with a different full rate is
   "not a table the patch knows" rather than a variant (see #3).

7. **CLI parsing is positional-flag soup.** `main` (`:1074-1106`) strips
   `--tested`/`--allow-over-rating`/`--pr-swap` wherever they appear, so
   those strings can never be file names; a repeated `--source-ma`/`--jeita`
   leaves the second occurrence in `args` and falls through to usage;
   `--source-ma` accepts any `isdigit()` string (including non-ASCII
   digits `int()` also accepts). All fail closed, but `--tested` with a
   listed 1000 mA input (DK3) is only refused after patching and signing,
   by result-sha mismatch (`:1034-1039`), instead of by the offer check
   that already knows `own_ma` (`:1005-1010`).

8. **`source_pdo`/`patch_entry` don't validate the current they encode.**
   `source_limit` guards `cmd_patch`, but `source_pdo(ma)` (`:139-140`)
   ORs `ma // 10` into the PDO without masking: probe, `source_pdo(12340)`
   yields a 5050 mV / 2100 mA PDO — the current field spills into the
   voltage bits. Any future caller of `patch_entry`/`connector_edits`
   bypassing `source_limit` gets a silently wrong PDO that only
   `check_entry`'s limits would catch.

## Medium-low / low

- `new_fragment_name` (`:630-633`): `str.isdigit()` accepts non-ASCII
  digits that `int()` then rejects — a `fragment@²` node crashes patching
  with `ValueError` (probe-verified) instead of a refusal.
- Whole-file reads with no size bound in `cmd_patch`/`cmd_check`/
  `merge_check` (`:983`, `:1047`, `:884-885`): `check` on a multi-GB file
  reads it all before `parse_table` refuses it. Local tool, low impact.
- `merge_check`'s fdtoverlay run (`:894`) has no timeout and
  `text=True` decoding of its stderr can raise on non-UTF-8 output;
  `live_path`/`label_phandle` raise `AttributeError`/`ValueError` on
  malformed fragment/fixup shapes (missing `__fixups__`, non-numeric
  offset) rather than merge-check refusals.
- `cmd_patch` prints the change list after `shutil.copyfile` (`:1040-1043`),
  so a print failure reports failure for a written image; the copy itself
  is test-review #12.
- `insert_in_order` (`:636-642`) `KeyError`s if the inserted name is not in
  `order` — currently unreachable (the name comes from root's children),
  but the helper's contract doesn't say so.
- `show()` (`:535-544`) renders a lone NUL / empty-string list as cells;
  cosmetic, in refusal messages only.

## Checked and cleared

- Patch-path pinning chain: input sha allowlist, footer partition/size,
  board id, re-sign-reproduces-input, result length/prefix, `--tested`
  jeita/source restrictions and result sha pins (`:972-1043`).
- Exact old-or-new refusal for connector edits; power-role must already be
  dual; usb/usb3 `vbus-supply` identity checked before the core set;
  core set all-or-nothing including the extcon move, with the moved
  reference required exactly once in exactly one of the two labels
  (`:610-691`).
- `replace_entry` preserves other entries' blobs and rev/custom words
  (only size/offset rewritten) and the header's short-by-48 total
  (`:511-528`); tail after the last entry kept.
- `parse_fdt` refusals: NOP tokens, property after subnodes, two roots,
  unbalanced end, unterminated rsvmap, structure not ending exactly at
  `off_struct + size_struct` (`:397-450`); `patch_entry` rebuild gate.
- PDO limits fail closed for unknown APDO subtypes (`pdo_limits` returns
  `(None, None)`, `:782-791`, rejected at `:817`); PPS voltage/current
  fields correct; source battery/variable PDOs rejected via `ma is None`.
- Jeita thermal2 construction (steps capped at each kind's full rate,
  recovery 3 °C below each step) and `jeita_problem`'s stepping rules as
  documented; edited kinds exact-variant matched in check.
- Merge check: expected edits verified at live paths, extcon both cells
  against the base phandle, every non-target fixup reference resolved to
  its label's phandle (`:878-930`); fdtoverlay invoked argv-style, no shell.
- `tested` / `tested --pr-swap` gating on pinned shas for every device
  (`:1097-1104`); `--pr-swap` value must be boolean-true or absent
  (`:735-742`).

## Refactors, in leverage order

1. Make `check` certify the merged result or say it doesn't: validate
   `__fixups__`/`__local_fixups__` references into checked properties,
   forbid `target-path` on label-identified fragments (or honour it
   consistently), reject duplicate nodes/properties, and either allowlist
   overlay properties per fragment or print that extra properties and the
   merge half were not checked when vendor_boot is absent.
2. One device-profile object (connector edits, labels, jeita tables/full
   rates, limits) selected by `DEVICES`, so a second device cannot inherit
   the Cube's constants; enforce `PATCHED_INPUTS`' stock-jeita invariant in
   `cmd_patch`, not just the comment.
3. Bound the parsers: offsets/sizes within the blob, no overlap with the
   header, entry count/size sanity, zero-size entry refusal — one
   `ValueError`-style refusal type instead of `sys.exit` plus tracebacks,
   so the FDT/dt_table code can be a library.
4. `vendor_boot_dtb`: trim the raw-FDT branch to the header size like the
   dt_table branch; validate page power-of-two and version-specific header
   layout.
5. `argparse` (or equivalent) for the CLI, with `--tested` refusing a
   non-approved offer before signing; mask/validate in `source_pdo`.

## Gaps

Static review plus fixture probes at base; no real stock dtbo, vendor_boot,
avbtool or fdtoverlay run, so merge-check behaviour against the real base
DT and bootloader entry selection (rev/custom) are assessed from code and
the plan comments, not observed. Dedupe by prior report text.
