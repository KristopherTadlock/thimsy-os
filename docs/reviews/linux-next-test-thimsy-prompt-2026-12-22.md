# Adversarial review: `tests/unit/test_thimsy_prompt.py`

Queue base `373eaef6` (664 lines, 19 tests in three classes: `Java`,
`Fit`, `Patch`). Byte-identical at current `linux-next` tip
`fe5b0e7a`, so every finding stands at tip. Review only; no fixes.

Evidence: full read of the file, its fixtures
(`tests/fixtures/nano_prompt/PromptCheck.java`, `fit.cpp`), the helpers
it leans on (`tests/util.py` `java_tools`/`thimsy_patch`,
`test_text_fit` font chain), and the CI workflow at base. The suite
was run from a base extract on this VM: 13 `Patch` tests pass, 6 skip
(3 `Java` — no JDK here; 3 `Fit` — no AOSP fonts). One mutation probe
against a copy of the patch series (finding 4). No device/AOSP build.

Deduped against PR #160: the NanoMenuPrompt review's ownership/
handoff findings and the same-uid property-channel line are cited, not
re-raised; this file is the test that is supposed to pin that
behaviour, so what follows is where the pinning is weaker than it
looks. The text-fit review's font-chain findings likewise.

Verdict: the strongest idea in the queue's test files — compile the
patch's Java policy/codec/guard and Nano's C++ parser and check each
side reads what the other writes, plus exact grant-site and SELinux
inventories. The weakness is that a third of it never runs where it
gates, and the text scans pin the *shape* of lines rather than the
behaviour they name.

## Medium-high

1. **The whole `Fit` class skips in CI, including the test that needs
   no fonts.** `Fit.setUp` skips unless every font in
   `textfit.FONTS` exists under `$AOSP` (`:198-200`), and those paths
   are AOSP-tree paths (`external/roboto-fonts/…`, noto CJK/Arabic/
   Thai). CI (`host-tests.yml`) checks out only this repo plus the
   composed Nano base and never sets `AOSP`, so all three `Fit` tests
   skip there — verified shape on this VM (6 skipped of 19).
   `test_every_language_translates_them` is pure patch-text (21
   languages, non-empty, `%` counts) and `test_the_prompt_uses_them`
   likewise; both are held hostage to the font gate, so a missing or
   untranslated pop-up string — for a consent dialog — is green in
   CI. Only a developer machine with a full AOSP tree runs them.

## Medium

2. **`Java` skips silently, with no floor.** If no JDK ≥11 is found
   (`java_tools`), all three tests skip (`:102-104`) and the run is
   green: the fresh-press rule, timeouts-deny, lost-Nano and
   merge/queue policy checks in `PromptCheck` vanish without a
   signal. CI's runner image currently ships a JDK, so this is a
   latent rather than live hole — but nothing asserts the checks ran
   (no skip-count floor anywhere in the file), the same pattern
   filed against several suites in this queue. `CHECKS` (`:38-41`)
   is also hand-copied from `PromptCheck`'s `run(...)` names; the
   `ALL PASSED`/`FAIL` assertions mitigate, but deleting a check
   from both places is invisible.

3. **The cross-language reply check asserts parseability, not
   meaning.** `test_java_reads_what_nano_writes` scrapes reply
   literals out of `NanoPrompt_test.cpp` (floor: ≥4, `:118`) and
   asserts only that Java's parse output is not `"-"` (`:122-123`).
   A codec that swapped allowed/always, dropped the nonce, or
   misread the id would pass every scraped literal. The ready line
   next to it is asserted exactly (`:127-128`), which shows the
   stronger assertion was available. The reverse direction is
   exact but partial: only `adb_wifi` and `usb_permission` request
   JSON are Nano-parsed (`:136-148`); `adb_usb`, `battery_saver`
   and `brightness` requests — three of the five types in the
   hand-copied list at `:125` — never round-trip, so a field rename
   on either side of those is green.

4. **The grant inventory is a line-shape scan, and line shape is
   evadable.** `test_only_system_server_callbacks_grant` regexes
   added lines for `name(` (`:348-356`). Probe-verified: adding a
   second `allowDebugging` call split across two added lines
   (`allowDebugging` / `(always, key);`) to the patch copy leaves
   the test green — the exact call list it asserts (`:357-360`)
   never sees it. A space before the paren or a method reference
   evades the same way. This is the test standing guard over "only
   callbacks grant, only on Allow" for adb/USB/Battery Saver, so
   its blind spot is the security property, not cosmetics. The
   SELinux setter scan (`:588-596`) has the same shape
   (`set_prop(` at line start, added lines only), though the
   `neverallow` lines asserted at `:582-585` backstop the set side.
   Nothing scans the *get* side: an added `get_prop` letting another
   domain read `gammaos_prompt_reply_prop` (which carries the allow
   nonce) would pass `test_selinux_types` untouched.

5. **`post()` ordering assertions compare across hunks.**
   `post()` concatenates a section's context and `+` lines
   (`:296-300`), so `assertLess(post.index(A), post.index(B))`
   (`:323`, `:405-411`, `:449-456`, `:520-526`) compares first
   occurrences in hunk-concatenation order, not program order: A in
   an earlier hunk than B satisfies the assertion even if the real
   file runs B first, and a context-line copy of A anywhere above
   satisfies it regardless of the added code. Several of these pin
   security orderings (ask recorded before request, detach removes
   asks in the same lock hold, hide before `checkNotNull`), so the
   assertion is weaker than the comment above it.

6. **`Fit`'s cases are hand-built rows, not `renderPrompt`'s.**
   `test_it_fits` constructs TITLE/ROW/CHECK/DENY/ALLOW/FOOT sets
   itself (`:232-269`), including hand-splitting the fingerprint
   `fp[:23]`/`fp[24:]` and giving the schedule case the Battery
   Saver body row. If `renderPrompt` adds a row, changes a split,
   or drops the checkbox, the fit cases still pass against the
   layout the test author remembered. Combined with finding 1,
   the fit guarantee is: unrun in CI, and approximate where run.
   `test_the_prompt_uses_them` similarly only requires each key to
   appear as a literal somewhere in `NanoMenuPrompt.cpp`'s added
   lines (`:210-213`), not in the render path that shows it.

## Low-medium

7. Exact-count assertions (`adb.count(...) == 2`, 21 languages,
   `bp.count('"NanoPrompt.cpp",') == 2`, backup null-checks ×3)
   pin today's patch shape rather than the property; each will
   fail on a correct refactor and invite a count bump without
   re-examination. The converse gaps: `test_android_mode_…` checks
   `persist.` absence only in `NanoProcessGuard.java` (`:325`), and
   the config.xml scan only files ending
   `core/res/res/values/config.xml` (`:317-320`).

8. Translation checks count `%`/`%d` occurrences (`:206-207`) but
   not placeholder position or type beyond that; a translation
   moving `%d` into a different clause passes. (Also gated by
   finding 1.)

## Cleared

- `test_checks_pass` requires every named `PASS`, no `FAIL`
  anywhere, and a trailing `ALL PASSED` — a crashing or truncated
  `PromptCheck` cannot pass.
- The grant/SELinux inventories are exact-equality on what they do
  see (files, call lines, setter sets), not subset checks.
- `build_driver` compiles the patch's actual `NanoPrompt.cpp`/
  `NanoJson.cpp`/`NanoTextWrap.cpp` with `-Werror`, and the parse
  assertions that exist are exact-output, including bidi/quote/
  newline cleaning of untrusted SSID/label text.
- Temp dirs are cleaned up even on compile failure
  (`addCleanup` before the build, `:165`).
