# Adversarial review: `linux/tests/test_catalog_tool.py` (1,680 lines, 103 tests)

Reviewed at queue base `373eaef6`. Byte-identical at current linux-next
`6a4f8450` and on PR #164 (`af0ddc04`, which does not touch it), as is
`linux/tools/catalog.py`, so every finding stands at tip. Review only; no
fixes. This is the test-side companion to the `catalog.py` review already on
PR #160; its finding 15 (CLI/real-I/O untested, pack mutations, self-generated
golden, transcription pins, Python-version claim) is deduped, not re-raised —
what follows is what that pass did not cover.

Run evidence: in an archive extract of the base tree the suite passes
103/103 (26 s). A simultaneous six-mutation batch against `catalog.py` also
passes 103/103: parity's image-size check, trailing-bytes check and
type-GUID check removed, `export` accepting `http://` assets URLs, `lock`
accepting any release string, and `urls_for` returning `[]` for an unknown
source kind. (A seventh mutation, wrong bmap range checksums, was caught —
but only by the cards golden's part hashes, not by `test_bmap_*` itself.)

## Architecture verdict

Better than most pin suites: a real synthetic family end-to-end
(build → lock with fake fetcher/compressor → export → schema + golden),
committed-catalog freshness, hand-worked FAT geometry, exact-string report
pins, no silent skips, and CI wiring is real (`host-tests.yml` →
`tests/run.sh linux` → unittest discover). The false confidence is in the
fixture's shape: one family, two near-identical devices, no variants, no
questions, in-order layout, tiny parts, a fake compressor whose output is
the raw bytes with a header, and a fetcher that can only succeed with exact
bytes or raise `FetchError`. Everything outside that shape — and every
guard whose only test is a valid input — is unproven. There is also no
count/discovery guard: if this file stopped being discovered, the Linux
suite would still pass.

## Medium-high

1. **Guard rails are only ever fed valid inputs.** `export`'s assets-URL
   rule, `lock`'s release-string rule and `urls_for`' unknown-kind error
   have no negative test (mutation-proven above: weakening all three is
   green). Same shape, by reading: `--previous` missing/corrupt (manifest
   version silently resets — filed in the `catalog.py` review, still no
   test), custom `min_installer`, lock format/kind mismatch, missing
   README template, `min_bytes` leaving no games room, locked device with
   incomplete boot facts, thimsy-release file missing from the fixes tar.
   The first real release is the first time any of these fire.
2. **Parity is tested on one corruption and one wrong release.**
   `test_parts_reproduce_genimage_image` flips one root byte;
   `test_parity_checks_the_pinned_guids` changes the release. Image-size,
   trailing-bytes-after-part and type-GUID checks can be deleted outright
   (mutation-proven). Untested by reading: part larger than its region,
   GPT name/order/offset/size mismatches, missing primary GPT, raw-region
   (idbloader) bytes, info-partition bytes, and a part file absent from
   `part_files` (silently skipped by parity — the unknown-image-partition
   class from the `catalog.py` review).
3. **The synthetic family cannot express the export branches that matter.**
   Golden `questions` is `{}`, both devices have `variant_of: null`, one
   layout, entries in offset order, boot facts complete. So export's
   question rendering (text dropped, picture = hard error — filed),
   variant devices, multi-family layouts, out-of-order layout entries
   (`games_start` from `entries[-1]` — filed), `boot_doc` returning None
   for incomplete facts, and non-locked devices in a locked family are
   all unexercised. The shape test's exact key lists pin the happy path
   hard and the rest not at all.

## Medium

4. **`CheckRulesTest` enshrines the trust it should test.** `check_with`
   (`:554-567`) hand-sets `installable=True, blockers=[]` on a device
   whose level is still `imported`, then `test_good_entry_passes` asserts
   zero problems. The harness itself demonstrates that `check` does not
   recompute installability (filed as `catalog.py` finding 2) — and no
   test anywhere asserts the opposite. Mutations are device-list only;
   packs, duplicate paths, source fields and link-into-non-default-pack
   are never mutated (deduped from finding 15, still true).
5. **Fetcher/compressor fakes hide the failure modes.** `FakeFetcher`
   raises only `FetchError` with a 404 message; first-URL-fails/
   second-works is never tested (only second-fails, both-fail, disagree),
   nor a fetcher raising anything else, returning empty bytes, or
   returning different bytes on a re-fetch. The fake compressor
   (`b"ZST" + sha256 + raw`, `:261`) means part "decompression" in the
   test is slicing off a header: zstd framing, compress failure and
   non-determinism are untested here (deduped), and the golden pins the
   fake's bytes, so the sample the installer copies contains parts no
   real compressor produced.
6. **Committed-catalog tests are transcription pins with a self-oracle.**
   `test_committed_catalog_is_current` compares `build()` output to the
   committed files build itself wrote — a build bug plus a regen is
   green, and a file build stops emitting is orphaned green (stale
   `.board-id` case filed). Counts (115/95/14), the inferred-device list,
   measured bytes and info sizes are numbers copied from the same inputs
   they check; if the hand measurement in `families.json` is wrong, the
   test faithfully pins the wrong number. `test_build_is_deterministic`
   builds twice in one process — no cross-process/`PYTHONHASHSEED`
   variation, no key-reordered input.
7. **Warnings are mostly discarded.** Eight `check` calls bind warnings
   to `_w` and never look; only the pack-fit test asserts warning text.
   A check that stops warning (unknown sizes, pack refusals) or starts
   warning spuriously passes everywhere else. Report lines from
   build/lock get exact-string pins in a few places and
   `any("dropped" in r)` substring checks in others — the substring ones
   pass if the line is about the wrong file.
8. **Schema test asserts "some error", five times.** `CardsSchemaTest`
   mutations each assert `validate(...)` is truthy — any error, including
   an unrelated one, passes; pattern/enum/format keywords, nested
   required fields and the lock/catalog schemas' negative space are
   untested in this file. The validator and schema are both the project's
   own (deduped), so this pins five known-bad shapes against a
   hand-mirrored contract, nothing about the installer's real refusals.
9. **Golden regen is a write into the real tree.** `THIMSY_REGEN_GOLDEN`
   (deduped as self-pass) also makes the test mutate
   `linux/tests/fixtures/...` in the checkout under test; set in a CI
   environment by accident it would rewrite the fixture and report green,
   and locally it leaves the tree dirty with no diff shown. The golden
   is also the only thing pinning bmap range checksums and tar member
   metadata beyond mtime/uid/gid/mode — `test_bmap_maps_non_zero_blocks`
   verifies the file checksum against itself and never a range checksum
   independently; empty/all-zero/short-final-block bmaps are untested
   (last-block convention filed).

## Medium-low / low

- `SyntheticTest.setUp` builds the family and images for every test,
  including pure-function ones (`test_bmap_*`); suite is 26 s mostly
  re-building. `Synthetic.close` uses `ignore_errors=True`, so a leaked
  temp tree is silent.
- `test_lock_with_fake_fetcher` passes `{url: None}` into the fetcher
  then deletes the key — dead setup that reads as if `None` bytes were
  the failure mode.
- Several `assertRaises` check no message (unknown override key, two
  `urls_for` cases), so a wrong-reason `CatalogError` passes.
- Override coverage is scope/remove/unknown-key only; `add`/`replace`
  (the non-deduped, last-wins paths filed in the `catalog.py` review)
  have no test. Reading-family fixes, `_variant`/`generated_name` edges
  and descriptor-missing paths likewise.
- `test_no_family_enforces_the_board_check_yet` and friends are tripwires
  that will fail by design at first enforcement — fine, but they sit
  among transcription pins that fail by accident, with nothing marking
  which is which.
- Importing `test_gpt_check` as a helper library couples this suite to
  another test module's internals (`tg.write_image`, `tg.patch`); a
  change there can break or silently weaken this file's image fixture,
  whose layout constants are hand-copied from `TST_CFG` rather than
  derived from it.

## Cleared

No silent skips; exact URL format pinned independently in `lf_url`;
two-mirror disagreement and no-working-URL refusals; parts-once-by-hash
with independent hashlib checks; fixes-tar determinism and member naming;
stale-lock refusal; hand-worked FAT geometry at every 32 MiB step;
pack-on/pack-off fit counting; hardware-rule refusals; thimsy-addition
citation/path rules; CI wiring real (with the earlier-suite masking
caveat filed previously).

## Refactors, leverage order

1. Negative tests for every guard fed only valid inputs (assets URL,
   release string, previous lock, min_installer, boot completeness,
   games room) — one table-driven test kills finding 1 and the mutation
   batch.
2. Parity corruption matrix: size, trailing bytes, type GUID, name,
   offset, missing part, raw region, info bytes — each a one-line
   mutation of the synthetic image.
3. A second synthetic family (or options on `Synthetic`) with variants,
   questions, incomplete boot and out-of-order layout entries, so export
   branches run before first release.
4. Assert warnings (or explicitly assert none) at every `check` call;
   replace substring report checks with exact lines.
5. Independent oracles: range checksums computed in the test, measured
   sizes cross-checked against the pool lists, determinism across
   subprocesses with varied `PYTHONHASHSEED`; discovery/count guard in
   `linux/tests/run.sh`.
6. Regen golden only via a script that prints the diff, never from an
   env var inside the test.

## Gaps

Static review plus the mutation batch above; no network, no real
lock/export, no device. Whether other test files cover `devicejson`
validator keywords or `gpt_check` parity internals was not audited here.
