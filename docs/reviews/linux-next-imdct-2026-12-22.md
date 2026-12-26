# Adversarial review: `nano/liba52/liba52/imdct.c` (vendored)

Date: 2026-12-22 · Review #405 · Review only, no fixes
Reviewed at queue base `373eaef6` (432 lines). Blob `07e99759`
byte-identical at current linux-next tip `6ec58779c`, so findings stand
at tip. Evidence: full read plus `a52.h`/`a52_internal.h`/`config.h`,
the caller chain (`parse.c` `a52_block`, `NanoAc3.cpp` and its three
owners), build wiring (`nano/Android.bp`, `nano/cmake/features.d/ac3.cmake`),
and host probes compiling this file standalone (ASan+UBSan, plus a TSan
race probe). Deduped, cited not re-raised: the parse.c review's
vendored-pin/no-CVE/Android-only exposure, uninitialized reuse state,
no-CRC/no-frame-boundary, and `-w` hiding warnings; the downmix.c
review's history-layout and stale-channel findings.

## Vendored state

Claimed pin is a52dec **0.7.4** (2002), GPL-2.0+, float samples, pure-C
IMDCT (`config.h`: no `LIBA52_DOUBLE`, no `LIBA52_DJBFFT`, no memalign,
generic CPU; `NanoAc3` passes `mm_accel=0`). No hash or local-diff record
exists (parse.c review, medium-high 2). A web search again found **no
CVE or distro advisory for liba52/a52dec 0.7.4**, and nothing
imdct-specific; upstream's maintained line is the Adélie fork's 0.8.0.
Exposure is Android-only: Linux never links liba52 (`NANO_WITH_AC3=OFF`,
FFmpeg behind the same `NanoAc3` seam), so this is the Android firmware's
AC-3 IMDCT for `.ts`/AVI/MKV/VOB audio, fed coefficients derived from
files and live streams the user did not author. The only callers are
`parse.c:828` (LFE, never requested by Nano — no `A52_LFE` flag),
`:857`/`:860` (per-channel, `blksw`-selected 256/512), and `:886`/`:890`
(downmix-first), all with `data`/`delay` carved from the state's
3072-float `samples` buffer; `a52_imdct_init` is called from
`a52_init` (`parse.c:76`), i.e. on every `NanoAc3::init()`.

## Verdict

The transform arithmetic is sound: index sets partition exactly, the
split-radix IFFTs match a naive DFT, the KBD window satisfies its
overlap identity, and bounded coefficients cannot overflow to Inf/NaN
(see Cleared). The defects are lifecycle defects around the two pieces
of state this file owns — the global tables and the per-channel delay
history. Table init is neither once-only nor thread-safe, and its
intermediate window values are ~5×10⁷, so a second decoder starting
while another is decoding is a data race with a full-scale burst as the
likely symptom; and nothing can clear the delay history, so seeks and
zero-coefficient channels replay a block of stale audio. Neither needs
a crafted stream — both are reachable by ordinary playback transitions,
subject to the owner-overlap caveat in finding 1.

## Medium

