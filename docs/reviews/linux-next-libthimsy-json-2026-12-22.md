# Adversarial review: `libthimsy/src/json.cpp` (586 lines)

Queue base `373eaef6`; byte-identical at linux-next tip `14b93135`
(diff checked locally, tip verified by `ls-remote`), so all findings
stand at tip. Review only — no fixes, no merges.

Deduped against the `thimsy-prop.cpp` review (unbounded whole-file
read of `install.json`/`device.json` feeding this parser), the
`VolumePolicy.cpp` review (unvalidated ext4 label bytes reaching
`volumes.json` — finding 4 is the writer-side root of that, not a
re-file), the `NanoPrompt.cpp` review (duplicate keys first-wins in
Nano's parser), and the `DisplayOverlayPlane.cpp` review (launch.json
substring scrape beside a real parser). `nano/NanoJson.cpp` itself is
still in the queue; finding 1 is about the join between the two DOMs,
not its internals.

Evidence: static review of the file, its header, `json_test.cpp`
(9/9 passed from a base extract under ASan/UBSan with the gtest
stand-in), callers in session/padd/stage/btagent/eq/thimsy-prop, and
`nano/NanoJson.{h,cpp}` for the comparison. Behaviour claims below
are probe-verified from a base extract (ASan/UBSan, plus a 20,000-case
random-double round-trip at `-O2`) unless stated as read-only.

## Verdict

As a standalone strict parser this is good work: RFC grammar exactly
(no comments/trailing commas/leading zeros/control characters),
invalid/overlong/surrogate UTF-8 refused, lone surrogates refused,
duplicate keys refused (including escaped spellings of the same key),
int64-exact integers with a clean fall-back to double, depth capped,
error positions, member order preserved, failure leaves `*out`
untouched, and a writer whose doubles round-trip bit-exactly
(verified over 20,000 random bit patterns, denormals included) in
the classic locale. The weaknesses are everything around that core:
it is a second JSON DOM whose semantics diverge from Nano's on files
both sides read and write, it has no resource bounds of its own, and
its mutation/writer edges silently lose or corrupt data instead of
refusing.

## Medium-high

1. **Two JSON DOMs, divergent semantics, shared files.** Nano writes
   `/run/thimsy/launch.json` with `njson` and the session/stage read
   it with this parser; the session writes `volumes.json` with this
   writer and Nano reads it with `njson`; `device.json`,
   `install.json` and emulator definitions cross the same seam.
   The two disagree on what a document *is*:
   - duplicate keys: refused whole-document here (`:282-285`),
     accepted by Nano with first-wins lookup and both copies kept
     on serialise;
   - lone `\u` surrogates: refused here (`:351-365`), replaced with
     U+FFFD and the document kept there;
   - raw control characters and invalid UTF-8 in strings: refused
     here (`:337`, `:374-380`), passed through byte-for-byte there;
   - numbers: int64-exact here, `1e999` refused (`:440-445`);
     double-only there, `1e999` becomes infinity and serialises
     back as `null`, integers above 2^53 lose digits, and its
     writer emits only `%.6g` for non-integers;
   - depth: both claim 256, counted differently — 257 nested empty
     arrays parse here (probe-verified; the check is `depth >
     kMaxDepth` on entry, `:205`, and scalars consume a level, so
     256 arrays around a scalar is the scalar limit), 256 there;
   - `set` on a non-object: promotes-and-discards there, silently
     invisible here (finding 3).
   So a file Nano happily reads and rewrites can be rejected
   whole-document by the root session (launch refused, volumes
   empty), and a value can change meaning crossing in either
   direction, with no conformance corpus pinning the intersection.
   This TU also cannot simply be shared into Nano as-is: Nano
   builds `-ffast-math`, under which `std::isfinite` (`:544`) and
   the `num_ == o.num_` equality may fold — the exact hazard
   `NanoJson.h` documents and bit-tests around. One shared core
   (strictness as options, bit-level non-finite test, exception
   policy stated) with a cross-parser corpus over the shared files
   is the fix shape; until then every new shared JSON file needs
   its dialect chosen deliberately.

