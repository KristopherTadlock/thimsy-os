# Adversarial review: `linux/src/libthimsy-plane/src/core/menu_proto.c`

Reviewed at queue base `373eaef6` (421 lines). Byte-identical at current
linux-next tip `6ec58779c`; `menu_proto.h` at tip only adds the
`tp_server_ok` peer-uid helper (ROOT-ORDERS-1, used by `seqpacket.c`) and a
`grid` border-suffix comment, neither touching this file's logic. Review
only; no fixes.

Subject: the one protocol definition for overlay.sock and rescue.sock —
`tp_proto_parse`/`tp_rescue_parse`, the line writers for both directions,
`tp_proto_verb`, and the Follow Screen shared-samples ring
(`tp_sample_bytes/init/next_slot/commit/read`). Production callers: the hook
(`overlay_link.c` parse/verb/grid/target/hello, `rescue_link.c` parse,
`menu_kms.c` buffers/alloc/frozen/release/path/use and the rescue writers,
`sample.c` samples + ring writer, `shot.c` shot answer/fail). The
overlay→hook writers (`sample`, `turn`, `rotation`, `shot`) and
`tp_sample_read` have no production caller in the hook — they exist for the
tests and as the written copy of the rules Nano reimplements
(`DisplayOverlayPlane.cpp`, `RescueSocket.cpp`, `OverlayRgbFollow.cpp`,
license I5). Tests: `menu_test.c` (protocol, shot, samples, rescue),
`shell_test.c` (plays the overlay with its own copy of this file).

**Dedupe:** DisplayOverlayPlane #8 (no conformance harness between the two
parsers), #11 (hello/version not enforced), #12 (Nano-side
buffers/alloc/frozen geometry unchecked), #16 (free-text mirrors
unvalidated); menu_kms #1 (peer trust; tip's `tp_server_ok` narrows it),
#12 (`take_nano_buffers` doesn't match the `alloc` it answers), #13 (rescue
has no watchdog); menu_test #3 (wire constants are self-oracles), #6
(grammar/writer edges unpinned, incl. `tp_proto_alloc` with 0 or 9
modifiers), #8 (samples tear test, missing read edges). Cited below only
where this file extends them.

**Run evidence (VM, base extracts):** subject compiles clean
(`-std=c11 -Wall -Wextra -Werror -Wshadow`); `menu_test` built with
ASan+UBSan from the extracts passes 252/252. A probe harness (ASan+UBSan)
exercised parser acceptances/refusals, writer round-trips and truncation,
sample-ring edges, and 300k deterministic fuzz inputs (verb-biased) with no
crash, no out-of-range kind, and `text` always terminated. Findings below
marked probe-verified come from that harness. No device, socket, or KMS run.

## Verdict