### 1. `a52_imdct_init` rewrites globals on every `a52_init`; concurrent init/decode is a data race with a huge intermediate window
All transform state is file-scope mutable: `roots16/32/64/128`,
`pre1/post1/pre2/post2`, `a52_imdct_window[256]`, and the
`ifft128`/`ifft64` function pointers (`:57-74`). `a52_imdct_init`
(`:365-432`) recomputes and rewrites every one of them, with no
once-guard, lock, or atomic, and `a52_init` calls it unconditionally —
so creating any decoder rewrites the tables every other live decoder
is reading. That contradicts the 0.7.4 changelog's headline claim
("The library is now fully reentrant"): states are reentrant only
between inits. Worse, the window build is not same-value rewriting:
the first loop stores cumulative Bessel sums into
`a52_imdct_window[i]` (`:372-375`) and only the second loop
sqrt-normalizes them (`:377-378`); probe-measured, the cumulative sum
is S ≈ 5.4×10⁷, so mid-init the "window" holds values up to ~5×10⁷
instead of ≤1. A concurrent `a52_imdct_512` reading it computes
`delay * w` with w up to ~5×10⁷ — finite, but `NanoAc3` clamps to
±1, i.e. a full-scale burst block, on top of the formal UB of the
race itself (including torn reads of the `ifft128`/`ifft64` pointers
at `:260`/`:311`). TSan probe (one thread looping
`a52_imdct_init`, main looping `a52_imdct_512`): data races reported
at `pre1` (write `:394` vs read `:253`) and `roots16` (write `:381`
vs read in `ifft8` `:178`), among others. Reachability in Nano:
three independent owners create `NanoAc3` with no shared lock —
`NanoAudio.cpp:846` (extractor-local), `NanoAviDemux.cpp:399`,
`NanoTsDemux.cpp:791` (member, audio-decoder thread) — so overlap
needs only two of those paths alive at once (e.g. extractor audio
starting while TS audio decodes); whether Nano's playback state
machine actually permits that overlap was not established here, and
sequential re-init is harmless (probe: bit-identical output). Fix
shape: compute tables once (`call_once`, or generate them as
`static const`), after which this file is genuinely reentrant.

## Low-medium

### 2. Delay history has no lifecycle: seek/reset and zero-coefficient channels replay stale audio
The 128-float `delay` per channel is this file's overlap state, but
the API offers no way to clear it, and the callers don't: 
`NanoAc3::reset()` is a no-op (`NanoAc3.cpp:29`, deduped as false for
parse reuse state; the delay tail is the audible part), so after a
seek/flush (`NanoTsDemux.cpp:804`, `:824`) the first block mixes
256 samples of the previous position's tail into the new position.
Same hole inside a stream: in the per-channel path, `coeff[i]==0`
(`parse.c:855-867`) fills `data` with bias and leaves `delay`
untouched, while the downmix-first path always runs the IMDCT and
updates it — so a channel whose downmix coefficient is zero for a
while (reachable: surround channels with `slev==0`, `downmix.c:186`
ff., in a mixed-`blksw` block) replays its pre-silence delay block
when its coefficient returns. One block (5.3 ms) of ghost audio per
transition, plus a click on seek; not memory-unsafe. The LFE delay
(`parse.c:828`) has the same staleness when LFE output toggles, but
Nano never requests LFE. Fix shape: a `a52_imdct_clear`/state reset
that zeroes the history half, called from `NanoAc3::reset()`, and
zeroing (or still running) the delay on the `coeff[i]==0` path.

## Low

- **Every init prints to stderr and recomputes ~25k Bessel terms.**
  `a52_imdct_init` unconditionally `fprintf(stderr, "No accelerated
  IMDCT transform found\n")` (`:428`) in this configuration — the
  generic-C path is the intended config, so the message is pure log
  spam on every extractor/AVI/TS audio start — and recomputes the
  window (256×100-iteration `besselI0`) plus ~500 trig calls each
  time (probe: 1000 inits = 228 ms host, ~0.23 ms each; stderr line
  count matched init count exactly). `mm_accel` is ignored in this
  build (the file's only `-Wall -Wextra` warning, hidden by the
  deduped `-w`). The once-only fix for finding 1 removes both.
- **Implicit, unchecked contract.** `a52_imdct_256/512` take bare
  pointers with no length, null, aliasing, or init-first check:
  calling either before any `a52_imdct_init` dereferences the null
  `ifft128`/`ifft64` pointers, and `data`/`delay` must be 256/128
  floats and non-overlapping. Today's sole caller satisfies all of
  it (`a52_init` always inits first; offsets are fixed), so this is
  latent. `fftorder` (`:47`) is also non-const writable static,
  like the downmix table — corruption anywhere in the process can
  redirect every index in both transforms.

## Checked / cleared