2. **No resource bounds in the parser, quadratic object handling,
   112-byte values, exceptions out.** Depth is the only cap. There
   is no input-size, node-count, key-count or string-length limit
   in `parse`, and several callers hand it whole files read without
   a cap (deduped for thimsy-prop; session `device.json`,
   `volumes.json`, launch definitions and padd profiles take the
   same shape). Even with a capped input the costs are attacker-
   shaped: duplicate-key detection is a linear `find` per key
   (`:282`), so parsing an object is O(keys²) — probe: 16,000 keys
   in 165 KB took ~0.34 s at `-O2`, scaling quadratically, in
   whatever thread the root session/padd parses on; `set`/`find`
   building is the same quadratic. Each array element is a
   112-byte `Value` (144-byte `Member`), so `[0,0,…]` amplifies
   input ~56× before string storage. And failure is by exception:
   `bad_alloc`/`length_error` propagate out of `parse`/`write`
   (no `noexcept`, no error channel for it) into callers that
   mostly do not catch — thimsy-prop at boot, padd, stage — so an
   oversized-but-valid document is a terminate, not a refusal.
   Nano's parser is explicitly exception-free; this one never
   states its policy. Bounds belong in the parser (bytes/nodes/
   keys, or a `ParseOptions`), duplicate detection wants a hash
   set above a small threshold, and the exception policy wants
   writing down per consumer.

## Medium

3. **Wrong-type mutation silently loses data, and `set` can create
   invisible members.** `push` on anything but null/array drops the
   value (`:109-112`); `set` on a string/array/number/bool appends
   to `obj_` without changing `type_` (`:129-140`), so the member
   exists in storage but `members()`, `find()`, `size()` and
   `write()` all deny it — probe-verified: `"hi".set("k",1)` still
   writes `"hi"`, `[].set("k",1)` writes `[]`, `{}.push(1)` writes
   `{}`. The header only promises null promotion; every other
   combination is a silent no-op that returns a reference to the
   invisible member as if it worked. A caller that builds into a
   value it *believed* was an object (e.g. a parsed field of the
   wrong type, defaulted) loses the write with no signal. Refuse
   loudly (assert/`bool` return) or promote like Nano's `set`;
   either is defensible, silent invisibility is not.

4. **The default writer emits invalid JSON for non-UTF-8 strings,
   and the sanitising mode has no production caller.** With
   `asciiOnly=false` (the default, and what both production
   writers use — session `volumes.json`, Launch `parkedJson`),
   bytes ≥ 0x80 are copied raw (`:495-496`) without validation, so
   a string holding arbitrary bytes (a ROM path, a filesystem
   label — the VolumePolicy instance is already filed) produces
   output this same parser then refuses as invalid UTF-8
   (probe-verified round-trip failure). The header documents
   "strings are expected to be UTF-8", but the type is
   `std::string` fed from paths and probed metadata, and the one
   mode that sanitises (`asciiOnly`, U+FFFD per invalid byte) is
   used only in tests. Decoding in both modes — copy valid
   sequences, replace invalid bytes — keeps valid UTF-8 output
   byte-identical and makes `write` total: its output always
   parses. Keys have the same hole.

5. **Number identity is three different answers.** (a) Equality
   compares the double shadows, so distinct integers compare
   equal: `9223372036854775807 == 9223372036854775808.0` and
   `9007199254740993 == 9007199254740992.0` are both true
   (probe-verified, `:149-152`) — `1 == 1.0` is intended and
   tested, but the precision cliff above 2^53 is not stated.
   (b) The integral constructor accepts `uint64_t` and wraps:
   `Value(UINT64_MAX)` writes `-1` (header template, no range
   check); `char` also becomes a number (`Value('A')` → `65`).
   Callers already cast `size_bytes` to `int64_t` by hand, which
   is the same wrap one step earlier. (c) A double that is
   integral writes without a fraction (`1.0` → `1`, `1e15` →
   `1e+15`), so it re-parses as `isInt`, while `asInt()` on the
   original `1e2`/`100.0` returns the default — the int/double
   distinction the type works to keep is not stable across its
   own round trip, and `-0.0` writes `-0` and re-parses as int 0.
   Equality masking all of this in the round-trip test is why it
   is invisible there.

6. **A UTF-8 BOM rejects the whole document.** `EF BB BF` at the
   start is "unexpected character" at line 1 column 1
   (probe-verified). RFC 8259 §8.1 allows parsers to ignore a
   BOM, and the files this reads are exactly the hand-edited /
   Windows-written kind (`install.json` from the installer,
   `device.json`, hotkey profiles) where a BOM is the most common
   accidental prefix. Whole-document refusal of an otherwise valid
   device/install file — with the session then running on defaults
   — is a steep price for three bytes; skipping one leading BOM
   (and only there) is the usual interop choice. Nano's parser
   rejects it too, so at least this divergence is shared.

