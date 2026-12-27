# Adversarial review: `installer/app/test/protocol_samples_test.dart` (390 lines, 50 tests)

Reviewed at queue base `373eaef6`. At linux-next tip `37b9da6ac` the file
gains one line (`storage` result `failed` is empty, matching the new
`failed: []` in `storage-dry-run.jsonl` and the `engine.dart` doc);
`events.dart`/`process_engine.dart` are unchanged, `common.dart` only adds
a `preseed_exists` title and `app_state.dart` only a preseed-force reset.
Every finding below stands at tip except the storage `failed` absence,
which tip closes. Review only, no fixes.

Dedupe: the engine-side `tests/samples.rs` review covers log/progress
normalisation, masking, update mode, orphaned sample files and the
missing unlock/bl31 samples — not re-raised; finding 1 is the app-side
mirror it left open (it asked whether this test catches orphans: it does
not, and it does not even require five present samples). The
`process_engine_test.dart` review covers argv boundaries, `prepare()`/
`locateEngine()` absence and Windows skipping of that file; the
`final_review_test.dart` review noted protocol drift rests on this file.
Sibling suites checked before claiming gaps: `events_test.dart` (decoder
chunking/CRLF/unknown type, one synthetic catalog and plan),
`error_titles_test.dart` (every `error.rs` code has a title in every
locale — so the en-only title check here is not a locale gap),
`log_file_test.dart` (log path parsing/RunState/UI). CI genuinely runs
this file: `installer.yml` App job `flutter test` on
ubuntu/windows/macos (the ProcessEngine group self-skips on Windows).

Verification: extracted `installer/app` + samples at base,
`flutter pub get --offline`, `flutter test
test/protocol_samples_test.dart` — 50/50 pass. Ten sample-drift mutations
were then run against this file; **all ten survived** (each noted below).
Extracts cleaned up after landing.

## Verdict