The parser core is disciplined: exact word counts per verb, sign/overflow-
safe numbers, set/index/count bounds, one-line and 255-byte caps, careful
`alloc` comma handling, capped `shot` geometry, and a seqlock reader that
correctly refuses a seq-one-higher copy. The weaknesses are at the edges of
that discipline: geometry validation stops at "non-zero" for the
buffer-carrying verbs, the writers don't enforce the grammar the parser
enforces (and `tp_proto_alloc`'s truncation return is simply wrong), the
header's ASCII/one-space/decimal grammar is not what the code accepts, and
the sample ring's writer half trusts its caller completely while its reader
half validates everything.

## Medium

### M1. Buffer geometry is syntax-checked only: `buffers`/`alloc`/`frozen` accept any non-zero w/h/pitch, any format/modifier/offset
`tp_proto_parse:118-122` (buffers), `:169-190` (alloc), `:197-202` (frozen)
require only `w,h,pitch != 0`. Probe-verified acceptances:
`buffers 0 3 0 0 4294967295 4294967295 1 premult` (format 0, pitch 1 for a
4-billion-wide frame), modifier `0xffffffffffffffff`
(DRM_FORMAT_MOD_INVALID), `alloc … 4294967295 4294967295 premult
0,0,0xffffffffffffffff` (duplicate, linear and invalid modifiers in an AFBC
ask), `frozen 0 0 4294967295 4294967295 1 4294967295`. This extends
DisplayOverlayPlane #12 (the Nano mirror, where alloc dims drive a GBM
allocation attempt and frozen reaches EGL import) to the definition itself
and to the hook side: `take_nano_buffers` (`menu_kms.c:290-328`, menu_kms
#12) drops the existing set 0 *before* importing, then hands
`m->w/h/format/pitch/modifier` to `drmPrimeFDToHandle` +
`drmModeAddFB2WithModifiers`; a garbage-but-parseable `buffers` line
therefore destroys a working set and fails import, leaving no menu buffers
until the next connect/modeset re-asks. The kernel is the only validator,
and its refusal is already the destructive path. `shot` shows the intended
pattern in the same function (`:156-160`: w/h ≤ 16384, stride bounded and
≥ w·4) — though even there the caps compose badly: `shot 7 16384 16384
1048576` parses, a stride·h of 16 GiB for the downstream mmap (the fd-size
half is DisplayOverlayPlane #6; the parser could bound the product).
Capping w/h at parse (16384, as `shot` and RescueSocket's hello already do)
and rejecting format 0 / MOD_INVALID would close most of this in the one
place both ends copy from; pitch-vs-w·bpp needs care for AFBC, whose pitch
is not w·4.

### M2. Writers emit lines the parser (or the peer) rejects; normalization is inconsistent
The header states no preconditions for the writers (`menu_proto.h:186`), and
only some normalize: `tp_proto_target`, `tp_proto_shot_fail`,
`tp_proto_turn/rotation` and `tp_rescue_hello`'s rot coerce bad values to a
valid line, while the rest format whatever they are given. Probe-verified
unparseable output (reparse with this file's own parser): `tp_proto_alloc`
with `mod_count` 0 or −1 writes `alloc 0 3 0x34325241 480 640 premult \n`
(trailing space, no modifiers — menu_test #6 noted 0; −1 is the same hole),
with 9 modifiers silently writes 8 (also #6); `tp_proto_buffers(1, 9, 0, 0,
0, 0, 0, (tp_alpha_form)99)` writes `buffers 1 9 0x00000000 0x0 0 0 0
premult` (invalid alpha silently becomes premult via `tp_alpha_name`'s
default); `use 1`, `release -1`, `hello 1 -5`, `sample -1 0 1`,
`sample 999 999 1`, `samples 999`, `shot -1`, `shot 1 4294967295
4294967295 1`, `frozen 0x00000000 0x0 0 0 0 0` all fail reparse.
`tp_proto_path` doesn't sanitize `path_name` at all (only the reason goes
through `one_line`): a name containing `\n` produces a two-line packet the
peer rejects whole. The rescue writers similarly ignore the caps
RescueSocket actually enforces, which appear nowhere in `menu_proto.h`:
`tp_rescue_hello(20000, 20000, 90)` and `(0, 0, 0)` exceed/fail
`parseHello`'s 16384/non-zero rules, `tp_rescue_buffers(640, 480, 1)` fails
`parseBuffers`' stride ≥ w·4, `tp_rescue_presented(5)` is out of range.
Production callers mostly pass already-validated values (enum path names,
kernel dumb-buffer geometry, mode sizes, `afbc_count` ≤ 8 by construction),
so this is an API-contract hole rather than a live failure — but the
contract is the point of this file: a writer that cannot represent its
arguments should say so (return ≤ 0) instead of emitting a line the other
end drops, after which e.g. an `alloc` silently never happens and
`set0_sent` is already latched (menu_kms #3's shape).

### M3. `tp_proto_alloc`'s truncation return is neither bytes written nor bytes needed
`tp_proto_alloc:246-257` accumulates snprintf would-be lengths, but returns
early once the running total reaches `cap`, without counting the remaining
modifiers or the newline — breaking the header's "returns the length
written (snprintf's)". Probe-verified for an 8-modifier line whose full
length is 69: cap 0/10/20/30 → 37, cap 40 → 40, cap 50 → 52, cap 60 → 60.
A caller using the documented snprintf contract (retry with `ret + 1`)
would retry with a still-too-small buffer and truncate again, this time
believing it fit. No production caller is bitten today (all pass
`TP_PROTO_LINE_MAX`, the longest alloc line is ~206 bytes, and the return is
ignored), and menu_test #6 already noted return lengths are never asserted;
this is the concrete bug behind that gap. The other writers are single
snprintfs and honour the contract.

## Medium-low / low

- **The documented grammar is not the accepted grammar.**
  `menu_proto.h:8-12` promises ASCII, words separated by one space, decimal
  numbers except fourcc/modifier hex. Probe-verified acceptances:
  `frame 0x2`, `frame 02`, leading/multiple/trailing spaces, and — via
  `strtoull`'s whitespace skipping in `word_u64:41-54` — `frame \t1`,
  `frame \v1`, `frame \f1`, `frame \r1` (a carriage return *inside* the
  message, past `line_words`' interior-`\n`/`\0` check), plus trailing NUL
  padding (`show\0\0\0`). Octal is live: a zero-padded decimal field would
  silently misread (`sample 010 …` is n=8, not 10; `frame 010` is refused
  only because 8 is out of range). Free text (`path`/`shader`/`grid`)
  carries control bytes verbatim (ESC/BEL probe-verified; interior `\r` in
  `shader ok\rjunk`), which is DisplayOverlayPlane #16 at the Nano mirrors;
  on the hook side the text is unused (wrong-direction kinds fall to the
  heartbeat default in `menu_kms.c:1082-1083`). The Nano mirror accepts the
  same numbers, RescueSocket is decimal-only, and whether `0b1` parses
  depends on the libc in the game process (rejected by this VM's glibc;
  C23 strtoull accepts it) — three grammars where the header claims one.
  Menu_test #6 listed hex/spaces as unpinned; the strtoull-whitespace and
  octal paths are the sharper end. Trusted-peer, version-skew severity.
- **Sample-ring writer half is unguarded; reader half validates
  everything.** `tp_sample_init/next_slot/commit:331-351` check neither
  NULL, nor n range, nor state. Probe-verified: `tp_sample_init(map, -1)`
  then `tp_sample_next_slot` returns map−34,359,738,300 (the `uint32_t` n
  in `slot_of`); `init(map, 257)` puts the next slot 264,260 bytes out,
  past any map `tp_sample_bytes` would size; commit without filling, and
  double-commit, publish a zero/stale slot as a fresh seq (reader returns
  seq 1, then 2, over untouched bytes). `tp_sample_read:353-377` by
  contrast range-checks the header n, size, magic and out-cap, so an
  invalid writer header is refused rather than misread. Production is safe
  by caller discipline (`sample.c` gates on `tp_sample_bytes(n) != 0`,
  commits only after a successful shade sample, all under `tp_g.lock` on
  one thread; the map is a fresh zeroed memfd, so init's documented
  zeroed-map precondition holds and its not clearing the header tail/slots
  never shows). The asymmetry is the finding: the precondition lives in
  `sample.c`, not in the API that owns the layout. Relatedly, nothing
  asserts `__atomic` on the seq word is lock-free, which cross-process
  correctness silently assumes (true on aarch64/x86, unchecked in code).
- **Failure leaves partial fields; only `kind` is promised clean.**
  Probe-verified: a 9-modifier `alloc` is refused with `mod_count == 8`
  and mods filled, `use 6` with `first == 6`, a bad-alpha `buffers` with
  dims set. The header promises only `kind == TP_MSG_UNKNOWN`
  (`menu_proto.h:181-183`) and both production callers ignore `m` on
  refusal, so this is a trap for the next caller, not a live bug — the
  Nano mirror was specifically cleared for no partial writes
  (DisplayOverlayPlane checked/cleared), so the two parsers already differ
  here.
- **Length boundary and silent truncation.** A 255-byte line parses, a
  256-byte line is refused even when the 256th byte is the newline
  (content 255), against the header's "at most TP_PROTO_LINE_MAX bytes".
  No production line gets near it (longest writers: grid 253, path 250,
  alloc ~206, shader ~199), and the grid/path writers truncate state/reason
  silently at 247/239 chars with no marker — again unreachable from
  today's producers (grid state buffer is 160, path reason 128). Noted so
  the next producer knows the ceiling is lower and quieter than documented.
- **`tp_proto_verb` disagrees with the parser on what ends a word.** It
  stops only at space/newline (`:379-387`), so `shader\rx` and `path\ta`
  extract as whole verbs that match no kept verb in `overlay_link.c`'s
  `keep_locked`. Kept lines are generated internally with single spaces, so
  nothing production-shaped is lost; it is one more place the grammar is
  defined slightly differently.

## Checked and cleared

- Exact word counts for every fixed verb; the 12-word split cap cannot
  smuggle extra arguments (largest fixed verb is 9 words, so >12 still
  mismatches), while `path`/`shader`/`grid` read their text from the line,
  not the capped word list, so long reasons survive whole.
- Numbers: sign rejected before strtoull, errno/endptr checked, u32/int
  range-checked before narrowing, word length capped at 31; `shot`'s
  `w * 4u` cannot overflow because the w ≤ 16384 test short-circuits first.
- Set/index bounds: `set_ok` confines sets to {0,3}×1..3, frame/release
  idx ≤ 5, rescue frame idx ≤ 1, sample n/fps/prefx, turn/rotation quarter
  turns, shot id, hello version/pid ranges all enforced.
- `alloc` modifier list: leading/double/trailing commas and a 9th modifier
  refused; empty list impossible to parse.
- One line per message: interior `\n`/`\0` refused, trailing `\n`/`\r`/`\0`
  stripped, empty and ≥256-byte lines refused; unknown verbs refused as
  `TP_MSG_UNKNOWN` (callers heartbeat on them deliberately).
- Fd-count expectations are the callers', and they hold: `buffers` requires
  nfds == n, shot/sample surplus fds are closed in `overlay_link.c`, all
  other kinds' fds are closed in `tp_menu_on_message_locked`.
- Sample seqlock: slot alternation, seq-0-means-none, wrap skipping 0
  (0xffffffff → 2, landing in the slot `next_slot` wrote), reader retry on
  overtake and refusal of out-of-range header n / short map / short out —
  all as documented; `tp_sample_bytes` bounds n to 8..256.
- Writers with valid inputs round-trip through the parser (menu_test's
  golden strings plus probe round-trips); `one_line` keeps path/grid
  reasons single-line; target/shot-fail/turn/rescue-rot normalization is
  total.

## Gaps

No device, socket, KMS, GBM/EGL or Nano-side run: whether the kernel
refuses the M1 geometries (and what state that leaves), Mesa's handling of
the frozen/alloc values, and bionic-vs-glibc number grammar are taken from
code, not measured. The 300k fuzz is a smoke pass, not coverage-guided.
Dedupe by prior report text; tip caller changes beyond
`seqpacket.c`/`menu_test.c` were diffed by stat, not re-read.
