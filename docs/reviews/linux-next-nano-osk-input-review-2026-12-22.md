# Adversarial review: `nano/NanoOskInput.h`

Date: 2026-12-22 · Review #490 · Review only, no fixes
Reviewed at queue base `373eaef6` (363 lines, blob `ac9564f`).
Queue pick: the head entry `docs/linux/research/portmaster.md`
(364 lines) is docs-phase, which comes after code/build, so it
was skipped over (with the patches/data/generated entries above
it) and this was the next code/build entry. At the current
linux-next tip `0d1b6b608` the file is unchanged base→tip
(no commits touching it, empty diff), so every finding stands
at tip. No existing report or commit for this file on the
review branch and no Review #490 / `NanoOskInput` comment on
PR #160 (absence-checked; review head was `2df5fb507`, the
Review #489 commit, worktree clean, no `index.lock`, remote
head identical).

Evidence: full read of the file, `NanoOsk.h` (the
`OskInputMethod` / `OskBuffer` seam), `NanoOskHangul.h`, the
table headers' shapes (`NanoOskPinyin.h`, `NanoOskKana.h`,
`NanoOskKanji.h`), and the caller in `NanoOsk.cpp`
(singletons, `oskSetLanguage` reset, insert/backspace/
candidate/confirm/cycle paths). Verified on an exact-base
extract under `~/workspace/projects/` (cleaned up
afterwards): a probe harness including the real header and
tables, built with ASan+UBSan, drove all three engines;
results quoted below. The three tables were also checked
programmatically (sortedness, offsets, counts, duplicates).