Index arithmetic: `fftorder` is a permutation of the even numbers
0–254 (probe-verified); `a52_imdct_512` reads/writes `data[0..255]`
exactly once each and `delay[0..127]`; `a52_imdct_256` (k =
`fftorder[i]`, i<64, all even) touches `data[0..255]` exactly once
each (`254-k`, `k`, `255-k`, `k+1` all in range) and partitions
`delay[0..127]` into four disjoint index sets per iteration, each
delay slot read before it is overwritten. `ifft_pass` weight indexing
(`roots16-4`/`roots32-8`/`roots64-16`/`roots128-32` with the
incrementing pointer) stays inside the roots arrays — ASan clean
over all paths, and the butterfly macros' repeated argument
evaluation is side-effect-free at every call site. Transform math:
`ifft128_c` matches a naive unscaled DFT of the `fftorder`-permuted
input exactly (sign −, max error <10⁻⁵ at float precision);
`ifft64_c`/`ifft128_c` satisfy Parseval (ratio 1.000000) and
unit-impulse flatness; pre/post twiddles are unit magnitude
(max deviation 3.7×10⁻⁸); the window is monotone 0.000136→1.0 and
satisfies w[i]²+w[255−i]²=1 to 1.0×10⁻⁷ (the KBD overlap identity);
both IMDCTs are linear to ~3×10⁻⁶. Numerical bounds: coefficients
reaching this file are finite and bounded — mantissa ≤1.0×level
(`scale_factor[0]=2⁻¹⁵` cancels the 2¹⁵ mantissa scaling), dynrng
range ≤15.75, level ≤2, so |coeff| ≤31.5 even for a crafted frame
with max dynrng/exponents/mantissas; probe: 20,000 alternating
256/512 blocks at |coeff|≤31.5 gave max |out| 1113, max |delay|
1111, zero non-finite (at |coeff|≤1, max |out| 32.4) — loud and
clipped by `NanoAc3`, never Inf. NaN therefore cannot originate
here from valid fields; it can only arrive via the deduped parse.c
uninitialized/OOB paths, in which case it propagates to all 256
outputs, poisons one further block through `delay`, then clears
(probe) — and `NanoAc3`'s clamp comparisons pass NaN through to a
float→int16 conversion, which is UB there. `besselI0` and the init
loops have no overflow (int `i*(256-i)` ≤16384; double series).
No allocation, ~1 KB stack per transform, no globals written during
transform (only init), distinct states decode concurrently safely
once init has happened. The `LIBA52_DJBFFT` branch (`:419-425`,
function-pointer cast) is dead in this config. Zero input with zero
delay yields exactly `bias`; sequential re-init is bit-identical.

## Refactors, in leverage order

1. Init once: `call_once` around table computation (or precompute
   the tables as `static const`), drop the stderr print. Kills
   finding 1 and the low init-cost/spam item, and makes the
   reentrancy claim true.
2. Give the delay history a lifecycle: zero it on
   `NanoAc3::reset()`/seek and on the `coeff[i]==0` path (or run
   the transform with zero coefficients there too). Kills finding 2.
3. Pin the vendor copy or re-vendor from the maintained 0.8.0 fork
   (parse.c review refactor 3), and add a host test at the
   `NanoAc3::decode` seam — this file currently has no test anywhere
   in the tree, so the probes above have nowhere to live. Longer
   term, the Linux FFmpeg decoder behind the same seam retires the
   whole vendored copy on Android too.

## Gaps

Static review plus host probes; no device run, no Android build, no
AC-3 sample decoded end-to-end. Whether Nano ever overlaps two
`NanoAc3` owners (finding 1's trigger) was not established from the
playback state machine. The 256-point short-block transform was
verified for bounds, linearity, and stability, but not against an
A/52 reference formula or test vectors (none in tree); the 512 path
is verified down to the IFFT/window/twiddle level as above.
`imdct.c` was not byte-diffed against the upstream 0.7.4 tarball, so
"stock" is by inspection and the claimed pin. CVE/advisory absence
is from web search, not a database dump. Sibling files
`bit_allocate.c` and `bitstream.c` are separate queue entries.
