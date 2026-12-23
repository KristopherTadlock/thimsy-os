# Adversarial review: `nano/liba52/liba52/parse.c` (vendored)

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (901 lines). Byte-identical at current
linux-next `b7f38abd` and on PR #164 (`af0ddc04`), so findings stand at
tip and survive #164. Evidence: full read plus `a52_internal.h`,
`bitstream.{c,h}`, the sole caller chain (`NanoAc3.cpp`, reached from
`NanoTsDemux.cpp`, `NanoAviDemux.cpp`, and `NanoAudio.cpp`'s extractor
path), build wiring (`nano/Android.bp`, `nano/cmake/features.d/ac3.cmake`),
and a host probe: the vendored sources compiled standalone
(ASan+UBSan) and fed crafted 128-byte frames (findings 1–2). No test in
the tree links liba52 or `NanoAc3`; the host Makefile explicitly excludes
it and the media tests cover the Linux FFmpeg path instead.
Deduped, cited not re-raised: NanoTsDemux's E-AC-3-routed-to-liba52 and
unbounded ES-accumulator findings (this file is where those bytes land);
Android.bp's whole-binary `-ffast-math`.

## Vendored state

Claimed pin is a52dec **0.7.4** (2002) in `nano/NOTICE`,
`nano/Android.bp:351`, and `NanoAc3.cpp:1`, GPL-2.0+. There is no hash,
tarball reference, or local-modification record: the tree entered in one
import commit (`d3f13e8e`) and `parse.c` has not changed since. The only
clearly local piece is the minimal `liba52/include/config.h` (float
samples, pure-C IMDCT, no memalign, generic CPU); `parse.c` itself reads
as stock 0.7.4, but that could not be byte-verified against the upstream
tarball here. Upstream has since moved to the Adélie Linux fork's 0.8.0;
this copy predates it by two decades. A web search found **no CVE or
distro advisory for liba52/a52dec 0.7.4** — the reachable defects below
are un-CVE'd, not known-fixed-elsewhere. Exposure is Android-only in
practice: Linux never links liba52 (`NANO_WITH_AC3=OFF`, FFmpeg's decoder
behind the same `NanoAc3` seam, `ac3.cmake` refuses both together), so
on linux-next this is the Android firmware's AC-3 path for `.ts`/AVI/MKV/
VOB audio in the Nano process, fed bytes from files and live streams the
user did not author.

## Verdict

The 2002 parser's *field* validation is better than its reputation:
exponent, delta-bit-allocation, coupling-band, and rematrix bounds all
hold when state is freshly parsed (see Cleared). What it never had is a
frame boundary or an initialized state: the bit reader has no end
pointer, so a crafted frame reads heap past its end as a matter of
course, and `a52_init` leaves most of the state uninitialized for the
reuse fields the first block may legally-or-craftily reference. Both are
reachable from one crafted AC-3 frame through `NanoAc3::decode`, which
validates only sync, frame length, and availability of that many bytes.

## High

### 1. No frame boundary: the bit reader reads past the end of the frame
Neither `a52_frame` (`:131`) nor `a52_block` (`:522`) receives the frame
length `a52_syncinfo` computed, and the bitstream state
(`a52_internal.h:69-72`) has no end pointer — `bitstream_fill_current`
(`bitstream.c:48`) dereferences `buffer_start++` unconditionally.
Consumption is attacker-controlled well past any real frame: `addbsi`
skips up to 64 bytes in the header (`:192-199`), each block's `skipl`
skips up to 511 (`:744-748`), and mantissa reads in `coeff_get` (`:403`)
are bounded only by bit allocation, not by bytes remaining. Probe: a
crafted 128-byte frame (smallest legal size, syncinfo-accepted) in an
exactly-sized heap buffer gives ASan `heap-buffer-overflow READ of
size 4 … bitstream.c:48 ← coeff_get parse.c:403`, 0 bytes after the
region, on the first block. In production the frame sits inside
`mAc3Buf`/an extractor buffer, so the read usually lands in adjacent
heap and the bytes are decoded into audible samples; at an allocation
or page end it is a crash in Nano. The same reader also starts before
the buffer: `a52_bitstream_set_ptr` aligns down and reads the word
containing `buf - align` (`bitstream.c:38-41`, sibling file, same
contract). A length-aware bitstream that fails the block on overrun —
or, minimally, CRC validation plus a padded copy — is the fix shape;
padding alone still decodes heap bytes into audio.

