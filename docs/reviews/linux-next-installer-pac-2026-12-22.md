# Adversarial review: `installer/engine/crates/thimsy-engine/src/pac.rs`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (471 lines). The file and its
tests are byte-identical at current linux-next tip `3f3bc53d`
(verified by diff and `ls-remote`), so every finding stands at tip.

Deduped against the `flash.rs` review (PAC partition names used as
host paths, duplicate names/capacity/product ignored in device-table
checking, `Flag`/`CheckFlag`/product ignored by the plan), the
`job.rs` review (no PAC CRC/config check on the import path), the
`package.rs` review (PacDelta entry binding) and the
`tests/build.rs` review (PAC fixtures built by the production code,
no external format anchor, duplicate entry IDs). Cited, not
re-raised. `tests/pac.rs`, `testutil::build_pac`, `util.rs`,
`scripts/pactool.py` (the port's source) and the `flash.rs` /
`job.rs` / `pack.rs` call sites were read with the file. The nine
pac tests pass from a base extract (`cargo test -p thimsy-engine
--lib -- pac::`, 9 passed); the shapes below were probe-verified
against that extract with a throwaway example program.

## Verdict

The centre is right: magic and entry-count caps, checked offset
arithmetic, entries bounds-checked against the file length,
positional pairing that refuses count/order mismatches instead of
silently shortening, the device table's `<error>` element honoured,
and a slicing-by-8 CRC-16/ARC pinned to the standard check value
and to a bitwise reference. The weaknesses are identity and failure
honesty at the joins: ranges are checked against the file length
but never against each other or the header, the XML config is
gathered from every product and scheme in the document with
unparseable safety fields defaulted silently, trailing data entries
can go unpaired if their ID is empty, and the mutators trust a
path plus a stale entry snapshot with no revalidation and no
fsync.

## Medium-high

1. **Entry and table ranges are never checked against the header,
   the table, or each other.** `Pac::open` (`:57-86`) bounds the
   table and each non-empty entry against the file length only.
   The table may start inside the header (`start < 2124`), and an
   entry's data may cover the header, the entry table, the CRCs,
   or another entry. Probe-verified: a two-entry PAC with
   `Super` at offset 0 and `Boot` at offset 2124 (the table
   itself) opens cleanly, and `replace` on `Super` overwrites the
   magic — the file no longer opens. The same shape makes two
   entries alias one range, so patching one (PacDelta) silently
   rewrites the other, and extraction reads header/table bytes as
   a partition image. Zero-size entries skip even the length
   check, so their offsets are wholly unvalidated. A vendor PAC
   never looks like this; a corrupt or crafted one is exactly
   what the bounds checks exist for, and overlap is the one
   property they don't state.

2. **`Config::parse` merges every product and scheme in the
   document, and defaults unparseable safety fields silently.**
   Files are collected with `descendants()` (`:292`), so `<File>`s
   from all `<Scheme>`s and `<Product>`s land in one list, while
   `product` and `partitions` take the first match anywhere
   (`:284`, `:308`). A multi-scheme vendor config therefore pairs
   positionally against a merged list that corresponds to no
   scheme the tool would flash. Within a file, every numeric or
   boolean field falls back instead of failing: unparseable
   `Base` becomes 0, `Flag`/`CheckFlag` parse decimal-only and
   become 0 on `0x1` or garbage, and `backup` is true only for
   exactly `"1"` — probe-verified `backup="true"` and
   `backup="01"` both read false. That last one is load-bearing:
   `flash.rs` decides preserve-vs-write from `c.backup`, so a
   spelling variant turns device-unique NV data into a write.
   Missing `<ID>`/`<Type>` become empty strings and a `<Block
   id="">` becomes `Some("")` rather than `None`, so malformed
   files enter pairing instead of being refused at parse.

3. **`pair` lets trailing data entries go unpaired if their ID is
   empty.** The count/order checks (`:375-398`) are exact for the
   paired prefix, but entries past `cfg.files.len()` are accepted
   whenever `e.id.is_empty()` — with no size condition. The
   comment assumes the only such entry is the XML config, but a
   data-bearing entry (a second super, a bootloader) with a
   blank ID after the config's list is silently dropped from the
   flash plan: not written, not backed up, not named in any
   error. The identity the check actually needs is "the config
   entry itself" (the last `.xml`), not "no ID".

4. **The mutators revalidate nothing and sync nothing.**
   `replace(path, e, data)` (`:139-145`) checks only the length
   against a possibly stale or fabricated `Entry` (all fields are
   `pub`), then writes at `e.offset` in whatever file now sits at
   `path` — a swapped or truncated file is extended with a sparse
   hole rather than refused. `fix_crc` (`:162-182`) never opens
   the PAC at all: no magic check, and on a file shorter than
   the header `len - HEADER_SIZE` underflows — probe-verified
   panic in a debug build; in release it wraps, reads nothing,
   and writes two CRC bytes at offset 2122, extending the file.
   `stored_crcs` likewise reads CRCs from any 2124-byte file.
   `set_info` reopens and validates, but then rewrites the whole
   header from its snapshot, clobbering any concurrent change.
   None of `replace`/`set_info`/`fix_crc` calls `sync_all`
   (`extract` does), and `fix_crc`'s `flush()` on a `File` is a
   no-op — so the build sequence replace → set_info → fix_crc
   can persist CRCs whose data never reached disk, or lose the
   CRCs while keeping the data, across a power cut. The final
   whole-image hash in `job.rs` catches this for built images;
   nothing catches it for a PAC edited in place.

5. **`read_entry` and `config()` allocate the entry's whole size
   with no bound.** `read_entry` (`:100-103`) materialises
   `e.size` bytes; `config()` (`:114-121`) reads the last `.xml`
   entry that way and then lossy-decodes it. Entry sizes are
   bounded only by the file length, so a PAC whose config entry
   (or any entry a caller reads whole, as PacDelta does) claims
   gigabytes forces a matching allocation — abort on failure,
   not an error — before any XML or delta check runs. The XML
   config is kilobytes in every real PAC; nothing here says so.
   The lossy UTF-8 decode also means a config in a vendor
   encoding, or with one corrupt byte in an ID, is silently
   rewritten with replacement characters and then paired (or
   refused) under names nobody wrote.

## Medium

- **`find` and `config()` resolve identity by first/last match
  over two namespaces.** `find` (`:94-98`) returns the first
  entry whose file name *or* ID equals the name, so an earlier
  entry's file name shadows a later entry's ID, duplicate IDs
  resolve to the first copy, and `find("")` matches any
  data-bearing entry with a blank ID or file name. `config()`
  takes the last entry whose name ends `.xml` (any case), so a
  payload `.xml` packed after the real config becomes the
  scheme. Both are conventions of real PACs, stated nowhere and
  checked nowhere.
- **Partition tables are validated for shape, not sanity.**
  `read_partitions` (`:326-345`) accepts duplicate names
  (including case variants, where `partition()` then returns
  the first), zero sizes, `REST_OF_DISK` anywhere and more than
  once, and names with surrounding whitespace that later
  case-insensitive lookups won't match. Probe-verified:
  `userdata=0`, `USERDATA=64`, `boot=0xFFFFFFFF` parses as-is
  and `partition("userdata")` returns the zero. The device-table
  half of this is filed in the `flash.rs` review; the PAC
  config's own table goes through the same reader.
- **`extract` truncates the destination inode and leaves partial
  files.** `File::create` (`:108`) truncates in place — the
  Python original deliberately unlinks first so a loop device
  holding the old inode keeps its own — and a copy failure
  leaves the partial output behind with no marker. Pointing
  `out` at the PAC itself truncates the source before the copy
  reads it. Current callers extract into a run folder, so this
  is an API hazard rather than a live path.
- **Text extraction reads one dialect.** `text()` (`:287-293`)
  takes the first matching child and its first text node:
  probe-verified `<ID>FD<!--x-->L</ID>` reads as `"FD"` (CDATA
  splits happen to reassemble). Duplicate `<ID>`/`<Type>`/
  `<Block>` children resolve first-wins silently. `parse_num`
  accepts a leading `+` and reads `010` as decimal ten; the
  partition `<error>` check looks only at direct children while
  everything else searches descendants.
- **`set_info` accepts strings it cannot represent.** An embedded
  NUL is written and then reads back truncated (probe-verified:
  `"a\0b"` → `"a"`), and the length error counts UTF-16 units
  while saying "characters", so astral text is refused earlier
  than the message claims. The magic check has the mirror
  shape: anything after the first NUL in the 48-byte field is
  ignored.

## Cleared

- Entry count capped at 4096 before allocation; table and entry
  ends computed with checked addition; truncated entries named
  in the error.
- Pairing refuses a config longer than the entry list, a short
  config with named leftovers, and any positional ID mismatch —
  duplicate IDs (the two `UBOOTLoader`s) pair by position as
  intended.
- The device table's `<error>` element is honoured with its
  message; bad partition sizes and nameless partitions refuse.
- CRC-16/ARC slicing-by-8 matches a bitwise reference, streams
  correctly across odd chunk boundaries, and hits the `0xBB3D`
  check value; `set_info`/`fix_crc` round-trip to a byte-identical
  rebuild in tests, and `set_info` matches `pactool.py` in the
  parity test.
- `extract` copies exactly `e.size` with progress and syncs the
  output; `replace` refuses any size but the entry's exact size.

## Gaps

Static review plus probes from a base extract (the nine pac tests
pass; config/overlap/NUL shapes and the `fix_crc` underflow
probe-verified with a throwaway example, since removed). No real
vendor PAC was available, so multi-scheme/multi-product configs,
`backup` spellings other than `"1"`, and non-UTF-8 config
encodings are assessed from the parser and the format's
conventions, not from a captured file; whether any shipped
device's PAC trips them is unknown. Release-build behaviour of
the `fix_crc` underflow is by construction (wrapping arithmetic),
not observed. No device flash run. Extract cleaned up.