## Medium-low

7. **Recursion and option bounds are the caller's problem, unstated.**
   The parser caps depth, but a programmatically built `Value`
   has no cap and `write`/`operator==`/copy/destruction recurse
   per level — probe: a 100,000-deep array segfaults in `write`.
   `WriteOptions.indent` is unchecked: negative silently means
   compact, and `indent * depth` is `int` arithmetic (`:522`), so
   a large indent is signed-overflow UB before it is a huge
   allocation. `parse(text, nullptr)` and `v[nullptr]` (via the
   `const char*` overload constructing a `string_view`) are
   crashes where Nano's `parse` null-checks `out`. None is
   reachable from today's constant-option callers; all are
   contract the header does not state.

8. **Error positions are byte columns, and `err` is stale on
   success.** Column counts bytes (a tab is 1, a 2-byte character
   is 2), and several errors point at the token start rather than
   the offending byte (bad hex digit reports the escape start).
   `parse` success leaves `*err` untouched, so a reused error
   string keeps the previous failure's text. Diagnostics only,
   but these strings are what lands in session logs for a refused
   `device.json`/`launch.json`.

## Checked / cleared

- Grammar strictness as advertised: trailing commas, comments,
  single quotes, leading zeros, `+1`, `.5`, `1.`, `1e`, raw
  control characters, invalid/overlong/surrogate UTF-8, lone
  surrogates both ways, duplicate keys including `\u`-escaped
  spellings — all refused, positions sane (test suite + probes).
- Integer boundaries exact: `INT64_MAX`/`INT64_MIN` parse as int,
  one past either end falls back to double; the negative-
  accumulation overflow check is correct.
- Underflow is accepted to zero/denormal (`1e-999` → 0, `5e-324`
  exact); overflow `1e309` refused rather than infinity — a
  defensible, documented-in-code choice.
- Writer: escapes exact (including DEL), surrogate pairs under
  `asciiOnly`, non-finite → `null`, pretty/compact shapes exact,
  member order preserved, `set` replaces in place keeping order.
- Double formatting round-trips bit-exactly (20,000 random finite
  doubles, denormals, `0.1+0.2`); classic locale both directions,
  so a comma-decimal host locale cannot corrupt output.
- Failure leaves `*out` unchanged (tested); typed reads fall back
  to defaults without throwing; out-of-range/missing lookups
  return a shared null; static empties are thread-safe.

## Refactors, leverage order

1. **One JSON core for Nano and libthimsy** (finding 1): shared
   parser/DOM, strictness and exception policy as options,
   bit-level non-finite test for `-ffast-math`, and a conformance
   corpus run through both configurations over the shared files
   (launch/volumes/device/install/definitions).
2. **Parser bounds + stated exception policy** (finding 2):
   byte/node/key limits in `parse` (or options), hash-based
   duplicate detection past a threshold, `bad_alloc` either
   caught into the error channel or documented per consumer.
3. **Total writer** (finding 4): validate-and-replace invalid
   UTF-8 in both modes so `write` output always re-parses;
   production writers stop depending on caller-side sanitising.
4. **Mutation honesty** (finding 3): `push`/`set` on the wrong
   type refuse visibly or promote — never invisible members.
5. **Number contract** (finding 5): exact int/double equality
   above 2^53 (or documented cliff), `uint64_t` range-checked or
   excluded, `char` excluded, int-ness stable across round trip
   or documented as not.
6. **Interop + contract hardening** (findings 6-8): skip one
   leading BOM, cap/clamp `indent`, null-check `out`/key, state
   the built-depth recursion limit, clear `err` on success.

## Gaps

Static review plus base-extract probes and the 9-test suite; no
device/session/padd run, no fuzzing (Nano has a json fuzzer for its
parser; this one has none in tree), timing from one x86_64 host at
`-O2` (quadratic shape is the claim, not the constant), caller caps
assessed from the parse call sites rather than every read path, and
`-ffast-math` folding of `isfinite` taken from NanoJson's documented
hazard, not re-measured under Nano's flags. Extract cleaned up.