### 2. `a52_init` leaves the reuse state uninitialized; first-block reuse is UB
`a52_init` (`:54-76`) zeroes only `samples`, `downmixed`, and
`lfsr_state`. Everything the format's reuse mechanisms read is
`malloc` garbage until a block happens to write it: `chincpl`,
`cplstrtmant/cplendmant/cplbndstrc/ncplbnd`, `rematflg`, `endmant[5]`,
all `exp`/`bap` arrays, `csnroffst`, `bai`, `ba[].bai`, `cplfleak/
cplsleak`, `clev/slev`. A first block with `chexpstr == EXP_REUSE`
(`:641-642` skips exponent parsing) goes straight to `coeff_get` with
garbage `endmant`, `exp`, and `bap`; `cplstre=0` (`:570`) leaves garbage
`chincpl` to gate the coupling path; `rematstr=0` leaves garbage
`rematflg`. Probe (heap perturbed so the garbage is deterministic):
UBSan reports `parse.c:403: shift exponent 82` (garbage `bap` in
`16 - bapi`) and `parse.c:404: index 190 out of bounds for
'sample_t [25]'` (`factor[exp[i]]`), i.e. stack OOB read driven by
uninitialized heap. The same hole reopens without crafting the first
frame: channel count growing between frames (stereo → 5.1) reuses
never-written per-channel state, and a block that returns 1 midway
(`:588`, `:606`, `:664`, …) leaves half-updated state the next frame
inherits — `NanoAc3::reset()` is a no-op whose comment ("per-frame
stateless across our use", `NanoAc3.cpp:29`) is false for exactly these
fields. `calloc` plus per-field validity (reuse only what this state
has parsed, reset on acmod change) closes it.

## Medium-high

1. **No CRC, and syncinfo validates shape only.** `a52_syncinfo`
   (`:86-129`) checks syncword, `bsid < 12`, and `frmsizecod < 38`;
   neither CRC-1 nor CRC-2 is ever checked anywhere in the file, so
   corrupt or spliced frames that a conforming decoder would reject are
   decoded — which is also what makes findings 1–2 trivially reachable
   (no valid checksum needed). `NanoAc3` resyncs byte-by-byte on
   syncinfo failure, so any `0x0b77` inside garbage becomes a decode
   attempt. (E-AC-3 being routed here and rejected by the `bsid` check
   is the deduped NanoTsDemux finding.)
2. **The vendor pin is a claim, not a pin.** Version strings in three
   places, no hash, no upstream URL beyond the 2002 header comment, no
   record of local changes, and `-w`/`-Wno-error` in both build systems
   (`Android.bp:368-380`, `ac3.cmake:42`) so compiler warnings in this
   code are invisible by construction. There is no procedure by which a
   future reader can tell whether a line is stock 0.7.4, a GammaOS edit,
   or a Thimsy edit — the exact precondition for a silent divergence
   from any upstream fix, in a decoder that is two decades behind the
   maintained fork.

## Medium

- **API contracts are implicit and unchecked.** `a52_frame` indexes
  `halfrate[buf[5] >> 3]` (`:140`) and trusts `acmod` without the
  `bsid`/`frmsizecod` validation only `a52_syncinfo` performs — safe
  solely because the one caller always syncinfos first. `a52_free(NULL)`
  dereferences null (`:897-901`); `a52_samples(NULL)` likewise. The
  caller guards both today.
- **`clev`/`slev` go stale across acmod changes** (`:150-155` writes
  them only when the new acmod has centre/surround); combined with the
  sibling `downmix.c:70` float-equality check `clev == LEVEL_3DB`,
  which clang proves always false for `float` samples, the
  3F→Dolby output selection is dead code and level adjustment uses
  whatever a previous frame left.
- **Error returns don't roll back.** `a52_frame` failing in
  `a52_downmix_init` (`:160-162`) has already overwritten
  `fscod/halfrate/acmod`; block failures leave the partial state of
  finding 2. The caller skips the frame and continues with the same
  state, so one bad frame poisons reuse for the next good one.
- **No fuzz or regression coverage at the seam.** Nothing in CI links
  this code, so the probe frames for findings 1–2 have nowhere to live
  as tests; the Linux FFmpeg replacement is tested, the Android
  original is not.

## Checked / cleared

`a52_syncinfo` table indices (`rate`, `lfeon`, `halfrate`) are bounded
by its own checks; frame-length formulas stay within the caller's
3840 cap. `parse_exponents` (`:214-266`) rejects exponents over 24,
including via the tables' 25-valued sentinel entries for invalid codes,
and group counts keep writes inside `exp[256]` for channel, coupling,
and LFE. `parse_deltba` (`:268-290`) bounds writes to `deltba[50]`.
Coupling band arithmetic (`:576-599`, `:409-520`) is consistent when
freshly parsed: `ncplbnd ≤ 18` fits `cplco[5][18]`, `cplendmant ≤ 253`.
Rematrix bands (`:799-825`) stay inside `endmant`. Quantizer tables are
indexed by fixed-width fields. `a52_init` allocation-failure paths are
clean. Static tables are never written, so distinct states are
reentrant (sharing one state across threads is the caller's problem —
see the deduped NanoTsDemux race). `dynrng` scale-factor index stays in
range for all 256 inputs.

## Refactors, in leverage order

1. Length-aware bitstream: pass the frame length through
   `a52_frame`/`a52_block`, fail the block on overrun instead of
   reading heap. Kills finding 1 and makes CRC checking possible.
2. `calloc` the state and track reuse validity per field (exponents,
   coupling, rematrix, SNR offsets), invalidated on acmod change and
   on any failed frame/block; make `NanoAc3::reset()` actually reset.
   Kills finding 2 and the stale-`clev/slev` medium.
3. Pin the vendor copy properly: record upstream version + tarball
   hash + local diff (ideally empty), or re-vendor from the maintained
   0.8.0 fork with the diff reviewed; drop the blanket `-w` for this
   target so new warnings surface. Kills medium-high 2.
4. A host fuzz/regression harness at the `NanoAc3::decode` seam with
   the probe frames as seeds, run in CI even though Linux ships the
   FFmpeg path — the Android decoder is the one parsing untrusted
   bytes. Longer term, the parity question the Linux work already
   answered: one AC-3 decoder behind the seam on both platforms
   retires this file entirely.

## Gaps

Static review plus the two ASan/UBSan probes; no device run, no Android
build. `parse.c` was not byte-diffed against the upstream 0.7.4 tarball
(no network fetch of it here), so "stock" is by inspection and import
history. CVE/advisory absence is from web search, not a database dump.
Sibling files `bit_allocate.c`, `downmix.c`, `imdct.c`, `tables.h` are
separate queue entries and were read only where `parse.c` calls them;
the `bitstream.c` shift-by-32 UB the probe also tripped
(`bitstream.c:66`, `bits_left == 0`) belongs to that file's review.
MSan was unavailable on this VM, so uninitialized reads are proven by
heap perturbation + UBSan rather than origin tracking.
