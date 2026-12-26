# Adversarial review: `nano/liba52/liba52/downmix.c` (vendored)

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (655 lines). Blob `b9ac1fde`
byte-identical at current linux-next tip `fe5b0e7a`, so findings stand
at tip. Evidence: full read plus `a52.h`/`a52_internal.h`, the caller
chain (`parse.c` `a52_frame`/`a52_block`, `NanoAc3.cpp`), and a host
probe compiling this file standalone (ASan+UBSan) enumerating every
request×input pair through `a52_downmix_init`/`a52_downmix_coeff` and
exercising `a52_downmix` directly. Deduped, cited not re-raised: the
parse.c review's vendored-pin/no-CVE/Android-only exposure, uninitialized
`clev`/`slev` feeding this file's divisions, the dead
`clev == LEVEL_3DB` float-equality at `:70`, and `-w` hiding warnings.
Reachability note: `NanoAc3` always requests
`A52_STEREO | A52_ADJUST_LEVEL`, so several findings are latent in the
vendored API rather than reachable from Nano today; each says which.

## Verdict

The matrix itself is coherent: for every valid acmod (0–7 plus the
Dolby-surround alias) and every requestable output, `a52_downmix_init`
selects an output that `a52_downmix_coeff` accepts (probe-enumerated,
no `-1`), the chanbias return bits match which channels the mix
helpers bias, and the `slev == 0` shortcuts are consistent with the
zeroed surround coefficients. The defects are at the edges the matrix
doesn't cover: one wrong offset, no failure path when the three
functions disagree, a history buffer whose channel layout is assumed
rather than recorded, and a stereo request that doesn't guarantee
stereo.

## Medium

### 1. `samples + 1027` typo: 3F1R→3F2R writes past the channel area
`a52_downmix` case `CONVERT(A52_3F1R, A52_3F2R)` (`:587-589`) does
`memcpy(samples + 1027, samples + 768, 256 * sizeof(sample_t))` —
1027 where every sibling uses a 256 multiple. Probe-verified: the
surround copy lands shifted by 3 samples (destination channel 5 starts
with 3 stale samples, then the surround delayed by 3), and the last 3
samples write at offsets 1280–1282, outside the 5-channel area
(0–1279) — into the LFE scratch `parse.c` uses at `samples + 1280`,
or, when the LFE shift (`samples += 256`) is active, into the IMDCT
history half at `samples + 1536`. Not reachable from Nano (stereo
request only); reachable by any future caller requesting 3F2R output
from a 3F1R stream, which `a52_downmix_init` happily selects. This is
exactly the class of bug the parse.c review's missing vendor pin
hides: nothing records whether 1027 is stock 0.7.4 or a local edit,
and no test links this file.

### 2. No failure path when init/coeff/downmix disagree
`a52_downmix_coeff` returns `-1` for 69 of 121 acmod×output pairs, but
its only caller stores the result as `chanbias` without checking
(`parse.c:765`): `-1` sets every chanbias bit, so every channel's
IMDCT bias is suppressed and decoding continues with coefficients
left at whatever the previous block wrote. `a52_downmix`/`a52_upmix`
have no `default` at all — an unmatched pair silently leaves stale
channels in place to be presented as output. Today init only
produces matched pairs for valid acmods (probe), so this is a latent
contract hole, but the contract is enforced nowhere: `input` is not
validated (`input & 7` indexes the table while `input == A52_DOLBY`
and `CONVERT(input & 7, …)` reinterpret `A52_CHANNEL1`/`A52_CHANNEL2`
as mono/stereo — probe: those inputs produce outputs coeff then
rejects), `acmod` is unmasked in coeff/downmix/upmix while `output`
is masked, and `*level` is dereferenced unchecked under
`A52_ADJUST_LEVEL`. One future caller passing flags through from
elsewhere turns a clean `-1` into wrong audio instead of an error.