The centre is real: every sample line goes through the app's actual
`JsonLinesDecoder`, unknown types and raw/debug fallbacks fail, error
codes must have titles, catalog/resolve/space fields are compared
against the raw JSON, prepare's stage sequence is exact, and four
samples replay through `ProcessEngine`. But the contract is much
narrower than its header ("when the engine changes a field, this fails
here"): five of the eighteen samples are not even required to exist,
several present samples have no semantic assertions at all, decoder
defaults silently absorb dropped fields, and whole event payloads
(progress, prompt text, log level/message, clean items, build result)
are never read. 10/10 drift mutations survived.

## Medium

1. **Five samples can be deleted and the suite stays green.**
   `expected` (`:18-32`) lists 13 names; the directory holds 18.
   `build.jsonl`, `clean-dry-run.jsonl`, `space-fat32.jsonl`,
   `error-busy.jsonl` and `error-full-install-needed.jsonl` are absent
   from `expected`, and the generic/log_file groups iterate whatever is
   present (`:118`, `:284`), so removing all five just removes their
   tests. Mutation: deleted all five — 40/40 pass. These are the only
   build, clean, FAT32-space, busy and full-install-needed samples, so
   the engine-side regeneration could drop them (or a rename could
   orphan them, the samples.rs finding) with no app-side alarm. The
   inventory assertion is `containsAll`, never equality, so extra stale
   files are likewise invisible beyond the generic checks.

2. **Present-but-unasserted samples: result `ok`, error identity and
   payloads float.** Build, clean-dry-run, space-fat32, error-busy and
   error-full-install-needed have no specific test; the generic group
   only requires result-last and, when an error exists, a failed final
   result. So build/clean/preseed flipping to `ok:false` with no error
   passes (mutation), as would deleting build's result line entirely
   (no error, no result, nothing asserted — although the protocol says
   streaming commands always end in a result), space-fat32 becoming
   `ok:true, reason:null` (mutation — the one FAT32 refusal sample
   asserting nothing about FAT32), and error-busy recoding to
   `internal` with message/hint dropped (mutation — generic checks only
   that *some* title exists for whatever code arrived; message
   non-emptiness is asserted only for wrong-device/device-not-found,
   hint only there and only `isNotNull`, so `''` passes). Drivers-failed
   likewise never pins `tool_failed` (mutation: recoded to `busy`,
   passed). Clean's payload is never parsed at all: `CleanItem.listFrom`
   is not called here or in any sibling suite against the sample, and
   mutation to `items:[{kind:'bogus',path:'',bytes:-1}], freed:-9`
   passed. Build's result (`image`/`sha256`/`bytes`/`matches_reference`)
   is likewise unread.

3. **Decoder defaults absorb dropped fields — the exact drift this file
   exists to catch.** `events.dart` coerces with `_s`/`_i`/`_l`/`_m` and
   defaults, and several assertions compare against the coerced value
   or a tautology, so field removal passes: catalog `host` deleted →
   defaults to `'linux'`, which is in the allowed list; install key
   `windows` renamed `win` → values still all valid, keys never checked,
   `installOn('windows')` silently becomes `'none'`; profiles blanked
   (`id`/`name`/`summary` `''`, `available` flipped) → only
   `isNotEmpty` is asserted. All in one mutation, passed. Resolve:
   `journeys` deleted entirely → `Journey.defaults` supplies
   `first_time:['full']` and a returning list containing `full`, exactly
   what is asserted; `download_bytes` is checked `isA<num>` in raw but
   `plan.downloadBytes` is never compared (only `diskBytes` is);
   `available`/`wipes_data` flips unread. Mutation with all four
   passed. Detect: `mode` deleted → defaults to `'unknown'`, which is
   non-empty; `label`/`device` deleted unread (mutation passed). Space:
   `cached`/`downloads`/`hint`/`imported` drift passed. Storage:
   `folders_made`/`kept_identical` deleted and a bogus `copied` entry
   added passed (`contains`, never equality; at base `failed` was
   absent and unasserted — tip adds that one check). Type drift is
   similarly absorbed: `_s` stringifies numbers, `_i` parses strings
   and truncates doubles (the raw comparisons truncate identically),
   `available: "false"` would decode true (`!= false`).

4. **The flash-full ordering assertion is vacuous when the stage is
   missing.** `expect(stages.indexOf('wait_device'),
   lessThan(stages.indexOf('flash')))` (`:232`): deleting the
   `wait_device` stage gives `-1 < 3` and passes (mutation) — the one
   assertion meant to pin "prompt before installing" cannot see the
   wait disappearing. The prompt itself is pinned only by `id`: title
   and body blanked passed (mutation), `image` unread. Progress events
   are never validated anywhere in the file (stage/label/done/total):
   mutation setting every flash-full progress to `done:10^12,
   total:-5, label:''` passed; the only progress assertion is the
   *absence* of label `'Checking the image'`, which a label rename also
   satisfies. Log events are similarly unread beyond the raw/debug
   rejection: rewriting every log line to `level:'error', message:''`
   passed (mutation). Stage titles are checked non-empty only in
   flash-dry-run, and a missing title defaults to the stage id anyway.

5. **The generic and log_file groups encode today's filenames, and
   would reject correct future samples.** The every-sample group
   requires any sample containing an error to end in a failed result
   (`:126-135`), but the protocol's one-shot commands
   (catalog/resolve/space/detect) print an error line with *no* result
   on failure — a correct `error-catalog.jsonl` sample would fail this
   test, which is presumably why no such sample exists. The log_file
   classification is filename-prefix based (`:284-292`): `unlock`,
   real (non-dry-run) `clean`, `storage` and `sdcard-write` samples —
   all logged runs per the protocol and the comment above the group —
   would be classified "no log_file" and fail if correct, or force the
   sample to be wrong. Conversely any `error-*` name is assumed logged
   except the one hardcoded drive-protected exception. The group also
   only asserts `RunState.logPath` after folding every event; stage,
   progress, prompt, error and result folding of real samples is
   unasserted (sibling suites cover RunState synthetically).

## Low

6. **ProcessEngine replay is weaker than the direct tests and
   argv-blind.** The stand-in `cat`s the sample regardless of argv, so
   wrong command/flags pass here (argv exactness lives in
   `process_engine_test.dart`, with its own boundary blind spot).
   Assertions are looser than the direct ones: resolve only
   `partitionsFull isNotNull` (empty list passes; direct test requires
   non-empty), catalog only devices non-empty, drivers only
   `throwsA(isA<EngineException>())` — code/message/hint/logPath
   unpinned, and the script exits 0, so the throw is pinned to the
   failed result alone. Only 4 of 18 samples replay; no streaming
   command (flash/prepare/build) goes through the real stream path.
   The group skips on Windows. Harness: sample path is interpolated
   unquoted-escaped into a shell script (`cat "<path>"`), so a checkout
   path containing `$`, backtick or `"` breaks or injects; `chmod`
   result ignored (same shape as the process_engine_test finding).

7. **Loader hygiene.** `load()` trims lines and skips blanks, so blank
   lines and surrounding whitespace in a sample are invisible (the
   runtime decoder also skips them, so this is sample-hygiene only).
   Duplicate JSON keys collapse last-wins in both raw and decoder (the
   samples.rs review's point, same here). `rawOf` reads only the first
   line of a type; `.single` catches duplicate catalog/plan/space
   events, but duplicate stage/result lines are mostly tolerated —
   an early `ok:true` result followed by error + failed result passes
   the generic group. `samplesDir` is cwd-relative: run from elsewhere
   and only the first test registers and fails with the intended
   message (good), but a directory that exists with the 13 expected
   names as empty files fails only via the specific tests.

## Mutation summary (all survived)

Deleted the 5 non-expected samples; removed flash-full `wait_device`
stage; build/clean/preseed `ok:false`; resolve journeys deleted +
`download_bytes:1` + available/wipes flipped; catalog host deleted +
`windows`→`win` install key + profiles blanked; space-fat32 `ok:true` +
space cached/downloads drift; error-busy→`internal` and
drivers→`busy` with message/hint dropped; detect mode/label/device
dropped + prompt blanked + progress absurd; storage
folders/kept_identical dropped + clean items bogus; all log lines
`level:'error'` empty. 10/10 survived, 50/50 green under each (40/40
for the deletion).