Deduped against PR #160: the `NanoOsk.cpp` review filed the
256-byte buffer cap being bypassed by every IME insert path
(these engines' uncapped `insertAtCaret`), candidate-bar
geometry/paging and the caller's stale `candFocus`, and
masked passwords rendering composing text/candidates in the
clear. None is re-filed here. What follows is engine-internal:
what the three implementations do with the keystrokes they
claim.

## Verdict

The seam is the right shape and the engines are admirably
platform-free: pure C++ over generated tables, no Android or
Linux leakage, so this is shared core in everything but
location (it lives in `nano/` in namespace `android`, included
by the single OSK TU; the Linux side reuses Nano's keyboard
over the bridge, so there is no second implementation to
drift — yet). The tables are clean and the happy paths work:
`nihon` → 日本/にほん/ニホン, `gakkou` → 学校, `bya` → びゃ,
Pinyin choose-and-continue, Hangul flush-then-digit. The
defects are in the unhappy paths, and they are inconsistent
across the three engines: Japanese wedges on any romaji the
table doesn't know and silently discards the unconverted tail
on candidate choice; Pinyin commits one syllable and strands
the rest behind the punctuation that triggered it; both
silently eat keystrokes at their composing caps. There is no
host test for any of it, despite the header-only design (and
`NanoOskHangul.h`'s comment) promising one.

## Medium

1. **Japanese wedges on unknown romaji; the tail never
   converts again.** `processKana`'s fallback (`:280-283`)
   emits the first pending letter raw only if that letter is
   *not* a prefix of some longer table entry. But almost
   every consonant is such a prefix (`k`→ka…, `c`→cha…,
   `t`→ta/tsu…), so one invalid cluster sticks forever:
   probe-verified `matcha` → composing `まtcha`, `ca`, `tsa`,
   `kxa`, `fa`, `she`, `che`, `je`, `kwa` all sit unconverted
   in `pending_`, every later letter just appends (until the
   16-char cap, finding 4), and `commitComposing` flushes the
   raw Latin into the text (`まtcha`). `matcha` is the
   spelling many users will type (only `maccha` works);
   `fa`/`she`/`je` are ordinary small-kana spellings the
   125-entry table lacks — table coverage is the generated
   header's ground, but a missing entry should degrade to
   raw-letter fallback, not poison the rest of the word.
   Worse, candidates keep being offered for the converted
   reading alone (`matcha` offers 間/目/真… for ま), so the
   bar looks alive while the tail is dead. Fix shape: if
   `pending_` is not a prefix of any entry and no exact
   prefix matches, emit the first letter (or drop it with
   feedback) and continue — the current condition is
   backwards for the stuck case.

2. **Japanese candidate choice silently discards the
   unconverted tail.** `chooseCandidate` (`:220-224`) commits
   the candidate and clears `reading_`, `pending_` *and*
   candidates. But candidates are computed from `reading_`
   (plus a provisional ん) while `pending_` may already hold
   the start of the next syllable: probe-verified typing
   `kanak` (composing `かなk`, candidates for かな) and
   choosing 仮名 loses the `k`; `matcha` choosing 間 loses
   `tcha`. Pinyin gets this right — it consumes only the
   chosen syllable and keeps the remainder composing — so the
   two candidate engines have opposite contracts at the same
   seam, and the Japanese one loses typed input without any
   signal. Preserve `pending_` across the choice (recompute
   against the new empty reading), as Pinyin preserves its
   remainder.

3. **Pinyin punctuation/space commits one syllable and
   strands the rest behind it.** On a non-letter,
   `onCodepoint` calls `commitBest` (`:99-106`, `:176-181`),
   which commits only the longest-prefix syllable's top
   candidate and leaves the remainder composing; the keyboard
   then inserts the punctuation at the caret. Probe-verified:
   `nihao` + `.` → text `你.` with `hao` still composing,
   committing later as `你.好`; `nihao` + space → `你 ` +
   composing `hao`. The comment promises the non-letter lands
   "after it" — after the first syllable, not after what the
   user typed. The same path kills the standard syllable
   separator: `xi'an` → `系'` + composing `an`, so 西安
   cannot be disambiguated from 先. Japanese and Hangul both
   flush *all* composing state before returning false.
   `commitBest` should loop like `commitComposing` (or the
   apostrophe should be treated as a separator that commits
   nothing), so the punctuation ends the whole composition.

## Medium-low

4. **Composing caps eat keystrokes silently; Japanese
   reading is unbounded.** Pinyin stops appending at 24
   letters (`:93`) but still returns true (consumed):
   probe-verified 30 letters of `nihao…` compose as 24, six
   letters gone with no commit, no feedback, and backspace
   then edits a string the user didn't type. Japanese
   `pending_` caps at 16 the same way (`:204`; reachable
   precisely via the finding-1 wedge), while `reading_` has
   no cap at all — a long sentence accumulates whole, and
   `recompute()` copies it (plus a katakana copy) and
   binary-searches it on every keystroke, O(n²) over the
   sentence, for a whole-reading lookup that will miss anyway
   once it outgrows dictionary words. Hangul is the model:
   it commits per syllable and never holds more than one.
   At a cap, commit-or-refuse visibly (return false so the
   keyboard inserts, or flush first); bound `reading_` by
   committing the plain hiragana past some length.

5. **The kana table's punctuation entries are unreachable;
   `ー` cannot be typed.** `NanoOskKana.h` maps `,`→、,
   `-`→ー, `.`→。, but `JapaneseInput::onCodepoint` accepts
   only `a-z` into the engine (`:203`); `,`, `-`, `.` are
   non-letters, so they commit the reading and the keyboard
   inserts the ASCII character. Probe-verified: `ra-men,`
   → `ら-めん,` — no ラーメン, no 、. The long-vowel mark is
   not optional in Japanese text, and the generator clearly
   intended these entries to be reachable. Either route
   `,-.` through `processKana` when a reading is in progress
   (and decide the no-reading case), or delete the dead
   entries so the table stops promising them.

6. **`nn` doubles the ん.** A lone `n` shows provisional ん
   (good), but typing the standard wapuro `nn` for a final
   ん converts the first `n` via the `b == 'n'` rule
   (`:266-272`) and leaves the second as another provisional
   ん: probe-verified `nn` → composing `んん`, and
   `konnnichiha` → `こんんにちは` (while `konnichiha` and
   `kanni` are correct). Users who type `nn` before a vowel
   are fine; users who type it word-finally — its main use —
   get a doubled ん committed. Track whether the provisional
   ん came from an explicit `nn` and collapse the pair when
   nothing follows.

7. **Pinyin segmentation is greedy with no backtracking and
   no separator.** Candidates and `commitComposing` both use
   the longest syllable that prefixes the input (`:156-166`).
   Where that choice dead-ends, the remainder commits as raw
   Latin: probe-verified `nunu` → candidates for `nun` only,
   commit yields `黁u`. Over the table, 1,726 two-syllable
   concatenations greedy-dead-end this way (most are not
   words, but the mechanism has no recovery when one is).
   Combined with finding 3 (apostrophe unavailable), the
   user has no way to force `nu`+`nu` or `xi`+`an`: the
   candidate bar only ever shows the greedy first syllable.
   A one-step backtrack in `commitComposing` (if the
   remainder has no syllable, retry a shorter prefix) and a
   working separator would cover most of it without a phrase
   model.

8. **No host test exercises any engine.** The file is
   header-only, platform-free, and included by one TU —
   ideal for the host unit suite — but nothing in
   `nano/test/` or `tests/` references `HangulInput`,
   `PinyinInput`, `JapaneseInput` or `hangul::Composer`
   (checked by grep at base; `test_ime_choice.py` is the
   Android IME-choice Java). Every behaviour above — wedge,
   tail loss, stranded remainder, caps, `nn` — is the kind
   a 50-line probe (which is how they were verified here)
   pins permanently. The engines' purity is currently
   protecting nothing.

## Low / seam

9. **Triplicated helpers, raw-pointer buffer.** `insertAtCaret`
   is copy-pasted identically into all three classes
   (`:59-65`, `:182-188`, `:345-351`); the sorted-table
   binary search is written three times with three
   comparison shapes (`findSyl`, `exactKana`, `findReading`);
   case-folding and cap logic are duplicated between Pinyin
   and Japanese. `OskBuffer` is two raw pointers with no
   invariant: `insertAtCaret` clamps the caret into range
   but not onto a UTF-8 boundary — probe-verified a caret
   one byte into 你 inserts the candidate mid-sequence,
   producing invalid UTF-8 (`e4 e5 a5 bd bd a0`). Today's
   caller moves the caret codepoint-wise, so this is latent,
   but the seam is where the next caller (touch caret
   placement, a Linux-native keyboard) will trip. One shared
   `insertAtCaret` in `NanoOsk.h` (boundary-snapping) and
   one table-search helper would make the three engines one
   contract instead of three near-copies. Relatedly,
   `HangulInput::onCodepoint` returns true for *every*
   codepoint, so non-jamo bypass the keyboard's
   `utf8Encode` (which handles >BMP) for the composer's
   3-byte-max encoder: probe-verified U+1F600 commits as
   invalid `ff 98 80`. Unreachable from today's key tables,
   wrong at the seam.

## Checked / cleared

- Tables: Pinyin 411 syllables sorted, no duplicates,
  offsets contiguous over 8,257 Hanzi (all BMP
  U+4E00–U+9FA5, so `hanziUtf8`'s 3-byte form is exact),
  max syllable 6 as `longestPrefix` assumes, max 24
  candidates; kana 125 entries sorted, max length 4 as
  `processKana` assumes, no entry a prefix of a longer one;
  kanji 6,402 readings sorted by bytes (so `strcmp` binary
  search is valid), offsets contiguous over 8,616
  candidates, no duplicate candidates within an entry, the
  reading itself never among its kanji candidates.
- Happy paths probe-verified: `nihon`, `gakkou`, `toukyou`,
  `kanji`, `sensei`, `bya`, `xtsu`, `wo`, `kya`/`cha`/`jya`,
  provisional-ん candidates (`n` → ん/ン); Pinyin `nihao`
  candidates and choose-continuation shape; Hangul 가
  composing, digit flush (`가1`), backspace fallthrough.
- Index bounds: Pinyin `chooseCandidate` validates against
  the syllable's count (probe: index 23 on `a`'s 4
  candidates is a no-op), Japanese against
  `candidates_.size()`; Hangul's choose is a no-op with
  `wantsCandidates() == false`.
- `reset()` clears all composing state in all three;
  callers reset on language set, confirm and cancel, and
  commit before language cycle — no stale composition
  crosses sessions via the current caller.
- `toKatakana` range U+3041–U+3096 (+0x60) is correct
  including small ゎ/ゕ/ゖ; `popLastUtf8` removes one kana
  codepoint (びゃ → び on backspace, defensible).
- Direction/`wantsCandidates` reporting matches the
  candidate behaviour of each engine.

## Refactors, in leverage order

1. Un-wedge `processKana`'s fallback and preserve `pending_`
   across candidate choice — findings 1, 2 (typed input
   loss).
2. Make Pinyin's non-letter path flush the whole
   composition (and treat `'` as a separator) — finding 3.
3. Host unit tests for the three engines, pinning the probe
   cases above — finding 8; this is what keeps 1–3 fixed.
4. Visible cap behaviour and a `reading_` bound — finding 4.
5. Route `,-.` to the kana table or delete the entries;
   collapse final `nn` — findings 5, 6.
6. One shared `insertAtCaret`/table-search in the seam
   header — finding 9.

## Gaps

Probe harness on an exact-base extract, not the shipped TU
in-tree and not a device: key tables, shift/caps interplay,
candidate-bar focus and rendering are the caller's ground
(already reviewed) and were read, not run. Which romaji
spellings users actually type (finding 1's `matcha`/`fa`
weight) is judgement, not telemetry. Table *content*
quality (candidate ordering, missing small-kana combos,
SKK coverage) belongs to the generated headers' own queue
entries; only reachability and engine behaviour are filed
here. Hangul automaton internals are `NanoOskHangul.h`'s
queue entry — only its use through this file was checked.
Tip assessed by diff (empty for this file), not re-probed.