### 3. IMDCT history layout is assumed, not recorded
`state->downmixed` is a bare boolean; the history half
(`samples + 1536`) carries no record of which acmod/output produced
its channel layout. `a52_block` calls `a52_upmix`/`a52_downmix` on
that history with the *current* frame's acmod/output (`parse.c:845`,
`:880`). When acmod changes between frames — legal mid-stream, and
exactly what a spliced/corrupt stream (no CRC, per parse.c review)
produces — the history is reinterpreted under the wrong layout:
e.g. a 2F2R frame downmixed to stereo leaves L/R history at
0/256; a following 3F frame's `a52_upmix(3F→STEREO)` copies
256→512 and zeroes 256, moving the right channel's overlap history
into the centre slot and silencing the right. Result is a channel-
swapped/garbled overlap-add for one block per transition — audible
glitch, not memory unsafety, and reachable from Nano's stereo path.
Recording the producing acmod/output beside `downmixed` (or zeroing
history on change) is the fix shape.

### 4. A stereo request does not guarantee stereo; Nano reads a stale right channel
The table row for `A52_STEREO` maps mono input to `A52_MONO` (`:42`),
and no row ever duplicates mono to stereo (`A52_DOLBY` request also
yields mono; the mono→Dolby duplication in coeff/downmix is
unreachable through init). That is liba52's documented
caller-must-check-flags contract — but `NanoAc3::decode` ignores the
returned `outFlags` and always interleaves `s[0..255]`/`s[256..511]`
as L/R. For a mono AC-3 stream (old films, commentary tracks) the
right channel is whatever the previous frame/block left at offset
256 — stale audio from a prior stream position, or zeroes only by
luck of `a52_init`. The seam fix is either Nano honouring the
returned flags (duplicate mono) or this file's table doing so;
today neither does. Reachable from Nano as-is.

## Low

- `table` in `a52_downmix_init` is a non-const `static` — writable
  by any bug elsewhere in the process, and a needless writable page;
  every other table in the vendored copy is const.
- Level-adjustment has no case for several init-produced pairs
  (e.g. CHANNEL→CHANNEL1/2, STEREO→DOLBY): `*level` passes through
  unadjusted. Consistent with upstream intent as far as can be told
  without the pin, but unverifiable for the same reason as finding 1.
- `mix21toS`/`mix22toS` add `bias` to both outputs while the
  surround is subtracted/added — correct for Dolby encoding, but the
  chanbias bits for the DOLBY cases (7/15/31) claim all channels
  biased, which the spectral-domain path relies on; the two paths'
  bias accounting is only consistent by this convention, documented
  nowhere.

## Checked / cleared

All valid-acmod init outputs are coeff-accepted with chanbias bits
matching the helpers' bias writes (probe-enumerated). All mix/move/
zero offsets are 256-multiples inside 0–1279 except finding 1.
`slev == 0` shortcuts match zeroed surround coefficients in every
case. Level factors are finite and positive for the legal
clev/slev table values; divisions are by `1 + clev`-shaped terms
that only the deduped uninitialized-state finding can make zero.
No allocation, no globals written, reentrant across distinct states.

## Refactors, in leverage order

1. Fix `1027`→`1024` and add the missing vendor pin (parse.c review
   refactor 3) so the next such typo is diffable against upstream.
2. Make the three functions agree loudly: validate `input`/`acmod`,
   check coeff's return in `parse.c`, add `default` arms that zero
   or fail rather than present stale channels.
3. Record history layout (acmod/output) beside `downmixed`; zero or
   correctly remap on change.
4. Honour returned flags at the `NanoAc3` seam (duplicate mono), or
   change the stereo row to duplicate — one place, tested with a
   mono frame.

## Gaps

Static review plus the enumeration/offset probes; no device run, no
Android build, no mono AC-3 sample decoded end-to-end (finding 4 is
by code reading of the table + `NanoAc3`). Whether `1027` is stock
0.7.4 was not byte-verified against the upstream tarball. Sibling
files `bit_allocate.c`, `imdct.c`, `bitstream.c` are separate queue
entries.
