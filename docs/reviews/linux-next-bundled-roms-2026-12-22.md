# Adversarial review: `scripts/bundled_roms.py`

Queue base `373eaef6` (402 lines, review #440). At current
`linux-next` tip `128b5ee5c` the target is unchanged, as are
`tests/unit/test_bundled_roms.py`, `linux/tests/test_packins.py`,
`mods/30-bundled-roms.sh`, `mods/bundled-roms.txt` and
`mods/pack-in-media.txt`; `linux/build.sh` changed only outside
its packins step (build epoch, gammapad/multitap archives, docker
packages) and `tests/unit/test_data_lint.py` only by dropping the
`drastic-nano` exemption. So every finding stands at tip.
Review only — no fixes, no merges.

Deduped against prior PR #160 reviews, in particular
`test_data_lint.py`'s: unanchored sha/URL shapes and invalid
`released` dates in the lint, duplicate bundled-roms targets and
media sections collapsing, `folder` entries skipping lint checks,
list-target/`local`/`file=` traversal, and empty or name-mismatched
licence files. Those are not re-filed; the findings below are
script-side mechanisms the lint cannot see (archive and pack
contents, cache state, argument handling, tar assembly).

Evidence: full read of the target, its callers
(`mods/30-bundled-roms.sh`, the `linux/build.sh` packins step),
`tests/unit/test_bundled_roms.py`, `linux/tests/test_packins.py`,
the data-lint sections that parse its lists, and the real
`bundled-roms.txt`/`pack-in-media.txt`. Probed from a base extract
under `~/workspace/projects/bundled-roms-extract/` with synthetic
lists, zips, tars and `file://` downloads only (no ROM downloads):
tree-archive traversal, pack shapes (outside dirs, outside
`systeminfo.txt`, symlink upstream, missing ROMs dir, no kept
file), same-URL sha update, parser laxity, argument handling,
member extraction, licence/game name collision, in==out, partial
output, and media edge cases. Extract removed after posting.

## Verdict

The centre is sound: downloads are sha256-pinned before use, a bad
download is evicted, base filtering and the no-pack Linux mode are
exact, output ordering is deterministic, and the tests cover the
happy paths of both callers well. The weaknesses are at the
boundaries the script itself owns: names coming out of archives
and the input pack are copied into the output tar unsanitised,
the download cache is keyed by URL so a legitimate content update
fails its first build, argument typos silently select the wrong
base, and several malformed-input shapes end in tracebacks or a
partial archive instead of a clean refusal. No critical (inputs
are repo-trusted and content is hash-pinned); two medium-high,
five medium, three low-medium.

## Medium-high

### 1. Archive and pack member names are copied into the output tar unsanitised

`fetch_tree` builds output paths as
`target + "/" + name[len(prefix):]` with no check on the suffix.
Probe: a sha-pinned zip containing `carts/../../evil.txt` under
`member=carts` produced tar members
`sdcard/ROMs/gb/G/../../evil.txt` (plus `..` dir entries the
folder-synthesis loop invents for it), rc 0. The Linux caller
then `tar -xf`s that archive in `linux/build.sh`, and Android's
first boot unpacks it — the script is the one place that could
refuse `..`/absolute components, and it doesn't. The same trust
extends to the input pack: every directory member is copied
verbatim wherever it points (`data/evil`, `../outside` in the
probe both landed in the output before a later crash), and
`PACK_FILES` matches `systeminfo.txt`/`systems.txt`/`.nomedia`
anywhere in the pack (`etc/systeminfo.txt` was kept), not only
under `ROMs/`. A pack or tree archive is hash- or
provenance-trusted today, but a single hostile or corrupted
member name turns into a path escape at extraction time on the
build machine and the device, and nothing downstream re-checks.

### 2. A `nano` typo (or any extra argument) silently builds the wrong base

`nano = args[7:8] == ["nano"]` and everything past `args[7]` is
ignored, so `Nano`, `nnao`, or a stray extra positional silently
means "1.2 base": `base=nano` lines (the ScummVM tree) drop out
and `base=1.2` lines ship, with a successful exit and a plausible
summary line. Both callers hardcode the argument today, which is
exactly why a future caller edit would not be caught — the
script's own contract ("with `nano` as well") has no refusal
shape. The same applies to unknown `--options`: anything not
`--root=`/`--device-root=` is treated as a positional and shifts
every path argument.

## Medium

### 3. Updating a download at the same URL fails the first build

`download()` caches by URL hash and never revalidates; `fetch`
and `fetch_tree` compare the extracted/archive sha against the
list and, on mismatch, delete the download and exit. Probe:
build with sha(V1) ok; replace the file at the same URL, update
the list to sha(V2) — first build exits "sha256 is <V1>, expected
<V2> (download deleted from the cache)", second build succeeds.
So the documented maintenance flow (an author rebuilds at a
stable URL — the list already carries a mirror because one author
does exactly this) always costs one spurious failed build with a
message that reads like corruption, and in a cached CI/build
tree it can look like the new pin is wrong. The eviction logic
designed for bad downloads fires on good ones.

### 4. Output archive is neither atomic nor guarded

The sink is opened (truncating) before the input pack is read:
probe with `OUT_TAR == IN_TAR` destroyed the pack (0 bytes,
`ReadError: empty file`). And refusals discovered mid-write —
missing upstream games are only checked after the kept pack
members are already written — leave a partial, well-formed-
looking `out.tar` at the destination (probe: 1,536 bytes left
after the missing-upstream exit). Callers check the exit code,
so this is blast radius rather than a silent ship, but a
temp-file-and-rename would make both shapes impossible, and the
missing-upstream check could run before the sink opens.

### 5. Pack-shape assumptions end in tracebacks, and templates are order-dependent

The tar assembly assumes the pack contains an explicit
`sdcard/ROMs` directory entry and at least one kept file.
Probes: a pack with only file members (a perfectly ordinary tar)
dies `KeyError: 'sdcard/ROMs'`; a pack whose files are all
removed dies `AttributeError: 'NoneType' object has no attribute
'mode'` when the first added file looks for its template; an
upstream game that is a symlink dies resolving its linkname.
Where it doesn't crash, every added file/dir inherits
mode/uid/gid/mtime from the ROMs dir and the *first kept file in
pack order* — so pack member ordering, not any stated policy,
decides the ownership and permissions of everything the script
adds on Android.

### 6. Parser accepts what it should refuse

`parse` builds `fields` as a dict and checks presence only.
Probes, all accepted: unknown/typo fields (`bas=nano` — the line
then ships on both bases; `bogus=1`), duplicate fields (last
wins, silently), empty `license=`, junk fields on `folder`
lines, and an uppercase `sha256=` (which can then never match
`hexdigest()`, so every build downloads, mismatches, evicts, and
fails identically forever). The data lint catches some of this
for the committed list; the script — which the Linux build runs
on an archived copy of the list — catches none of it.

### 7. Download/extraction robustness: no timeout, no size bound, whole-file memory

`curl -fsSL --retry 3` has no `--max-time`/`--connect-timeout`
or `--max-filesize`, the URL is passed without `--` or a scheme
check (a list value starting with `-` is parsed as curl options;
`file://` and other schemes are accepted), and every stage reads
whole files into memory: the download, the extracted member,
every tree file (all held in one dict), every cached blob.
Content is sha-pinned, so this is availability, not integrity: a
hung or hostile server hangs or fills the build, and a
decompression-bomb member/archive OOMs it, with the cache
holding the evidence. The cache write itself is non-atomic
(`open(cached, "wb")`, shared `.partial` name), so parallel
builds sharing `dl/pack-ins` can clobber each other's downloads.

## Low-medium

### 8. Member extraction: ambiguous tar suffix, traceback refusals, flattened trees

Tar member lookup is `n == member or n.endswith("/" + member)`,
first in archive order: probe with `evil/dir/game.bin` before
`dir/game.bin` extracted the evil one, failed the sha, and
evicted the download — so every retry repeats the same failure
even though the wanted member is present. Missing zip members
(`KeyError`), missing tar members (`StopIteration`), and a
tar.gz `tree` archive (`BadZipFile`; `fetch_tree` is zip-only
while `fetch` accepts tar) are tracebacks, not refusals.
`fetch_tree` also flattens what it copies: empty directories in
the archive are dropped, symlink entries become regular files
holding the link-target text (probe), executable bits are lost
to the file template, and duplicate zip names collapse last-wins.

### 9. Licence file can overwrite the game it licences

`files` is one dict for games and licences, and `license_for`
falls back to `<dir>/LICENSE.txt`. Probe: `local gb/Game.gb`
plus `local gb/LICENSE.txt` (a game literally named that) — in
either list order the output's `gb/LICENSE.txt` held the licence
text and the ROM bytes were gone, rc 0. The same collision shape
covers an `add`/`local` target equal to a kept pack file or an
upstream target: both members are written to the tar and
extraction order decides. (Duplicate *list targets* were filed
in the data-lint review; this is the script-side collision with
generated/kept names.)

### 10. Media generation edge cases

A game target without a `/` crashes `media_files` with
`ValueError` (the parser never requires `<system>/<file>`);
control characters in `desc`/`title` pass `escape()` into the
gamelist XML verbatim (probe: a vertical tab in the output,
which XML 1.0 parsers reject wholesale); cover-name synthesis
collides across games (`psp/Game/EBOOT.PBP`'s folder-name cover
and `psp/Game.zip`'s cover are the same path — one silently
overwrites the other in the `files` dict, probe); and
`image_ext` trusts magic bytes only, so a header-only truncated
PNG ships as art. None bite the committed lists today; all are
one list edit away.

## Gaps

- The existing unit suite was read but not re-run; evidence is
  the targeted probes above against the base extract.
- No real pack, ROM, or art downloads were fetched (by design);
  first-boot extraction behaviour on device and ES-DE/Nano
  consumption of the gamelist/index were read from the callers,
  not exercised.
- Curl option-injection and cache-race shapes are code-read, not
  executed; the traversal, cache-update, wrong-base, collision,
  truncation, and traceback findings are probe-verified.
