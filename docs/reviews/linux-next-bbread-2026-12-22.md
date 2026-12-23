# Adversarial review: `tools/bbread/bbread.c`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (914 lines). Byte-identical at
linux-next `b9d9665c`/`b7f38abd` and on PR #164 (`af0ddc04`), so
findings stand at tip and survive #164. Evidence: full read plus
`build.sh`; host probe — the file compiled standalone (ASan+UBSan,
clean, no warnings) and run against crafted `-d` inputs and CLI cases
(findings 3–5 probe-verified); `--selftest` passes. No device/usbfs
run. Nothing else in the tree references bbread except `.gitignore`
and its own `build.sh` — no CI job builds it or runs `--selftest`, and
no other in-tree BOS/Billboard parser exists to dedupe against (the
dock plan docs mention Billboard, not this tool's logic).

## Verdict

A standalone operator-run diagnostic, and appropriately not shared
core: one file, fixed-shape GET_DESCRIPTOR requests, no claim/detach/
configure/reset, length checks before every capability field read,
mode count clamped to both the spec cap and the bytes present. The
weaknesses are in identity and verdicts: watch mode recognises a
device by bus/dev number only, so the re-enumeration it exists to
catch is suppressed as "already seen"; success exit codes are
reported for decodes that failed; and the BOS walker trusts
`wTotalLength`/`bNumDeviceCaps` as commentary while decoding past
both. The self-test mostly re-reads its own sample constants.

## Medium-high

### 1. Watch mode suppresses re-enumeration — the event it exists to catch
`scan` keys seen devices as `atoi(bus)*1000 + atoi(dev)` (`:726`) and
`-w` decodes each key once. A Billboard device that fails alternate
mode and re-enumerates — the dock scenario this tool is for — very
often returns with the same devnum, and is then silently skipped for
the rest of the watch, however different its BOS now is. Identity is
never bound to anything stable (VID/PID/serial, or even a descriptor
hash), and the same keying means a *different* device landing on a
seen devnum is also skipped. Two corollaries: a device is marked seen
before `do_device` runs (`:733-735`), so a transient BOS failure is
never retried within the watch; and once 256 devices have been seen,
further devices are never recorded (`*nseen < maxseen`), so in watch
mode they are re-decoded — full string fetches included — every
200 ms poll indefinitely. Non-numeric directory entries also collapse
to key 0 via `atoi`.

### 2. Success is reported for failed decodes
`do_device` returns 2 only for the first BOS header fetch and a wrong
header (`:640-655`). A short or garbage full-BOS reply (`n < total`,
even `n < 5`) prints a warning, decodes what arrived, and returns 0
(`:656-660`); a live device-descriptor failure with no cached copy
also returns 0 if the BOS fetch works. `scan` counts a device as
found before decoding it and discards `do_device`'s result
(`:734-735`), so `-b` exits 0 even if every decode failed, and `-w`'s
"instance(s) decoded" counts attempts. `-d` returns 0 unconditionally
(`:868-871`): probe-verified for an empty file, 3 garbage bytes, and
a directory (open succeeds, read fails EISDIR, "Unrecognized
descriptor data (0 bytes)", exit 0). A script wrapping bbread cannot
distinguish a clean Billboard decode from noise.

### 3. BOS walker decodes past `wTotalLength` and counts non-capabilities
`decode_bos` prints a warning when `total != n` but walks to `n`
regardless (`:518-538`). Probe: header `wTotalLength 5,
bNumDeviceCaps 0` followed by a Billboard capability decodes the
capability in full. A descriptor whose type is not `0x10` is flagged
but still passed to `decode_devcap`, and `bb++` keys only on the
third byte (`:531-535`): probe `30 99 0d …` is reported as a decoded
Billboard capability, so `do_device` suppresses its "(no Billboard
capability in BOS)" line for a malformed BOS. Trailing bytes too
short to walk are silent when `seen == ncaps`, and a header
`bLength` of e.g. 255 skips the whole capability area with only the
count mismatch as a hint (`off = p[0]`, `:523`). For a tool whose
output is evidence about a misbehaving dock, "decoded" needs to mean
"inside the declared BOS, of the declared type".

### 4. No deadline anywhere; watch duration is neither floor nor ceiling
Every string index in the config stream and Billboard capability is
fetched live (`print_string_idx`, `:187-202`; per-interface at
`:262`), each fetch retrying 3× with a 1 s timeout (`:105-130`), with
no cache for repeated indices and no overall budget: a wedged device
with many interfaces/modes holds a decode for minutes. `-w` checks
its deadline only between scans (`:888-898`), so one wedged device
overruns `SECONDS` arbitrarily; conversely the elapsed check uses
whole `tv_sec` only (`:894`), so `-w 1` started at x.99 s can stop
after a single ~200 ms poll. `atoi` accepts garbage silently:
probe-verified `-w abc` and `-w -5` each scan once and exit 3
("watching … for 0 s" / "for -5 s"); a huge value is `atoi` overflow.
Extra arguments are ignored in every mode (`-b extra`, `-d f extra`,
`--selftest extra`), and an unknown `-x` is treated as a device path.

### 5. Scan false negatives are silent, and identity is not rechecked
`scan` reads only the first 8192 bytes of cached descriptors
(`:697`); a device whose Billboard interface descriptor lies beyond
that (many interfaces/configurations) is missed by `-b`/`-w`
entirely. Devices that cannot be opened (permissions) or read are
skipped without a word, so "no Billboard-class device found" also
means "could not look"; a missing `/dev/bus/usb` exits 3, the same
as none found. Between the scan read and `do_device(path)` the
device can be removed and another enumerated at the same path —
nothing rechecks VID/PID/serial against the classified descriptor,
so the decode can be of a different device than the one matched.
`sysfs_to_dev` has the same shape: `busnum`/`devnum` read
non-atomically, values range-unchecked (`%d` also accepts `12abc`),
and the resulting path is trusted. `do_device` itself opens any path
`O_RDWR` first (`:589`) with no `O_NONBLOCK` and no check that it is
a usbfs node — a FIFO path blocks forever.

## Medium

- **Self-test proves the sample, not the decoder** (`:772-822`):
  nine of ten checks re-read `sample_bos` constants or re-implement
  the bmConfigured bit extraction inline; only `nbb == 1` exercises
  decoder logic. `decode_billboard`/`decode_dp_vdo` output could
  regress arbitrarily and `--selftest` still passes — and nothing in
  CI runs it anyway. A golden-output comparison would pin the decode.
- **String decoding** (`:132-185`): UTF-16 surrogate pairs are
  emitted as two 3-byte CESU-8 sequences (invalid UTF-8) instead of
  one code point; `bLength` 0/1 yields an empty "success"; a string
  whose `bLength` exceeds the bytes returned is silently truncated;
  the LANGID descriptor's `bLength` is unchecked and a first LANGID
  of 0 is accepted. `get_descriptor` returns -1 without preserving
  `errno` — the final retry's `sleep_ms(50)` runs before return, so
  callers' `strerror(errno)` may describe the sleep, not the
  transfer. Retrying `EPIPE` (STALL) three times also means a
  pre-2.01 device that stalls BOS gets the request thrice.
- **Field-level misreports**: `bPreferredAlternateMode` is never
  checked against the mode count; VCONN reserved bits are ignored
  (0x7ff8 prints "1W"); the AUM VDO is always decoded as DisplayPort
  capabilities with the caveat printed afterwards, and `bIndex` is
  never cross-checked against the Billboard mode list; endpoint
  `wMaxPacketSize` is masked to 0x7ff (`:283`), dropping the
  high-bandwidth multiplier bits; `decode_device` never checks
  `bLength == 18`, so fields beyond a short descriptor's declared
  length are printed as fact. A trailing single byte in a config
  stream is silently dropped (`off + 2 <= n` loop exit).
- **Truncation without a marker**: `do_device`'s 64 KiB cached-
  descriptor read and `-d`'s 1 MiB cap (`:584`, `:861-867`) truncate
  silently — a full buffer is indistinguishable from an exact fit —
  and `-d` ignores mid-file read errors, decoding the partial prefix
  as the file.
- **Capability coverage**: devcap types 0x01, 0x0b, 0x0c, 0x0e, 0x11
  fall through to the generic hexdump (fine), but Platform (0x05)
  and Configuration Summary (0x10) are named without decoding their
  UUID/summary payloads, which are the parts a dock investigation
  would want.

## Cleared

- Control transfers are exactly the advertised shape: standard
  GET_DESCRIPTOR, device recipient, ep0, bounded length, 1 s timeout;
  no interface claim, driver detach, configuration set, or reset
  anywhere in the file.
- Billboard/devcap field reads are length-gated (`len < 44` refusal,
  per-capability minimums), mode count clamped to 52 and to the
  bytes present, bmConfigured bit-pair extraction correct.
- `get_string` output bounds are exact for 1/2/3-byte sequences
  including the NUL; control characters in device strings are
  neutralised before printing.
- `O_CLOEXEC` on opens, `CLOCK_MONOTONIC` for the watch, hexdump
  bounds, and the two-step BOS fetch (header, then `wTotalLength`)
  are all sound. Compiles warning-free under `-Wall -Wextra` with
  ASan+UBSan; self-test passes.

## Refactors, in leverage order

1. Bind watch identity to the device, not the devnum: key `seen` on
   VID/PID/serial (or a hash of the cached descriptors), mark seen
   only after a successful decode, and re-decode when the descriptor
   hash at a known devnum changes. Cap behaviour past 256 should be
   "stop recording, keep decoding once per appearance", not a
   200 ms re-decode loop.
2. Make verdicts honest: propagate `do_device` results through
   `scan`/`-b`/`-w`, return nonzero from `-d` on unrecognized/
   truncated/read-error input, and treat short/garbage full-BOS
   replies as the failure the header path already calls them.
3. Walk the BOS inside `min(wTotalLength, n)`, refuse (don't decode)
   non-`0x10` descriptors in the capability area, and flag trailing
   bytes.
4. One deadline for a decode (and for the watch, checked with
   sub-second precision), string-index cache, `strtol`-validated
   `-w` argument, and reject unexpected extra arguments.
5. Golden-output self-test over the sample BOS plus a malformed-BOS
   case, run from `build.sh` or CI so it cannot rot.

## Gaps

No usbfs/device run: transfer retry/STALL behaviour, string-fetch
timing, scan behaviour on a populated `/dev/bus/usb`, and the
re-enumeration scenario are from code reading, not hardware. Spec
details (VCONN encoding, DP VDO bit layout, bmConfigured order)
checked against the code's own sample/comments, not re-derived from
the Billboard/DP Alt Mode specifications.
