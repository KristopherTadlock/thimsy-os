# linux-next file-by-file adversarial review — 2026-12-22

Review only, no fixes. Head reviewed: origin/linux-next `373eaef6` (VM/GitHub clone).
**Laptop/relay blocker:** relay beacon hung >2.5 min and again timed out at 20s; laptop files could not be reviewed and this commit could not go through the relay — connector used instead. Re-verify against laptop head when relay returns.

Coverage: 4,514/4,514 files individually dispositioned in the accompanying ledger (`linux-next-file-by-file-ledger-2026-12-22.tsv`): production 1,600, tests 1,242, build/config 541, docs 331, vendored/generated 181, data/binary 95, other/data 524. Eight disjoint batches; large files read in sections + targeted searches (noted per-file); vendored/generated/data dispositioned for provenance/license/pinning rather than line-audited as original code.

Findings: 272 total, 218 NEW vs PR #160 subsystem report, 54 KNOWN re-confirmed. New critical: E01 SSH loopback + public default root password. Batch counts: A 24 (16 new), B 39 (27), C 30 (26), D 26 (22), E 38 (31), F 68 (57), G 30 (24), H 17 (15).



---

# Batch A-nano-root-findings.md

# Batch A-nano-root — file-by-file adversarial review (366 files)

Head: `373eaef6` · Worktree `~/workspace/projects/linux-next-file-review/wt` · Scope: every file in
`A-nano-root.tsv` (271,174 lines total), read individually; files >1,200 lines read in sections plus
targeted searches (noted per-file in the ledger), generated tables checked for provenance/generator
rather than hand-audited cell-by-cell. Prior report deduped against:
`~/workspace/projects/linux-next-adversarial-review-2026-12-22.md` (PR #160 subsystem review).
No fixes implemented, nothing committed.

Counts: **366/366 reviewed.** Findings below: **16 NEW** (A1–A16: 0 critical, 2 high, 5 medium,
9 low) and **8 KNOWN** re-confirmed in this batch's files (K1–K8, not re-litigated). Ledger:
`A-nano-root-ledger.tsv` (one row per file, findings_count = A/K ids touching that file).

Pattern baseline used (from the prior report + the code's own conventions): shared code behind
seams, no platform conditionals/literals in shared code, single-sourced lists, checked results
(no silent success), descriptor-based/no-follow file work with caps (NanoArchive, NanoFileJob,
otaUnpackPackage are the exemplars), header-only plain-C++ rule headers for shared logic.

---

## NEW findings

### A1. HIGH — FakeJNI disk→RAM rename deletes the source after an unchecked copy (data loss)
- Evidence: `nano/FakeJNI.cpp:549-566` — `read()` error (`r <= 0`, line 560) is treated as EOF,
  `pwrite()` result ignored (line 561), then `unlink(from)` (line 565) and `JNI_TRUE` returned
  unconditionally. Sibling in the same function, RAM→disk (`:542-547`), correctly checks
  `ramMaterialize()` and propagates failure; `ramMaterialize` itself checks short writes.
- Pattern violated: checked results / no silent success; the file's own sibling path.
- Scenario: DraStic renames a save/state file into a RAM-state path on a failing/full SD card;
  a short read or failed `pwrite` (memfd ENOSPC under memory pressure) silently truncates the
  RAM copy, the on-disk original is unlinked, and the caller is told the rename succeeded.
  The save is gone with no error anywhere.
- Fix: loop `pwrite` until complete, treat `r < 0` as failure, verify copied size == source
  size before `unlink`, return `JNI_FALSE` and keep the source on any failure. Effort S.
- Siblings: `nano/FakeJNI.cpp:277` `mkdir(dir, 0777)` in `ensureParentDirs` (world-writable
  dirs created as root for emulator paths; umask may save it, the mode asked for is still
  wrong — use 0770/0755 to match the rest of the tree).

### A2. MEDIUM — LibretroRunner::readFile ignores short reads; zero-padded ROM/state trusted
- Evidence: `nano/LibretroRunner.cpp:80-91` — single `read(fd, data.data(), st.st_size)`
  (line 87), return value discarded; buffer pre-sized to `st_size`, so a short read leaves a
  zero tail indistinguishable from real data. No size cap either (a multi-GB file is resized
  whole into an `mlockall` process).
- Pattern violated: checked IO; every other reader in the batch loops or caps
  (e.g. NanoScrapeQueue 0600/capped, NanoI18n capped read).
- Scenario: quick-resume state or ROM on a card that returns a short read (EIO mid-file,
  file truncated concurrently) is handed to the core / RZIP parser as valid; best case a
  corrupt-state crash in-process (Nano dies, not just the game), worst case silent state
  corruption saved back over the good state.
- Fix: loop until EOF/error, resize to bytes actually read, return empty on error; cap at a
  sane state/ROM-preview size. Effort S.
- Siblings: same shape hunted batch-wide — this was the only bare unchecked `read()` into a
  pre-sized buffer; `fread` loops elsewhere check `ferror` (NanoOtaCheck) or length.

### A3. HIGH — Full-size stb_image decode before any dimension cap at 3 of 4 call sites (OOM in a root, mlockall'd process)
- Evidence: the capped exemplar is `nano/NanoMenuPS3Icons.cpp:564-567` (`stbi_info` first,
  rejects >4 MP, then `stbi_load`). The siblings load first and downscale after:
  `nano/NanoThemeEngine.cpp:1173` (`esdeArtDecodeStb`, then copies `w*h*4` again),
  `nano/NanoMenuScraper.cpp:740` (`scraperDecodeRGBACpu`, `maxDim` applied only after the
  full decode), `nano/NanoMenuPS3Menu.cpp:9425` (cinfo background, no cap at all).
  Vendored decoder is `nano/stb_image.h:1` v2.27.
- Pattern violated: missed sharing (one correct helper, three open-coded copies) + the
  batch's own cap-before-alloc convention (NanoArchive CappedFdWriter, NanoScraper byte caps).
- Scenario: a downloaded theme / scraped boxart / user photo that is a small file declaring
  e.g. 30000×30000 (a few-KB PNG/JPEG) forces a ~3.6 GB RGBA allocation (twice, with the
  copy) in gammaos-nano, which runs as root with `mlockall(MCL_CURRENT|MCL_FUTURE)`
  (`nano/main.cpp`, `nano/gammaos-nano.rc:42-47`). Result is OOM-kill of the sole home/
  overlay process from merely browsing a gamelist — no launch needed. Theme art is
  remote-supplied (see A6), so this is reachable with third-party content.
- Fix: one shared `decodeArtCapped(path, maxPixels, maxDim)` in a header (the PS3Icons
  logic), used by all four sites; `stbi_info` gate before every `stbi_load`. Effort S–M.
  Separately, track stb_image v2.27 age (2020) as a vendored-dependency update item.
- Siblings: `NanoThemeEngine.cpp:1259` `stbi_load_from_memory` (same missing gate);
  AImageDecoder path in the same file does set a target size — the pattern exists.

### A4. LOW — One global `rand()` seeded once from uptime, shared by shuffle/greetings/random-game
- Evidence: `nano/NanoMenu.cpp:219` `srand(elapsedRealtime())` is the only seed;
  consumers `nano/NanoMenuMusic.cpp:1031` (shuffle), `nano/NanoMenuSetupWizard.cpp:174,1256,1258`
  (greetings), `nano/NanoThemeEngine.cpp:6387` (random game), `NanoMenuEffects.cpp:40`.
- Pattern violated: shared mutable global with no owner; each feature's sequence depends on
  how many draws every other feature made (music shuffle order changes if the wizard ran).
- Scenario: not a security issue; reproducibility/debuggability only — a reported "shuffle
  repeats" or greeting sequence cannot be reproduced, and early-boot `elapsedRealtime()`
  seeds are low-entropy, so first-boot greetings/shuffles are near-deterministic across units.
- Fix: per-feature `std::mt19937` seeded from `random_device`/time+pid, or a tiny shared
  `NanoRng` header. Effort S.

### A5. MEDIUM — Online OTA path is dead-but-compiled and weaker than its storage-media sibling; re-enabling it as-is ships zip-slip + unauthenticated staging
- Evidence: `nano/NanoOtaCheck.h:44` `kOnlineOtaEnabled = false` gates both entry points,
  but the full implementation compiles and links. Inside it: download verified only by
  byte-size equality (`nano/NanoOtaCheck.cpp:603`), no hash/signature; extraction via
  external `/system/bin/unzip -o` into the package dir (`:621`) with no member-name
  validation; "verified" means only `manifest.json` exists (`:639-648`). The storage-media
  sibling in the same file, `otaUnpackPackage` (`:700ff`), does all of this right:
  `safeMemberName`, O_EXCL|O_NOFOLLOW 0600, free-space check, 0700 dirs.
- Pattern violated: two implementations of one operation, the safe one newer; dead code
  that is one constant-flip away from live (the constant's name invites exactly that flip).
- Scenario: whoever re-enables online OTA (a one-line change the header frames as a build
  toggle) inherits: a compromised/MITM'd update host or a redirect to a hostile zip whose
  `../` members unzip writes outside `/data/gammaos_ota/package` as root, and a staged
  package accepted with no integrity check beyond size + manifest presence.
- Fix: delete the online path or reimplement staging on `otaUnpackPackage` + a manifest
  hash check before flipping the constant; add a comment/test pinning that. Effort M
  (S to delete).
- Siblings: `removeTree`/`mkdirs` shell out to `/system/bin/rm -rf`/`mkdir -p`
  (`NanoOtaCheck.cpp:244-251`) while the sibling uses syscalls — same split.

### A6. LOW — ES-DE theme install trusts the list's repo URL and a >1000-byte file as download success
- Evidence: `nano/NanoEsdeThemeDownload.h:66-68,265` — a download "counts" when the file
  exceeds `kMinZipBytes` (1000), whatever the transport code; `zipUrls()` builds archive
  URLs from the list-supplied `url` with no scheme/host validation, and `parseList`
  validates `reponame` (good) but not `url`.
- Pattern violated: silent-success class (known shape, new instance); validation applied
  to the folder name but not the fetch target.
- Scenario: a themes.json entry (remote, or via the `persist.gammaos.nano.esde.themes_url`
  override) pointing at an internal/plain-http URL is fetched by the system-network seam;
  a >1 KB error page is accepted as the zip and only fails later at extract with a
  misleading error. Impact bounded by NanoArchive's hardened extractor (verified:
  `..`/absolute refused, descriptor walk, size/free-space caps).
- Fix: require `https://` (and ideally the two known git hosts) in `parseList`; treat
  transport failure + small file as failure, keep size as a secondary check. Effort S.

### A7. MEDIUM — nano-ce-unlock.sh: saved credential in argv, result ignored, stale credential never cleared
- Evidence: `nano/nano-ce-unlock.sh:21` reads `/data/system_de/0/nano_credential` into a
  shell variable; `:40` passes it as `locksettings verify --old "$CRED"` — visible in
  `/proc/<pid>/cmdline` to any process that can read it while it runs; the verify exit
  status is discarded and success is inferred only from polling `ce_available`; on timeout
  it logs and exits 0, leaving the stale credential file in place to be retried every boot.
- Pattern violated: secrets handling (compare gen_ss_creds/A14, which is careful) and
  silent success (exit 0 on failure, so init cannot tell).
- Scenario: any app/process able to read cmdlines during the boot window recovers the
  user's lock credential — the one secret that unlocks CE storage; and after a PIN change
  the dead credential is presented at every boot forever (lockout-counter risk depending
  on locksettings policy), with no self-healing.
- Fix: feed via stdin/fd if locksettings allows, else accept and document; check the verify
  result; delete/rotate the saved credential after a definitive rejection. Effort S–M.
  (Whether cmdline is actually readable by apps on this build is a device check — flagged,
  not verified here.)

### A8. LOW — joypad_uevent_fixup.sh hardcodes event3 and re-emits add for every input device
- Evidence: `nano/joypad_uevent_fixup.sh:38` success = `/dev/input/event3` exists;
  the loop writes `add` to every `/sys/class/input/event*/uevent` once a second for 30 s.
- Pattern violated: device-specific constant in a shared boot script (the batch otherwise
  goes through per-device tables, e.g. NanoDeviceKeys); shotgun uevent re-emission.
- Scenario: on a device where the built-in pad is not event3, the script either exits
  early on an unrelated device's node (pad still missing) or burns the full 30 s
  re-adding every input device each second (ueventd churn during boot, the very flood
  the header comment blames for the original drop). Exit 0 either way hides it.
- Fix: match the pad by name/phys via `/sys/class/input/event*/device/name`, re-emit only
  that one, exit non-zero on deadline. Effort S.

### A9. LOW — thimsy-dexopt.sh: one-shot flag + hardcoded speed list are second hand-maintained lists
- Evidence: `nano/thimsy-dexopt.sh:7,28` — `persist.thimsy.dexopt_done` makes it run
  exactly once ever; the `SPEED` package list is hand-maintained in the script.
- Pattern violated: second hand-maintained list (known class, new instance); one-shot
  state with no invalidation.
- Scenario: an emulator installed/updated after the one run, or added to the shipped set
  in an OTA, never gets speed dexopt (slow first launches forever, no signal); a package
  renamed upstream silently drops to `verify`. Nothing re-arms the flag.
- Fix: derive the speed set from the emulator definitions / a shipped list file, and key
  the done-flag to a hash of (installed set + list) instead of a boolean. Effort S–M.

### A10. LOW — GammaEqDsp.h is a self-declared verbatim copy of GammaEQ modules
- Evidence: `nano/GammaEqDsp.h:3` "The chain below is a verbatim copy of the GammaEQ
  modules in …"; 490 lines, property-driven (`property_get`/`atof` per parameter,
  e.g. `:96,101,216`).
- Pattern violated: shared code copied instead of shared (Michael's missed-sharing axis);
  untyped property parsing with `atof` (garbage → 0.0, silently a different EQ).
- Scenario: a GammaEQ fix/tuning change lands in the original and not here (or vice
  versa); drastic-nano audio diverges from system audio with no test able to catch it
  because the copy has no sync check.
- Fix: extract the DSP chain into a shared header both sides include (the NanoPad*/
  NanoTriggerKeys rule-header pattern), or add a checksum/sync ratchet test. Effort M.

### A11. MEDIUM — NanoMenu god-object: 7,576-line header, 57 TUs include it, ~2,941 method declarations
- Evidence: `nano/NanoMenu.h:193` single `class NanoMenu`; 57 of this batch's files
  `#include "NanoMenu.h"`; the PS3 menu alone is `nano/NanoMenuPS3Menu.cpp` at 20,037
  lines, render 8,522, overlay 5,413, input 4,729, XMB 5,326 — all methods of the one class.
- Pattern violated: architectural pattern break at the centre — the newer code extracts
  rule headers/seams, but every menu feature still accretes state+methods onto NanoMenu,
  so any feature touches the same header (rebuild blast radius), the same object lifetime
  (detached threads capturing `this`, A12), and the same lock/flag space.
- Scenario: concrete, recurring: a settings/overlay/music change recompiles 57+ TUs;
  feature state (music, scraper, OTA, syncthing, shares…) shares one object, so
  use-after-teardown and flag-collision bugs are a property of the structure, not of any
  one feature. This is the root that A12 and several KNOWN items grow from.
- Fix: incremental, by reachability (per prior report: never sweep): extract per-feature
  state structs owned by NanoMenu (music/scraper/ota/syncthing first — they already have
  their own .cpp), move their declarations out of the header. Effort L, incremental.
- Siblings: `NanoMenuPS3.h` (22 includers), `NanoPlatform.h` 1,133 lines (K5).

### A12. MEDIUM — 182 detached threads, many capturing raw `this`, no common lifetime discipline
- Evidence: 182 `.detach()` in the batch (PS3Menu 23, Overlay 23, Settings 21,
  DrasticRunner 19, Video 16, NanoMenu 15…); `std::thread([this]{…}).detach()` is a
  recurring shape, while a minority use the `mWorkerExit.enter()` guard
  (`nano/NanoMenuMedia.cpp:164`, `NanoMenuMusic.cpp:955`, `NanoMenuNdsBanner.cpp:246`)
  or generation counters (`NanoMenuOta.cpp:471,511,596`).
- Pattern violated: three lifetime disciplines (guard / generation / nothing) for one
  problem — missed sharing of the guard that already exists.
- Scenario: a detached worker outliving its NanoMenu (overlay teardown, mode switch,
  process re-exec paths) dereferences freed `this`; the guarded sites prove the hazard
  is real and known, the unguarded ones rely on "process never really dies" — true until
  the overlay/home split and restart paths exercise it.
- Fix: ratchet — new detached threads must take `mWorkerExit.enter()` or a generation;
  convert the unguarded `this`-captures file by file. Effort M, incremental.
- Note: extends the prior report's settings-refresh instance to the whole batch.

### A13. LOW — nano/sync.txt is a 1,981-line device log dump committed as "docs"
- Evidence: `nano/sync.txt:1-3` logcat output (`09-23 02:47:42… GammaOSNano: …`), no
  reference from code or docs in the batch.
- Pattern violated: repo hygiene / data disposition; logs in-tree go stale and can carry
  device-identifying detail.
- Fix: delete, or move the one useful excerpt into the doc that needed it with a date.
  Effort S. Siblings: `MUSIC_PLAYER.md`/`XMB_OPTIONS.md` reference `/work/ps3/xmb-app/`
  paths that exist on one machine only — same provenance-rot class, lower stakes.

### A14. LOW — ScreenScraper dev credentials: XOR obfuscation is the only protection, by design but worth stating plainly
- Evidence: `nano/gen_ss_creds.py` XORs devid/devpassword against a random 32-byte key
  and splits each in two; the key ships in the same generated header/binary
  (`NanoScraperDevCreds.h` includes it via `__has_include`); `.gitignore` correctly keeps
  both files out of the repo, generator chmods 0600 and refuses quote/backslash in
  softname. The header comment is honest that this only avoids readable strings.
- Pattern: not a bug — a stated tradeoff. Recorded so it is a decision, not an accident:
  anyone with the image can recover the developer credentials in minutes; if ScreenScraper
  rate-limits/bans by devid, one extraction burns it for every unit.
- Fix (if ever): per-device provisioning or a proxy; until then, no change. Effort —
  (documented acceptance).

### A15. LOW — Build: CMake correctly single-sources from Android.bp, but the batch is classified/scattered in ways that hide drift
- Evidence: `nano/CMakeLists.txt:179-202` parses cflags/source lists out of
  `nano/Android.bp` (all 154 batch .cpp listed there; verified none missing) and strips
  `-Werror` for the GCC device build while unit tests keep it. `CMakeLists.txt` itself is
  classified `docs` in the batch list, and `TEST_MAPPING` lists 7 host tests.
- Pattern: the single-sourcing is the good pattern; the residual risk is the known one
  (K/CI: firmware Clang/bionic never compiled in CI, `-ffast-math` in Android.bp:20,956
  with a dedicated fastmath test target — good — but only for NanoJson).
- Scenario: a `-ffast-math`-sensitive check (`isnan`/`isfinite`) added outside NanoJson
  compiles clean on host, folds away on device. The Android.bp comment at :946 shows the
  hazard is known for one file.
- Fix: grep-ratchet `isnan|isfinite|isinf` in nano/ against an allowlist, or scope
  `-ffast-math` to the TUs that need it. Effort S.

### A16. LOW — gammaos-nano runs as root with a broad capability set; every parser in this batch is therefore root-reachable
- Evidence: `nano/gammaos-nano.rc:42-47,74-76` `user root`, groups incl. `media_rw
  sdcard_rw everybody external_storage readproc inet`, capabilities incl. `SYS_ADMIN
  SYS_PTRACE SYS_CHROOT DAC_OVERRIDE CHOWN`; header comments justify each (binder,
  /proc visibility, suspend). `nano/main.cpp:982ff` is the entry.
- Pattern: not a new bug — the blast-radius multiplier for A1/A3/A5 and every media/
  theme/archive parser in the batch (all run in this process). Recorded because the
  file-by-file view makes it concrete: AVI/TS/DVB/MKV parsers, stb_image, theme XML,
  scraper JSON all parse third-party bytes as root.
- Fix: long-term, drop to a dedicated uid with the specific groups/caps, or move
  untrusted parsing (scraper worker already is a separate process — the model) out.
  Effort L; interim, A3's caps are the cheap mitigation.

### Also verified good in this batch (no finding, pattern exemplars)
- `NanoArchive.cpp`: `..`/absolute entry names refused, descriptor-relative walk,
  capped writers, free-space pre-check, rollback — the extraction standard A5/A6 should meet.
- `NanoJson.cpp`: depth cap, strict number grammar (strtod never sees hex/inf/nan),
  lone surrogates → U+FFFD. `NanoI18n.cpp`: translation format-string conversions must
  match the English key (incl. `%n` class) before use; locale code path-validated; capped read.
- `NanoScraper.cpp`: https/http-only, redirect protocols pinned, byte caps per kind
  (32 MB API / 512 MB manual / 1 GB video), low-speed timeout. `NanoScrapeQueue.cpp`:
  0600 files, run-token validation, ledger. `NanoSyncthing.cpp`: API key from config,
  loopback REST, LAN GUI requires password ≥4 (`NanoMenuSyncthing.cpp:813`).
- `NanoFileJob.cpp`: descriptor walk, links never followed, sockets/FIFOs skipped and
  never deleted by Move. `NanoBiosWorker/Catalog`: SHA-1/MD5 recognition, manifest checks.
- Rule headers (`NanoPadMerge.h`, `NanoTriggerKeys.h`, `NanoBackHold.h`, …): header-only
  plain C++, shared with padd/Android — the pattern A10/A11 should converge to.
- Helper duplication (known class, quantified here): `trim` reimplemented in 11 files,
  `lower` in 10, `baseName` 7, `readSmall` 6, `dirOf`/`endsWithNoCase`/`readFile` 5 each;
  1,018 distinct property-name literals in the batch, 18 used in ≥5 files
  (`sys.boot_completed` in 18). A `NanoStr.h`/`NanoFs.h` + typed property constants is
  the standing refactor (prior report Phase 4); counted here as KNOWN-class, not new.

---

## KNOWN (prior PR #160 report) — re-confirmed in this batch's files, not re-litigated

- K1. HIGH Overlay SF wait unbounded: `nano/NanoMenu.cpp:1098` `while (sm->checkService(sfName) == nullptr)`
  with log-only progress, no timeout/`available()` gate. (Prior §1, top-3.)
- K2. HIGH Kill All/Kill Background false success on Linux: `nano/NanoMenuOverlay.cpp:2716-2787`
  (prior §1, top-4); `Apps::forceStop` no-op vs file-mutation callers incl.
  `nano/NanoSdMove.cpp` invariant (prior top-5).
- K3. MEDIUM Duplicated setting definitions, divergent defaults: e.g.
  `persist.gammaos.rgb.scale_with_brightness` default `"false"` at
  `nano/NanoMenuSettingsTree.cpp:647` vs `"1"` at `nano/NanoMenuPS3Menu.cpp:10789`
  (and written as `"0"`/`"1"` at PS3Menu:3789,13775); `ui_night_mode` `"2"` (SettingsTree:255)
  vs `"1"` (PS3Menu:10450). (Prior §5.)
- K4. HIGH Systems/categories load-failure reseed overwrites user data:
  `nano/NanoMenuXmb.cpp` (prior §5, top-8; line refs there).
- K5. MEDIUM-HIGH Two parallel seam systems, NanoPlatform frozen:
  `nano/NanoPlatform.h` 1,133 lines vs free-function seams (prior §1).
- K6. MEDIUM `Host::androidSteps` bool bundles behaviours: `nano/NanoHotkeys.h:83` (prior §1).
- K7. MEDIUM Android model leaking through shared code: 352 `/data` + 76 Android-tool
  literals ratcheted, ~1,345 property calls; this batch holds most of them
  (NanoMenuPS3Menu 778 platform refs, NanoMenuOverlay 575, NanoMenu 458, DrasticRunner 481
  by this review's count). Safety by shell-gate refusal, not construction. (Prior §1.)
- K8. MEDIUM Yaba/ButtonMap reader divergence + duplicated pad tables:
  `nano/NanoButtonMapReaders.cpp` (4,690 lines) vs frontend keymap (prior §4).

## Method / gaps
- Every listed file opened and assessed; >1,200-line files in sections + targeted searches
  (shell-outs, detached threads, unchecked IO, caps, property/platform literals, duplicate
  helpers). Generated tables (OSK, icons, ES-DE lists, bitmap font: ~25k lines) checked for
  generator provenance and shape, not cell-by-cell.
- No build, no device run, no fixes. Line numbers verified by reading/grep at `373eaef6`.
- Not verified: A7 cmdline readability on-device; A3 exact OOM threshold per unit RAM;
  whether `otaUnpackPackage`'s flasher validates signatures downstream of staging (A5 is
  about the staging step itself).


---

# Batch B-nano-platform-findings.md

# Batch B-nano-platform — adversarial file review findings

Commit `373eaef6bc5390799609d20c49cff524201e6a66`, 493 files. No fixes/commits.
Severity: Critical/High/Medium/Low. NEW = not in prior report
`linux-next-adversarial-review-2026-12-22.md`; KNOWN = prior theme/instance,
re-confirmed in this batch (new siblings noted as such in text).

## NEW findings

### N1 High — ShellGate routes ignore `&&`/`||`, so a guarded power command always runs
- Where: `nano/platform/linux/ShellGate.cpp:681-714` (comment 682-684 admits
  `&&`/`||` "are not told apart"); reachable from user shell commands via
  `nano/platform/linux/padshell/PadShell.cpp`.
- Pattern: shell-semantics emulation that drops control flow.
- Scenario: `getprop x || reboot` reboots although getprop succeeded;
  `setprop k v && reboot` reboots although setprop failed. The comment's
  premise (only setprop can fail) does not make `||` safe: success is the
  normal case.
- Refactor: carry separator kind in Decision commands; evaluate short-circuit
  in runRoutes (S, ~half day incl. tests). Or refuse route strings containing
  `&&`/`||` until then (XS).
- Siblings: routed setprop writes any key incl. `sys.powerctl`/persist
  secrets, bypassing Settings dispatcher (ShellGate.cpp:693-694, routeSet);
  extra args to setprop/getprop/reboot/svc silently ignored.

### N2 High — Linux Http failure log leaks URL userinfo credentials
- Where: `nano/platform/linux/HttpCurl.h:308-317`.
- Pattern: redaction by truncation at first `/` keeps authority intact.
- Scenario: failed fetch of `https://user:pass@host/x` writes
  `https://user:pass@host` to diag log, despite intent to hide tokens.
- Refactor: strip userinfo (and query) before logging; log scheme+host+port
  only (XS). Add test with userinfo URL.
- Siblings: host Http fixture rewrite forwards authority incl. port/fragment
  (`nano/platform/host/Http.cpp`); seam requestAllowed does not reject CRLF in
  headers/UA (`nano/platform/seams/Http.h`).

### N3 High — Syncthing folder validation accepts `..` traversal out of storage
- Where: `nano/platform/linux/SyncthingPathsRules.h:45-102`;
  `nano/platform/firmware/SyncthingPaths.cpp` canonicalFolderPath/
  isSupportedFolderPath.
- Pattern: prefix check without dot-segment resolution.
- Scenario: `/storage/emulated/0/../../.config` and
  `/storage/1234-ABCD/../../.config` pass as supported/removable; daemon then
  syncs (reads/writes/deletes) outside the picked storage root. Firmware:
  `/data/media/0/../../etc` similarly; `/mnt/user/evil/emulated/0`
  canonicalizes on any `emulated/` occurrence. Whole storage root also allowed.
- Refactor: resolve `.`/`..` lexically in canonicalFolderPath, reject escape
  above root, require user/volume component (S). Share one implementation
  firmware/linux/host instead of three.
- Siblings: prepareFolderDir follows symlinks, mkdir/chown races, relative
  paths create prefixes from first char (linux/host SyncthingPaths.cpp).

### N4 Medium — WifiConfig join runs on a second, throwaway LinuxNetwork
- Where: `nano/platform/linux/actions/Network.cpp:1572-1582`
  (`LinuxNetwork n(...); n.joinWithSettings(...)`),
  `nano/platform/linux/WifiConfig.cpp:36`; platform instance created in
  `nano/platform/linux/LinuxPlatform.cpp`.
- Pattern: stateful service instantiated per call; split-brain state.
- Scenario: join-watch failure tally dies with the temporary, so platform
  `wifiNetState()` never sees config-join failure cause; `joinMu_` does not
  exclude concurrent plain joins via platform Network; connected-cache diverges.
- Refactor: route seam through platform Network instance (add method to
  nanoplat::Network or a shared singleton with same Options) (S-M).
- Siblings: net-wifi.mk links WifiConfig.cpp "so it is compiled (no test
  calls it)" — this path is untested; bt-agent.mk same for BtPairing.cpp.

### N5 Medium — Re-joining a saved network with weaker security keeps old credentials
- Where: `nano/platform/linux/actions/Network.cpp:655-714` fieldsToSet only
  sets new fields; never clears psk/wep_key0/sae_password/id_str.
- Pattern: partial update of a credential record.
- Scenario: WPA/WEP network re-joined as open/OWE retains old PSK in saved
  wpa config (persisted by SAVE_CONFIG); downgrade does not forget secret.
  Also SELECT_NETWORK failure ignored, SAVE_CONFIG failure still returns
  join success; invalid security defaults to open and ignores password.
- Refactor: clear credential fields not in new security class before
  SET_NETWORK; check SELECT/SAVE results (S).
- Siblings: firmware WifiConfig unknown security defaults open, key sent for
  invalid security (`nano/platform/firmware/WifiConfig.cpp:66-67` area);
  duplicate saved SSIDs first-wins; wifiLists up to 2 wpa requests/network
  unbounded caller block.

### N6 Medium — Firmware bridge false-confirmation fixed for forget, not siblings
- Where: `nano/platform/firmware/SystemActions.cpp:45-95`; comment at 53ff
  admits nanoNetBridgeCmd is fire-and-forget, returns true if bridge up.
- Pattern: recognized bug fixed at one call site only.
- Scenario: setWifiEnabled/setBluetoothEnabled/connectBluetooth skip fallback
  when bridge merely accepted the verb; radio state silently not changed.
  connectBluetooth fallback toggles whole radio, dropping other connections.
- Refactor: confirm via state readback or always run fallback on no-confirm;
  make bridge API return tri-state (M).
- Siblings: timezone shell concatenation SystemActions.cpp:101-105 and
  Clock.cpp:76-94; BtPairing.cpp:38-44 mac into system(); Network MAC/PIN
  shell concatenation.

### N7 Medium — Firmware Network command runner has no timeout despite claiming one
- Where: `nano/platform/firmware/Network.cpp:55-74`.
- Pattern: documented cap not implemented; pclose blocks.
- Scenario: hung `cmd wifi`/`dumpsys` wedges caller forever; output-cap break
  still pclose-waits on writing child.
- Refactor: poll+deadline+kill like FileOps run(), or reuse one runner (S).
- Siblings: parsers truncate SSID at `[`, security misclassification,
  `"OK"` substring success, bt address validation only first 2 hex chars,
  wrong-password 700-byte window false positives, stale bluetooth_on vs
  dumpsys inconsistency, triplicated IP parsing.

### N8 Medium — Firmware Keyboards select() reports success on command failure
- Where: `nano/platform/firmware/Keyboards.cpp:54-60`;
  contract `nano/platform/seams/Keyboards.h:42-45`.
- Pattern: absence-of-error-string as success.
- Scenario: popen fails / `ime` missing / empty output => true, caller never
  retries, keyboard never selected. capture() ignores pclose status.
- Refactor: require exit 0 and non-empty/known output (XS).
- Siblings: OverlayLaunch firmware start ignores system() result
  (`firmware/OverlayLaunch.cpp:35-38`); WifiConfig always true (documented);
  ControlCenter readPanelVolumes true with fallback on popen failure.

### N9 Medium — Firmware Power brightness mirror can lose the final level
- Where: `nano/platform/firmware/Power.cpp:243-275`.
- Pattern: worker wakeup race; sPushed set before write.
- Scenario: worker exchanges pending to -1, caller queues new level while
  worker still marked running, worker clears running and exits; no later call
  => final level never mirrored. Failed `settings put` never retried because
  sPushed already stored. setBrightnessViaHal unclamped (shift/packing),
  HAL statuses ignored, static handles unsynchronized.
- Refactor: loop re-check pending after clearing running (or CV), store
  sPushed only on success (S).
- Siblings: linux Power charge `now*100` overflow, unclamped brightness,
  readAttr truncation.

### N10 Medium — Firmware EmulatorPaths mkdirsLike infinite-loops on relative path
- Where: `nano/platform/firmware/EmulatorPaths.cpp:224-254`.
- Pattern: substr(0,npos) fixed point.
- Scenario: missing relative path with no slash loops forever on caller thread.
  Also readFile unbounded after size check, versionCode shell concatenation,
  APK prefix match wrong package, cache tmp race, dsLayoutPlaces null deref.
- Refactor: require absolute or handle npos; cap read loop (XS-S).
- Siblings: linux EmulatorPaths readPlain unbounded growth, replacePlain
  predictable tmp/no dir fsync/mode incl. setuid preserved, plainFileIo
  traversal, biosLayoutFor null deref + ScummVM last-wins inconsistency.

### N11 Medium — Firmware FileOps: timeout ignored for most ops; waitpid error = success
- Where: `nano/platform/firmware/FileOps.cpp:59-146`;
  contract `nano/platform/seams/FileOps.h:40-42`.
- Pattern: Options honoured only on restorecon path.
- Scenario: makeDirs/removeTree/moveTo/chown ignore timeoutMs; no-timeout
  waitpid non-EINTR failure (ECHILD) exits loop with status 0 => success.
  Dash-leading paths not `--`-guarded; child log-open failure inherits
  stdout/stderr.
- Refactor: pass timeout through all ops, treat waitpid error as failure,
  add `--` where supported (S).
- Siblings: linux/host FileOpsPosix.h moveTo replaces empty dest dir contrary
  to seam comment; fixOwnership true for nonexistent path; removeTree
  dir-swap race.

### N12 Medium — Firmware Http: unbounded headers, cancel/timeout not enforced after spawn
- Where: `nano/platform/firmware/Http.cpp:149-343`.
- Pattern: caps applied to body only; SIGTERM without escalation.
- Scenario: headOnly accumulates headers unbounded (maxBytes ignored);
  pump/watchFile break to blocking waitpid, cancel unchecked, child ignoring
  SIGTERM hangs caller; download truncates destination in place (documented
  divergence from linux/host .part).
- Refactor: cap headers, SIGKILL after grace, poll cancel in finish (S-M).
- Siblings: linux Http .part predictable symlink-follow, concurrent same-path
  race, no dir fsync, get() swaps body on failure, setopt failures ignored.

### N13 Medium — Host DrmHost blit semantics differ from real NanoMenuDrm
- Where: `nano/platform/host/DrmHost.cpp:396` blitAhbToDrmBuffer.
- Pattern: fake API with different units.
- Scenario: real ahbStride is bytes, rotation degrees 90/180/270; host treats
  stride as pixels (*4) and rotation as quarter-turns (&3). Any host caller
  gets wrong image; margins not cleared. Also capture w*h*4 uncapped
  (~1 GiB at config max), symlink-follow capture file, occupied-slot alloc
  leaks GL objects, flip of never-allocated slot.
- Refactor: match units or assert-never-called; cap capture (S).
- Siblings: FakeDisplay startScanout fd leak ambiguity; FakeEvdev ioctl
  variadic/zeroed-abs/inode-cache staleness.

### N14 Medium — Host Updater predictable tmp dir + symlink truncation
- Where: `nano/platform/host/Updater.cpp:39` and prepare().
- Pattern: predictable path, mkdir ignored, fopen follows symlink.
- Scenario: pre-planted `$TMPDIR/nano-host-update/manifest.json` symlink is
  truncated/written through. Host/test-only, but pattern copies to linux
  Updater writeFileAtomic tmp symlink + no fsync, TOCTOU prepared file swap
  after confirm, no hash in confirm JSON, empty family matches.
- Refactor: mkdtemp/O_NOFOLLOW, verify hash at stage (S).
- Siblings: Screenshot/ShaderCompile/EmulatorPaths predictable tmp files.

### N15 Medium — PadOpen take() race clears an unseen new request
- Where: `nano/platform/linux/PadOpen.cpp:33` take(); PadOpenKey.h.
- Pattern: read-then-clear non-atomic on shared key.
- Scenario: padd writes new request between get and clear; take clears it
  unseen, button press lost. pending() counts stale/malformed.
- Refactor: compare-and-clear via sequence, or clear only exact value read
  if store supports it; else re-read after clear and restore (S).
- Siblings: SessionKeyWatch serial ABA/coalescing; ControlKeys reset
  property_set failure may lose next identical trigger.

### N16 Medium — OverlayLaunch close timeout reports Ended while game may live
- Where: `nano/platform/linux/OverlayLaunch.cpp` closeForSwitch/start;
  contract `nano/platform/seams/OverlayLaunch.h:57-67`.
- Pattern: timeout mapped to terminal state.
- Scenario: stage slow > timeout => Closed::Ended, caller proceeds as if
  launch ended/switch safe while old game still running; start(parkOld)
  park failure sends close, ignores result, returns true; stage connect no
  timeout, reply truncated 1023, error/status substring matching,
  startedDrawn accepts any nonempty pid string.
- Refactor: distinct Timeout result or keep polling with caller deadline;
  exact state parse (S-M).
- Siblings: GamePause gate send failure leaves paused_=true with gate open;
  setGate replacement while paused never closes new/opens old.

### N17 Medium — Display followRoute fallback poisons same-connector retry
- Where: `nano/platform/linux/display/Display.cpp:347` followRoute.
- Pattern: requested == current treated as no-move even if current is fallback.
- Scenario: connector named, fails to light, falls back to panel; same
  connector renamed/replugged later is "no move", pending cleared, never
  retried. Route change during release/reacquire cleared; colourTick clears
  pending while released; applyColour failure no retry; second display never
  gets colour hook; raw-pointer frameHook/homeScreen UAF race.
- Refactor: track lit vs requested separately (S).
- Siblings: DisplayKms global hooks never cleared, held mode index unchecked,
  panelMain passes connector!=0 not lit; SecondScreenSeam available() always
  true, stale sTarget, env lease fd trusted, present true on flip failure.

### N18 Medium — Media HwDecode permanently disables codec after transient failures
- Where: `nano/platform/linux/media/HwDecode.cpp` choose/report counters.
- Pattern: monotonic failure counters, no decay/reset on success.
- Scenario: few transient open/decode failures => hardware codec off for
  process life. codecIndex unchecked enum OOB; first-fitting decoder ignores
  profile/level/chroma/ref frames; settings/probe read once.
- Refactor: decay/reset on success, bounds-check codec (S).
- Siblings: HwDecodeFfmpeg permanent device-creation failure, crop ignored,
  borrowed plane fds undocumented; V4l2Probe opens /dev/video0..63 RDWR,
  discrete sizes collapsed to min/max box; NanoAc3 swr not flushed, EAGAIN
  packet dropped.

### N19 Medium — GlConsumerLinux raw-pointer registry ABA + success on failed frame
- Where: `nano/platform/linux/media/GlConsumerLinux.cpp` stateOf/
  updateTexImage/queueFrame.
- Pattern: raw pointer identity, Android-model emulation in platform layer.
- Scenario: stateOf returns pointer after unlocking map; destructor can
  delete concurrently; window pointer reuse delivers to wrong sink;
  updateTexImage returns OK on import/copy/draw failure (stale frame
  indistinguishable); EGLImage handle ABA; queueFrame null deref.
- Refactor: shared_ptr state, unregister in surface dtor, propagate error (M).
- Siblings: MediaSink window registry ABA, SwsCache thread assumption;
  PrimeFrame modifier inheritance guess; YuvCopy incomplete GL restore.

### N20 Medium — Launcher running-emulator identity trusts definition key + pid only
- Where: `nano/platform/linux/Launcher.cpp` runningEmulatorsAt/emulatorIdFor
  (approx. lines 1550-1620), commit/launch/startChild.
- Pattern: pid+property as identity, no exe/start-time check.
- Scenario: pid reuse or stale definition key reports wrong emulator running
  (hotkey provisioning then skips/does edits wrongly); emulatorIdFor only
  checks launch[0] argv, basename retroarch false-positive; commit property
  failures ignored, written_ stale; requested_ set before plan success;
  contextNow consumes resume flag before launch known good (see K9);
  prepareAutoconfig marker written even if shipped dir missing/0 linked,
  wrong existing symlink counts, unlink can delete regular padd profile file;
  orient file unbounded + env override; launchRotation negative modulo.
- Refactor: verify exe or /proc starttime against definition; check all
  entries; only mark linked when >0 (S-M).
- Siblings: firmware Launcher argv0 package spoofing, unbounded cmdline;
  host FakeLauncher app_launched set on failed launch, debounce suppresses
  retry after failure.

### N21 Medium — Same-uid socket hook replacement (overlay plane + rescue)
- Where: `nano/platform/linux/display/DisplayOverlayPlane.cpp` accept path;
  `nano/platform/linux/rescue/RescueSocket.cpp` ctor/accept.
- Pattern: peer authenticated by uid only; hello pid unchecked vs SO_PEERCRED.
- Scenario: any same-uid app/game process replaces real hook, sends
  buffers/path/shader mirrors, or disconnects it; rescue socket ctor unlinks
  any existing file at path, chmod 0660 after bind window; geometry change
  without buffer invalidation; MSG_TRUNC/CTRUNC unchecked, fd leak;
  unbounded jobs queue with fds => memory/fd exhaustion; sendVerb newline
  injection; present true before frame line sent.
- Refactor: check peer pid against expected stage/game pid, bound queues,
  validate geometry/stride (M).
- Siblings: WpaCtrl predictable /tmp client socket squat, stale reply reuse;
  InputPolicy unbounded drain, packet player code unbounded.

### N22 Medium — Firmware GamePause markers/recovery state fragile
- Where: `nano/platform/firmware/GamePause.h` + GamePause.cpp (batch firmware
  GamePause files).
- Pattern: predictable marker files, single-slot state, record-before-action.
- Scenario: /data/local/tmp markers O_TRUNC no O_NOFOLLOW, partial write, no
  fsync; freeze succeeds but marker fails => crash leaves process frozen;
  lifecycle record before toggle => recovery toggles playing game to pause;
  undo returns kOk despite failures; overlapping holds overwrite toggled_/
  stopped_; pid reuse/spoofed argv0 signals innocent process; dumpsys popen
  no timeout wedges worker; held() stale while pause in flight.
- Refactor: O_NOFOLLOW+fsync, per-target state map, record after action with
  intent/confirm pair, starttime-checked pids (M-L).
- Siblings: linux GamePause gate/state issues N16; host FakeGamePause
  single target, closeGame leaves held, no mutex.

### N23 Low — Scraper credentials in persist.props plaintext via settings rows
- Where: `nano/platform/linux/Settings.cpp` + settings.d fragments
  (sspass/ssuser/tgdbkey rows).
- Pattern: secrets in general settings store, unlike ShareSecrets handling.
- Scenario: persist file reader gets scraper password/API key; prefix rows
  duplicate/shadow, rowProblem does not forbid linuxKey pointing at ro./sys
  control keys, AsIs empty-read inconsistency, second Capabilities instance
  duplicates observers, radio write true once queued.
- Refactor: move to secret store, forbid control-key targets in rowProblem (S-M).
- Siblings: known shares prefix K6; BT pairing PIN in property store
  plaintext (`sys.thimsy.bt.pair_cmd`, Network.cpp).

### N24 Low — Seam header contract drift / missing nullability & threading terms
- Where: `nano/platform/seams/ControlCenter.h:41-42` (Linux screenshot "none
  yet" — now implemented, parity-09), `seams/Pdf.h:55-60` pdfPageFit
  (null w/h, NaN/inf/negative box, zoom!=0/1 treated as 2),
  `seams/MonitorModes.h:42` displayCommand null verb/out unchecked in
  firmware/host/linux impls, `seams/Hud.h:57` take(out) unchecked,
  `seams/MenuFeed.h:69` readMenuFeed null out into policy,
  `seams/SecondScreen.h:72-85` poll/create null out.
- Pattern: README requires thread/blocking/platform terms; nullability and
  ownership still implicit, impls deref.
- Refactor: state non-null preconditions or check; fix stale ControlCenter
  text (XS-S).
- Siblings: Debug.h setPasswordSetForTest/TouchViz setNanoDrawsForTest test
  hooks in production seam surface; SysSeams test hooks replace actions in prod.

### N25 Low — Test registration proves compilation, not behaviour, for several seams
- Where: `nano/platform/linux/tests/mk.d/net-wifi.mk` (WifiConfig linked, no
  test calls it), `mk.d/bt-agent.mk` (BtPairing linked to compile),
  `mk.d/media.mk` (media_test omitted without FFmpeg 7, info only),
  `mk.d/pdf.mk` (archiverar_test omitted without libarchive),
  `mk.d/second-screen.mk` (SecondScreenSeam.cpp not built, G10 syntax only),
  `tests/ac3frame_test.cpp:18` + yuvlayout_test stale "not compiled yet".
- Pattern: silent/conditional coverage; linked-not-called.
- Scenario: N4 path and BtPairing seam can regress with green check.
- Refactor: call seams with fake Options; fail CI if optional deps missing
  where image requires them; delete stale comments (S).
- Siblings: platform.mk check counts only summary line; duplicate test names
  across suites (display/emulators/rgb_follow) blur failure attribution.

### N26 Low — Host fake internal inconsistencies hide production paths
- Where: `nano/platform/host/EmulatorPaths.cpp` (romSeedWriter true but
  installed/ready false, files empty), `host/ShaderCompile.cpp` (GammaShader
  Android path, RetroArch Linux paths), `host/FakeExternalPads.cpp`
  available true/empty + assign always true, `host/FakeFactoryReset.cpp`
  restoreDefaultsErases true vs firmware false, `host/GameMenu.cpp` present/
  run always true vs firmware false, `host/ControlCenter.cpp` canScreenshot
  true but volumes false, `host/HostConfig.cpp` unexposed FakeEmulatorsConfig
  fields + unvalidated duplicates/ranges, `host/HostControl.cpp` unbounded
  pending line, strtoull overflow, octal feed numbers.
- Pattern: fake state not reachable on any platform.
- Refactor: align defaults per platform profile; validate HostConfig (S-M).
- Siblings: known host-defaults-Android K4.

### N27 Low — Assorted parser/validation gaps (batch-wide)
- Where: firmware ControlCenter.cpp:91 cur>hi accepted; DeviceInfo thermal
  zones 0-11 only, negative truncation, unclamped battery, hardcoded GPU path;
  Volumes id traversal in present/absent/rawRoot, sscanf trailing junk;
  linux Volumes parseVolumesJson duplicate ids/paths, path outside /storage
  trusted, snapshot mutex held over IO; actions/Run timeout 0 kills newborn,
  deadline kills child not group; WpaJoinEvents substring events, other-SSID
  AUTH-REJECT sets wrong-password; Network probe 2040 accepted, DNS unbounded
  ignoring stop; DisplayOverlayPlane hello version any, pitch<w*4 accepted.
- Pattern: trusting internal/session/hook text without range/shape checks.
- Refactor: shared strict parsers (int, id, path) reused across platforms (M).
- Siblings: Capabilities atoi("2junk"), Panels atoi, BootMarks strtod
  NaN/inf, MonitorModes "connectedXYZ" prefix.

## KNOWN findings (prior report themes, re-confirmed)

### K1 High — Silent success on Linux (Apps/Kill/forceStop/settings)
- Where: `nano/platform/linux/Apps.cpp`, `linux/tests/apps_keyboards_test.cpp:30-56`
  (test enshrines no-op success), `seams/Apps.h:29-33`.
- Pattern/scenario/refactor: as prior report; forceStop no-op breaks
  file-mutation invariant, Kill All false success. Effort M (real close path
  or honest failure). Siblings: N8 is new instance class on firmware.

### K2 High — Screenshot fd size unvalidated / writer pile-up
- Where: `nano/platform/linux/Screenshot.cpp`, `linux/tests/screenshot_test.cpp`.
- Pattern: mmap/trust fd size, detached writers, same-second overwrite,
  stride w*4 overflow, symlink dirs, no dir fsync. Effort S-M.
  Sibling: firmware ControlCenter screencap 1s name overwrite.

### K3 Medium — Two parallel seam systems + Android model through seams
- Where: `nano/platform/seams/README.md:3-7` frozen NanoPlatform.h vs
  free-function seams; overlaps Launcher/OverlayLaunch, Display/Panels,
  Network/WifiConfig (see N4), Emulators/EmulatorPaths, Volumes/StorageNames,
  Power/PerfMode; package IDs/Settings tables/property IPC throughout.
- Refactor: converge or document ownership per overlap (L). Effort L.

### K4 Medium — Host fake defaults to Android; Linux opt-in per test
- Where: host EmulatorPaths/StorageNames/HotkeyPaths/LaunchWatch etc.;
  `seams/StorageNames.h:35-36`.
- Scenario: host scenarios pass Android spellings Linux never sees.
  Effort M. Siblings: N26 specific inconsistencies are new.

### K5 Medium — Second hand-maintained lists / duplicated tables
- Where: settings.d/eq.inc (80 lines), romseed writers, ButtonMap paths,
  Cap name lists (`host/FakeCapabilities.cpp` third list), MediaMime codec/
  MIME/container lists, Launcher kLocales vs NanoMenuStrings, controlkeys.d
  fragments. Joey64 romseed writer exclusion re-confirmed in
  `linux/EmulatorPaths.cpp` vs settings/plain-folder support.
- Refactor: generate from definitions/single table (M-L).

### K6 Medium — Settings dispatcher bypass + prefix exposes share password
- Where: `nano/platform/linux/settings.d/shares.inc:12`
  PropPrefix persist.gammaos.share. (includes .pass), direct property writes
  bypassing dispatcher in Radios/Clock/Launcher/ShellGate routeSet.
- Effort M. Sibling: N23 scraper credentials (new specific).

### K7 Medium — OverlayLayer Book committed before hook send; present counted early
- Where: `nano/platform/linux/OverlayLayer.cpp`, `host/FakeOverlayLayer.cpp`,
  `firmware/OverlayLayerSf.cpp` (unchecked width/height, getSurface deref,
  transaction statuses ignored — new specifics).
- Effort S-M.

### K8 Medium — MonitorModes marker write-failure blindness / races
- Where: `nano/platform/linux/MonitorModes.cpp`, `linux/MonitorModesSeam.cpp`
  (renderTick true while released if reacquire fails — new specific),
  firmware MonitorModes unbounded output + shell verb/args.
- Effort S-M.

### K9 Medium — Quick Resume consumed before launch known good
- Where: `nano/platform/linux/Launcher.cpp` contextNow clears
  sys.thimsy.launch.resume and qr.closed at plan time; Boot quickResumeReady
  /storage/.config and relative ROM edge cases in `linux/Boot.cpp`.
- Effort S.

### K10 Medium — Property store as untyped universal IPC; credential/control keys shared namespace
- Where: batch-wide (2,171 property matches/219 files in prior scan);
  BT PIN, share pass, scraper pass, session verbs, game pid/definition.
- Effort L (typed channels for secrets/control). Siblings N15/N20/N23.

### K11 Low — Helper duplication (fork/exec, read/write/atomic, mkdirs)
- Where: firmware FileOps/Http/Network runners; linux Launcher/Network/
  Emulators/Updater writeFileAtomic variants; triplicated StorageNames/
  ShareSecrets/Hud/StorePaths bodies host/linux/firmware.
- Effort M (one shared helper, platform shims). Siblings N7/N11/N12 bugs
  live in the copies.

### K12 Low — CI proves wrong thing: firmware/image/daemon/E2E gaps, repeated unit tests
- Where: `nano/platform/linux/tests/platform.mk` (host tests only; display
  backend/EGL/ALSA syntax-only), mk.d conditional omissions (N25 specifics).
- Effort M-L.


---

# Batch C-nano-subdirs-findings.md

# Batch C-nano-subdirs — adversarial file-by-file review

thimsy-os linux-next `373eaef6`, 507 files. Deduped against `linux-next-adversarial-review-2026-12-22.md` (earlier head `483ed0dd`): KNOWN = pattern already reported there, instance noted; NEW = new mechanism/instance.

Findings: 30 (7 high, 14 medium, 9 low; 26 NEW, 4 KNOWN). Ledger: `C-nano-subdirs-ledger.tsv` (507 rows; findings_count = findings referencing the file).

Method notes: every file individually dispositioned in the ledger; JSON/i18n/daijishou/controllers/SVG/sources validated programmatically; shade headers syntax-compiled as C11+C++; PixelGrid ASan/UBSan fuzzed (clean); shaderc front/core syntax-compiled (BackendSlang needs glslang, not run); vendored trees dispositioned for provenance/license, not line-reviewed as original code. Two candidate bugs from first pass were disproven on re-read and dropped (BSF duplicate-sample: enqueue returns on EAGAIN; ParseInt empty-string: s[1] short-circuited).

## C01 [high] [NEW] Rescue epoll error/hangup spins at SCHED_FIFO

- Where: `nano/rescue/nano_rescue.cpp:838`, `nano/rescue/nano_rescue.cpp:823`
- Pattern: Only ENODEV closes an input fd; EPOLLERR/EPOLLHUP, read()==0 and other persistent errors are ignored, and epoll_create1/eventfd/epoll_ctl failures are unchecked.
- Scenario: A revoked/unplugged evdev node stays readable-at-error forever; epoll_wait returns immediately and core.tick() busy-loops in a SCHED_FIFO, mlockall'd process, starving the system it exists to rescue.
- Refactor: Treat HUP/ERR and read<=0 (non-EAGAIN) as close; check epoll/eventfd creation and epoll_ctl results; add a tick rate limiter as belt-and-braces.
- Siblings: Devices::open1 epoll_ctl failure stored-but-never-readable; hotplug IN_CREATE open failure never retried (no IN_ATTRIB/rescan), so a node created before permissions settle is permanently missed.

## C02 [high] [NEW] Powerwatch marks devices seen before opening them

- Where: `nano/powerwatch/nano_powerwatch.cpp:97`
- Pattern: seen.insert((rdev,ino)) happens before open/ioctl classification.
- Scenario: A transient permission/ioctl failure, or a node first seen before it advertises KEY_POWER, is never rescanned; inode/rdev reuse after recreation is also missed. The long-press shutdown watcher silently has no device.
- Refactor: Insert into seen only after successful classification; retry failures on rescan; key by path+identity and drop vanished nodes.
- Siblings: Any evdev device advertising KEY_POWER is trusted (no name/bus check): a virtual/gamepad power key held 7-12s can trigger shutdown; underwaySince never resets if shutdown is cancelled, so the 60s emergency poweroff still fires.

## C03 [high] [NEW] Rescue kill/thaw by bare pid; packages.list mtime-only cache

- Where: `nano/rescue/nano_rescue.cpp:323`, `nano/rescue/nano_rescue.cpp:558`
- Pattern: pidsOfPackage returns bare pids from a /proc scan; killDirect/thawDirect act later with no start-time/identity recheck. Package list rereads only when st_mtime (1s granularity) changes.
- Scenario: Target exits and its pid is reused: rescue SIGKILLs/unfreezes an unrelated process. Same-second install/uid reuse leaves a stale uid mapping. Parse failure can replace the list with empty/partial.
- Refactor: Capture (pid,starttime) and revalidate via /proc/<pid>/stat before signalling; use mtime_ns+size+inode for the cache; keep last-good list on parse failure.
- Siblings: Known mtime-cache pattern (systems/categories reseed) in a security-critical sibling; heartbeat pid checks share the shape.

## C04 [high] [NEW] Shaderc include expansion is exponential

- Where: `nano/shaderc/Preprocess.cpp:153`, `nano/shaderc/Preprocess.cpp:196`
- Pattern: Depth is capped at 16 and cycles are rejected, but repeated non-cyclic includes are re-expanded every time with no total-lines/bytes budget.
- Scenario: A preset whose files each include the next twice yields ~2^16 expansions per pass (x64 passes): memory/time DoS inside the compile sandbox, defeating --max-mem as a graceful limit (OOM kill, no status).
- Refactor: Budget total expanded lines/bytes per pass and fail parse_fail past it; memoise file reads (already) and count expansions.
- Siblings: Reader retains every file read for the whole compile; Diagnostics warnings unbounded; 64 LUTs decoded and retained before the bundle-size check (Compiler.cpp).

## C05 [high] [NEW] Shaderc cache reuse trusts an unverified bundle

- Where: `nano/shaderc/Compiler.cpp:96`, `nano/shaderc/Cache.cpp:180`, `nano/shaderc/Cache.cpp:203`
- Pattern: cacheHas() is manifest-exists; a key hit rewrites deps/index and reports ok without parsing the manifest or checking pass/LUT files. cachePublish treats ENOTEMPTY/EEXIST on rename as success.
- Scenario: A corrupt, truncated or tampered bundle under the right key is reused forever (deps rewritten makes it look fresh); the runner then fails or draws garbage while status says ok.
- Refactor: On reuse, parse manifest and stat every file it names (sizes at least); publish via renameat2 RENAME_NOREPLACE semantics with verification of the winner.
- Siblings: ShadeCompile lookup likewise checks deps/compiler line but never parses the manifest; duplicate compiler/target lines: first wins in one reader, last in another.

## C06 [high] [NEW] GL runner assigns texture units without a cap

- Where: `nano/shade/gl/ShadeGlRunner.c:533`, `nano/shade/gl/ShadeGlRunner.c:902`
- Pattern: unit++ per sampler with no check against GL_MAX_TEXTURE_IMAGE_UNITS; caps query never reads it.
- Scenario: A preset with many LUTs/inputs (manifest allows 64 LUTs) binds units past the hardware limit: GL errors ignored, samplers read incomplete textures, wrong picture with SGR_RUN_OK possible.
- Refactor: Query max texture units in sgr_caps_query; fail create (unsupported) when a pass exceeds it.
- Siblings: Uniform arrays get one slot (elements past [0] stay default); struct uniforms and duplicate bind names are not rejected at create.

## C07 [high] [NEW] Chain byte budget excludes LUTs and mipmaps

- Where: `nano/shade/gl/ShadeGlRunner.c:1116`, `nano/shade/ShadeChainPlan.h:330`
- Pattern: scp_chain_bytes counts pass targets + history + original copy only.
- Scenario: 64 LUTs at 8192x8192 RGBA8 = 256MB each in GL memory, plus ~33% mipmap overhead on targets/LUTs, none of it against budget_bytes: the 32/128MB device budget is bypassed by exactly the untrusted input it guards.
- Refactor: Add LUT bytes (w*h*4, x4/3 if mipmapped) and target mipmap allowance to scp_chain_bytes; cap total LUT pixels in the manifest parser.
- Siblings: Pass sizes silently clamp to max_texture_size, so OutputSize lies vs the preset's scale; history target-make failure is silently skipped.

## C08 [medium] [NEW] FFmpeg extractor never flushes the Annex-B BSF at EOF

- Where: `nano/compat/src/ndk_media_ffmpeg.cpp:830`, `nano/compat/src/ndk_media_ffmpeg.cpp:866`
- Pattern: enqueue() sends through h264/hevc_mp4toannexb and returns on EAGAIN; fill() sets eof on read error without av_bsf_send_packet(NULL) drain. Send-side EAGAIN also drops the packet.
- Scenario: Buffered tail samples of MP4/MKV H.264/HEVC are lost at EOF (last frames missing); a BSF needing more input silently drops a sample mid-stream.
- Refactor: Drain BSF on EOF before declaring eof; handle send EAGAIN by receiving then resending.
- Siblings: File is 'written, not compiled yet (OA-36)' — known status, new mechanism. Audio swresampler delay likewise unflushed at EOS; AMediaCodec_delete can free under a waiter if called concurrently.

## C09 [medium] [NEW] ImageDecoder: APNG reported still; untrusted-image allocation paths

- Where: `nano/compat/src/imagedecoder.cpp:139`
- Pattern: PNG header reader checks IHDR/tRNS but not acTL; createFromFd reads up to 1GiB and reserves from sparse file size; resample intermediate is sh*dw*4 floats.
- Scenario: APNGs decode as stills with isAnimated=false; a crafted file forces huge allocation / exception across the C API (terminate) in the media path.
- Refactor: Detect acTL; cap by decoded pixels before allocating; catch bad_alloc at the C boundary and return error.
- Siblings: HEIF decoder reuse compares only codec/dims/extradata; custom data source readAt returning more than requested is trusted (ndk_media_ffmpeg).

## C10 [medium] [NEW] Shaderc allowed-roots check is TOCTOU

- Where: `nano/shaderc/SourceFs.cpp:127`, `nano/shaderc/SourceFs.cpp:170`
- Pattern: resolve() realpaths and checks roots, then read() opens by path later; no O_NOFOLLOW/openat anchoring. File can also grow after fstat: only st_size bytes read, info describes the old size.
- Scenario: A symlink swapped between resolve and read escapes the shader folders; a growing file yields a prefix whose deps size/mtime describe a different file, poisoning the cache key/deps pair.
- Refactor: Open once with O_NOFOLLOW relative to a root dirfd, fstat the fd, read to EOF and verify size; record info from the same fd.
- Siblings: Cache removeTree lstat-then-opendir has the same swap shape; writeFileAtomic tmp name is pid-predictable.

## C11 [medium] [NEW] Shade float writers are locale-dependent, parsers are not

- Where: `nano/shade/ShadeBundle.h:1058`, `nano/shade/GlobalShaderModel.h:275`
- Pattern: sb_float_text/gs_format_value use snprintf %g/%f (locale decimal point); sb_float_/gs_parse_float explicitly reject/ignore comma. The headers go to lengths to parse locale-independently (SHADE-CHAIN) but not to write.
- Scenario: In a comma-decimal locale (a game that set LC_NUMERIC, the exact scenario the parser defends against) shaderc/Nano writes manifests, .shader_params and override files its own parser then rejects or misreads as 0.
- Refactor: Format via a locale-independent path (replace decimal point, or snprintf_l/newlocale C, or integer-based formatting) in both writers.
- Siblings: shaderc Preset/Preprocess/Frontend parse floats with bare strtof (locale-dependent) — same asymmetry on the read side.

## C12 [medium] [NEW] Manifest writer does not validate what it writes

- Where: `nano/shade/ShadeBundle.h:1079`
- Pattern: sb_manifest_write interpolates source/compiler/pass-file/param-key/bind fields raw; bind kind and pass/param counts are trusted as array indices.
- Scenario: A preset path containing a newline (legal on disk) injects manifest lines; the read-back check in Compiler.cpp catches it only as an opaque internal compile_fail. A programmatic manifest with kind/count out of range reads OOB.
- Refactor: Validate fields (no control chars/spaces where the grammar forbids) and counts/kinds in the writer, returning an error; or document+assert the precondition at every constructor.
- Siblings: sb_is_bundle_file allows '.' and 'a//b' stems; duplicate pass files/aliases/bind (pass,name) pairs are not rejected by the parser.

## C13 [medium] [NEW] Retropad anchors missing from 61 core/system drawings

- Where: `nano/ps3xmb/buttonmap/retropad.json:204`
- Pattern: retropad.json maps per-core, but 61 (core,system,button) values name anchors the system's drawing does not have (genesis_plus_gx on mastersystem/gamegear, mednafen_pce_fast, fbneo, mamearcade, stella, mgba l/r on gameboy...); 15 core/system pairs name systems absent from controllers.json (stv, naomi, cps1...).
- Scenario: Those rows fall to the unanchored strip / text name instead of pointing at the drawn control — the button map silently degrades for exactly the multi-system cores.
- Refactor: Per-system map overrides in retropad.json, or a data test asserting every anchor value exists in each listed system's drawing (and every system exists).
- Siblings: Known duplicated-tables theme (ButtonMap) — but this is a verified data inconsistency, not just duplication.

## C14 [medium] [KNOWN] Stub contract violations: silent success

- Where: `nano/compat/stubs/include/ui/Fence.h:27`, `nano/compat/stubs/include/gui/SurfaceComposerClient.h:93`
- Pattern: Stub design says creates/lookups fail and calls log once; exceptions return success silently: Fence::wait NO_ERROR, setDisplayPowerMode void no-op, binder Status default isOk, SyncScreenCaptureListener waitForResults empty success, ndk_media deletes AMEDIA_OK, GLConsumer identity matrix (and null mtx deref).
- Scenario: Callers trusting the result proceed as if the fence signalled / display powered / capture completed on Linux.
- Refactor: Make every stub obey the stated contract (log once + failure), or budget each silent success explicitly with a caller audit.
- Siblings: Known silent-success stub pattern from the prior review; these are the specific contract-breaking instances in this batch.

## C15 [medium] [NEW] Compat log: fatal can block; ring bound not guaranteed

- Where: `nano/compat/src/log.cpp:197`
- Pattern: logMessage holds the mutex across file/stderr writes; a message larger than fileMax/2 is written whole; fileSize advances even on failed/short writes; rotation rename failure ignored before truncating open.
- Scenario: A thread blocked on a full pipe/NFS holds the lock so a fatal log never reaches abort(); the on-disk ring can exceed its bound or lose its current half.
- Refactor: Write outside the lock (or trylock+direct write for fatal); cap single messages; account bytes actually written; check rename.
- Siblings: __android_log_is_loggable ignores default_prio semantics; sink callback ordering can differ from file order.

## C16 [medium] [NEW] Property shim truncates embedded-NUL values silently

- Where: `nano/compat/src/properties.cpp:480`
- Pattern: SetProperty validates the key for embedded NUL but passes the value via c_str(); WaitForProperty(key,'') can never succeed because empty clears the key; observer reentrancy can deliver out of order.
- Scenario: A value with an embedded NUL is stored truncated with success returned — silent data corruption through the universal seam.
- Refactor: Reject embedded NUL in values too; define empty-wait semantics to match libbase; snapshot observers before invoking.
- Siblings: infoFor leaks per key unboundedly; foreach creates prop_info for every key; serial resets on store replacement so waiters can miss changes. Known property-store seam theme.

## C17 [medium] [NEW] WriteStringToFile deletes the pre-existing file on failure

- Where: `nano/compat/src/file.cpp:94`
- Pattern: Mode/owner overload opens/truncates the target, and on fchmod/fchown/write failure unlinks the path; close errors ignored in write helpers.
- Scenario: A failed update destroys the previous good file (and a race can unlink a replacement); NFS/full-disk flush failure reports success.
- Refactor: Write to temp + rename; check close/fsync; never unlink a file you did not create in this call.
- Siblings: ReadFdToString unbounded (known uncapped-read pattern).

## C18 [medium] [NEW] RefBase/unique_fd/sp edge bugs

- Where: `nano/compat/include/utils/RefBase.h:46`, `nano/compat/include/android-base/unique_fd.h:49`
- Pattern: incStrong concurrent first-reference can return before onFirstRef completes; sp::force_set leaks the old reference and dereferences null; unique_fd self-move-assignment closes the fd then stores the same number dangling.
- Scenario: Use-before-initialised object, leaked references, double-close/use of a recycled fd number.
- Refactor: Match AOSP semantics (sentinel wait, force_set release, self-move guard) and add host tests for the three cases.
- Siblings: LightRefBase::decStrong without matching inc underflows; Thread name truncation can split UTF-8.

## C19 [low] [KNOWN] CMake glob without CONFIGURE_DEPENDS; feature pattern breaks

- Where: `nano/cmake/features.cmake:49`, `nano/cmake/sources.cmake:55`
- Pattern: file(GLOB) for features.d and sources.d without CONFIGURE_DEPENDS; add_compile_definitions is directory-scoped; ac3/archive/media/pdf fragments declare no option() unlike airplane/otacheck/reset_radios; nano_dep early-return skips setting NANO_HAVE_<name>.
- Scenario: Adding a fragment may not reconfigure; feature defines leak to later targets/tests; a typo'd cache variable silently leaves a feature off.
- Refactor: CONFIGURE_DEPENDS on both globs; target-scoped definitions; option() in every feature fragment; set NANO_HAVE_ on the early-return path.
- Siblings: Known CI/build pattern family; androidbp_flags literal <SEMI>/<BS> corruption and unit_data REMOVE_RECURSE unguarded are siblings in this batch.

## C20 [low] [NEW] Bootscreen/bootlogo/seedrng silent failures

- Where: `nano/bootscreen/nano_bootlogo.cpp:34`, `nano/seedrng/nano_seedrng.cpp:1`
- Pattern: atoi unchecked and fclose unchecked in bootlogo (buffered write failure = silent success); NanoBootArt scales by height only (wide logo clips), parses SVG twice, mutates output before font failure; seedrng leaves a stale saved seed when kernel is already ready and credits a short read at full entropy.
- Scenario: Wrong/absent boot logo with success exit; stale seed reused next boot.
- Refactor: strtol+range check, check fclose/fflush; fit both axes; delete/rotate seed unconditionally after load; credit entropy by bytes actually read.
- Siblings: Known silent-success pattern, new instances.

## C21 [medium] [NEW] ShadeCompile lookup/launcher trust and ignored writes

- Where: `nano/shade/ShadeCompile.h:239`, `nano/shade/ShadeCompile.h:624`
- Pattern: lookup() stats deps but never requires the preset itself to be among them and never parses the manifest; ShadeIo::writeFile failures are void and ignored throughout the launcher (meta/values/error), yet the bundle is published.
- Scenario: A bundle whose deps omit the preset is reused after the preset changes; Parameters rows show another preset's values because the meta write failed silently.
- Refactor: Require preset in deps; make writeFile return bool and gate publish on meta/values writes.
- Siblings: jobId reuse after reboot/11.6 days can match a stale result; overrideMigrateText entries unbounded from a crafted meta file.

## C22 [low] [NEW] PixelGrid public entry points trust tuning/buffers

- Where: `nano/shade/PixelGrid.c:781`, `nano/shade/PixelGrid.c:894`
- Pattern: pg_compute_profiles dereferences t/rgba unchecked, sample_lines<=0 divides by zero, negative raw_lines accepted; pg_unpack_profiles dereferences NULL profiles and casts row_bytes to uint16_t* (unaligned UB).
- Scenario: Host/test callers (and any future caller) crash or UB on degenerate input instead of the documented 0 return.
- Refactor: Validate pointers, sample_lines>0, raw_lines range, row alignment at entry.
- Siblings: Randomised ASan/UBSan fuzz of tracker/taps/plans (300 frames) was clean; floor_int on huge/NaN grid values remains a caller-trust edge.

## C23 [medium] [NEW] Legacy .glsl uniform scan misses declarations

- Where: `nano/shaderc/Legacy.cpp:96`
- Pattern: uniformNames breaks the whole declaration on '{', '(' or '=': 'uniform float x = 1.0, Texture;' yields no binds at all; strings are not lexed in codeOnly, so comment markers inside strings corrupt the scan.
- Scenario: Shaderc emits a bundle whose bind table lacks an active uniform; the runner then fails the chain at load (unbound uniform) instead of shaderc refusing/warning at compile time.
- Refactor: Parse initialisers and comma lists properly; lex strings; or verify bind coverage against a real GLSL parse for legacy passes.
- Siblings: addBind truncates bind name/ref to 127 chars silently (snprintf), so an over-long uniform name binds nothing.

## C24 [medium] [NEW] Slang backend reflection gaps

- Where: `nano/shaderc/BackendSlang.cpp:128`
- Pattern: Plain (non-UBO) global uniforms are not reflected or rejected; sampler image type (int/uint/depth/MS) unchecked; duplicate vertex-input locations both renamed Position/TexCoord; ES100-possible scan covers only uint type + a short opcode list.
- Scenario: Bundles that pass shaderc fail at runner load (unbound uniform) or on ES2 devices (es100 variant emitted but not actually ES100-clean), instead of a compile_fail with the preset named.
- Refactor: Reject global uniforms and non-float sampler2D; check location uniqueness; widen the ES100 scan or drop the variant when unsure.
- Siblings: mentionsEs310 string-matches SPIRV-Cross error text; text.size() cast to int for glslang.

## C25 [low] [NEW] Tools: silent truncation and green-on-empty

- Where: `nano/tools/esde-parsecheck/main.cpp:41`, `nano/tools/nano_buttonmap.cpp:37`
- Pattern: esde-parsecheck exits 0 with zero themes found; nano_buttonmap readFile silently truncates at 8MB and returns true on fread error, unknown args ignored, fclose unchecked; gen_bitmap_font argc/atoi/FT errors unchecked and assumes gray pitch>=0; gen_esde_emulators c_str does not escape newlines/control chars.
- Scenario: CI/host checks pass while checking nothing; golden images generated from truncated scenes.
- Refactor: Fail on zero themes/truncation/unknown args; check fclose; validate argv and pixel mode; escape control chars in generated C.
- Siblings: Known silent-skip-green CI pattern in host tools.

## C26 [low] [KNOWN] Docs describe the Android-only tree; stale references

- Where: `nano/docs/THEME_ENGINE.md:391`, `nano/docs/SUBSYSTEMS.md:3`
- Pattern: nano/docs has essentially no Linux coverage (one incidental mention); THEME_ENGINE.md references nonexistent NanoThemeEngine.h/NanoThemeParser.cpp; '~120 source files / 15 subsystems' vs 154 nano/*.cpp alone; README still 'three built-in themes' beside THEME_ENGINE's fourth.
- Scenario: A Linux contributor is misled about architecture, file layout and where the seams are.
- Refactor: Add a Linux delta section per doc or a banner scoping them to firmware; fix dead references; regenerate SUBSYSTEMS counts.
- Siblings: Known docs-drift theme; theme-engine/* component docs are internally consistent and device-verified claims are specific.

## C27 [low] [KNOWN] Vendored trees lack provenance pins

- Where: `nano/nanosvg/README.md:1`, `nano/liba52/include/config.h:1`, `nano/rcheevos/src/rc_version.h:10`
- Pattern: liba52 says a52dec 0.7.4 in a local config.h only; nanosvg has no version/commit; rcheevos is 12.3.0 by its header. No upstream commit, local-modification list, or update procedure in-tree for any of the three (41,632 lines).
- Scenario: Security fixes upstream cannot be diffed/applied confidently; license obligations (GPL-2.0+ liba52 linked into the launcher) rest on tribal knowledge.
- Refactor: Add VENDORED.md per tree: upstream URL+commit, local patches, license, update steps.
- Siblings: rcheevos needs POSIX feature macros (implicit strdup/strcasecmp under -std=c99); liba52 tables.h shifts a negative value (UB, benign in practice).

## C28 [low] [NEW] Daijishou data inconsistencies

- Where: `nano/ps3xmb/daijishou/TurboGrafx16.json:1`, `nano/ps3xmb/daijishou/VisualPinball.json:1`
- Pattern: TurboGrafx16.json alone has databaseVersion 15 (106 files: 14); FlashPlayer/MicrosoftXbox360/SonyPlayStation3 use retroAchievementsAlias (null) instead of retroAchievementsConsoleIdList; VisualPinball lists the same player name twice.
- Scenario: Version/schema drift in bundled data is exactly what a strict consumer or a future Daijishou sync trips on; duplicate player is a dead/ambiguous chooser entry.
- Refactor: Normalise databaseVersion and the RA field shape; dedupe VisualPinball; add a data test over the schema (all 107 files parse, uniform player schema, 752 players).
- Siblings: Data is Android-shaped (amStartArguments, package/activity) consumed by the shared catalog — known Android-model theme; consumers verified in NanoMenuPS3EmuCatalog.cpp.

## C29 [low] [NEW] GlobalShaderModel param-meta/values truncation collisions

- Where: `nano/shade/GlobalShaderModel.h:686`, `nano/shade/GlobalShaderModel.h:738`
- Pattern: gs_param_meta_parse truncates id/desc/numbers silently; gs_param_values_next truncates ids to the caller buffer; gs_override_apply/migrate use strlen/strcmp on entry ids without the bounded scan gs_override_entry_ok_ uses.
- Scenario: Two long ids sharing a 127-char prefix collide and a slider writes the wrong parameter; a non-terminated entry id reads OOB.
- Refactor: Reject (not truncate) over-long fields; bound every id scan.
- Siblings: gs_status_parse accepts 'passes:garbage'; gs_effect_height clamps negative heights to 64 instead of 0.

## C30 [low] [NEW] ChainPlan/GL runner state and error handling

- Where: `nano/shade/ShadeChainPlan.h:330`, `nano/shade/gl/ShadeGlRunner.c:1070`
- Pattern: scp_chain_bytes trusts format enum and non-negative sizes (negative total passes any budget); unknown RAM gets the larger budget; runner mutates the game's texture parameters, leaves caller attrib arrays enabled, checks glGetError only at the end (a pre-existing error fails the run), and canvas_dst float->int is unchecked.
- Scenario: Budget bypass via crafted manifest values; game texture state corrupted for its next frame; false GL_ERROR or silent wrong sampling.
- Refactor: Validate manifest-derived values in the planner; save/restore texture params; drain glGetError at entry; clamp canvas rect.
- Siblings: scp_geometry_plan int overflow on x+w; timing delta not reset on non-monotonic presents.



---

# Batch D-linux-src-findings.md

# Batch D — linux/src adversarial file-by-file review

Head: thimsy-os linux-next `373eaef6`. Scope: all 593 files in `D-linux-src.tsv`
(348 production, 181 tests, 22 docs, 12 build/config, 30 other/data; ~137k lines),
each individually dispositioned in `D-linux-src-ledger.tsv`. Deduped against
`linux-next-adversarial-review-2026-12-22.md`: items already there are marked KNOWN
and not re-argued. No fixes/commits.

Overall pattern (verified good): core/io split with pure cores and fakeable io in
padd/stage/session/charge/btagent/pdf-render; bounded parsers with explicit caps in
most protocol code (pdf Protocol, update tar/manifest, shade bundle_io, Blkid);
fail-closed peer checks in stage/plane seqpacket; ASan/UBSan test builds in Makefiles.
The defects below are mostly where a daemon does not follow the house pattern its
siblings already established.

Counts: 26 findings — 0 critical, 2 high, 11 medium, 13 low. 22 NEW, 4 KNOWN.
56 files carry at least one finding; the other 537 were reviewed clean or
disposition-only (docs/data/build/test notes in the ledger).

## Findings

### D01 HIGH NEW — sharefs: unbounded download-to-spool and unbounded listing bodies
- Verified: `linux/src/thimsy-sharefs/src/FsCore.cpp:195-208` (`download()` loops in
  1 MiB chunks until a short read, no total cap, no check against the entry's stated
  size or spool free space); `DavBackend.cpp:126-130` and `FtpBackend.cpp:114-118`
  (list/stat requests never set `q.limit`); `Curl.h:49` (`limit = SIZE_MAX` default;
  only ranged reads set it, `DavBackend.cpp:116`, `FtpBackend.cpp:104`).
- Pattern: every other network/file reader in the batch caps its input
  (bundle_io SOURCE_MAX/LUT_MAX, pdf kMaxLine, update kMaxManifest); sharefs caps
  reads but not listings or the write-open download.
- Scenario: a hostile/broken NAS (or MITM on plain http/ftp) serves an endless
  PROPFIND body → sharefs OOM; or a huge/endless file opened O_RDWR → spool on
  /storage fills the data partition. Low-speed limit (Curl.cpp) does not bound total.
- Refactor: default `Request::limit` to a finite cap (e.g. 16 MiB) with explicit
  opt-out; `download()` takes the known size and aborts past size+slack and past a
  spool budget.
- Siblings: `AttrCache::putListing` then caches the unbounded listing;
  `FsCore::truncate` (same download path).

### D02 HIGH NEW (known-in-code) — thimsy-update accepts unsigned, downgradeable images
- Verified: `linux/src/thimsy-update/src/Updater.cpp:282-283` (only
  `signature != "none"` is refused — i.e. unsigned is the accepted scheme);
  `UpdateFile.cpp:144` (absent signature key defaults to `"none"`);
  manifest `version` is never compared with the running/record version anywhere in
  `Updater.cpp` check/apply/commit/settle.
- Pattern: integrity is self-asserted SHA-256 inside the same tar (same shape as the
  KNOWN installer job.json finding), plus no anti-rollback.
- Scenario: any update file for the right device/family placed on storage and
  confirmed in the UI — or an old, vulnerable but genuine image — replaces
  boot/root (and optionally U-Boot) via the A/B trial. The TODO slot is acknowledged
  in code, but it ships as the only path.
- Refactor: sign manifest+hashes with a pinned key before this is user-facing;
  monotonic version floor in the on-disk Record; refuse `signature` absent rather
  than defaulting it.
- Siblings: session `modules/Update.cpp` adds no check of its own.

### D03 MEDIUM NEW — update GPT parser: unbounded entrySize allocation, lossy rewrite
- Verified: `linux/src/thimsy-update/src/Gpt.cpp:116-123` (`entrySize` only checked
  `>=128 && %8==0`, count ≤1024, then `arr(entryCount*entrySize)` — a crafted header
  with valid CRCs requests a multi-GB vector, uncaught `bad_alloc` in a root tool;
  `entriesLba*ss` unchecked overflow); `Gpt.cpp:176-196,204-216` (`encodeEntries`/
  `encodeHeader` rewrite at 92-byte header and zero entry bytes past the known
  fields and non-ASCII name units become `?` on read at :130-135, so a save silently
  destroys GPT extensions it did not understand).
- Pattern: duplicate GPT implementation with divergent validation — session's
  `io/Blkid.cpp:266-269` caps `esize` at 4096; update's does not (see D11).
- Scenario: corrupt/crafted card GPT crashes thimsy-update mid-apply or a save
  rewrites a foreign GPT lossily.
- Refactor: one shared GPT reader (libthimsy) with Blkid's caps; preserve unknown
  header/entry bytes verbatim on save, or refuse entrySize/headerSize beyond known.
- Siblings: `Disk.cpp` open follows symlinks and `--disk` bypasses the eMMC refusal
  in `Updater.cpp:99-105` (root CLI only; session never passes it — note, not counted).

### D04 MEDIUM NEW — sharefs curl inherits proxy env; FTP PASV IP not pinned
- Verified: `linux/src/thimsy-sharefs/src/Curl.cpp:124-165` (`perform()` sets
  protocols, auth, TLS, timeouts — never `CURLOPT_PROXY ""`/`NOPROXY`, never
  `CURLOPT_FTP_SKIP_PASV_IP`).
- Pattern: environment is an unexamined input; sibling daemons scrub env for
  children (session childEnv), sharefs trusts its inherited one.
- Scenario: `http_proxy` in the session environment routes share traffic (and Basic
  credentials, preferred over Digest in `settleAuth`, Curl.cpp:107-118) through an
  unintended proxy; a hostile FTP server's PASV reply points the data connection at
  an internal LAN service (FTP bounce).
- Refactor: `CURLOPT_PROXY ""` (or explicit proxy option), `CURLOPT_FTP_SKIP_PASV_IP 1`,
  prefer Digest over Basic when both offered.
- Siblings: eq/audioroute getenv trust is D25 (lower, local).

### D05 MEDIUM NEW — sharefs WebDAV names: `..` not rejected (FTP path does reject it)
- Verified: `linux/src/thimsy-sharefs/src/Url.cpp:66-77` (`splitPath` drops `` and
  `.` but keeps `..`); `Url.cpp:172-191` (`childNameOf` returns `..` for an href
  ending `/%2e%2e`, since percent-decode happens after splitting at :165-168);
  contrast `FtpList.cpp:85-87` (`goodName` explicitly rejects `.`/`..`/`/`).
- Pattern: second implementation of the same name policy, one missing the check —
  the batch's recurring shape.
- Scenario: malicious server listing yields a `..` entry in readdir/attr cache;
  configured base path containing `..` escapes the intended share root in
  `endpointFor` (Url.cpp:62). Kernel normalizes FUSE paths, so impact is cache/
  listing confusion and base escape, not direct local traversal.
- Refactor: one `goodName`/segment policy in Url.cpp used by DavXml, FtpList and
  endpointFor; reject `..` segments at splitPath.
- Siblings: `DavXml.cpp` entry names flow through childNameOf unchecked otherwise.

### D06 MEDIUM NEW — btagent: accepted/trusted recorded before pairing completes, never expires
- Verified: `linux/src/thimsy-btagent/src/core/Agent.cpp:378-379`
  (`accepted_.insert(path); bus_.setTrusted(path);` immediately on the user's accept,
  before BlueZ pairing succeeds — for Display kind there is not even a reply);
  `Agent.cpp:195-205` (`authorizeService` allows any UUID for `accepted_` or paired
  devices); `accepted_` is never erased (Agent.h:193).
- Pattern: state committed before the operation it describes is known good — same
  shape as KNOWN OverlayLayer Book-before-send.
- Scenario: pairing fails/aborts after accept; the device stays trusted and
  service-authorized for the agent's lifetime, and BlueZ keeps it trusted across
  reboots, without ever having paired.
- Refactor: insert/setTrusted on pairDone success; scope authorizeService by UUID
  class (input/audio vs PAN/OBEX); expire accepted_ with the pending request.
- Siblings: `requestAuthorization` auto-ok for `ours(path)` (Agent.cpp:187-193).

### D07 MEDIUM NEW — pdf-render sandbox is memory-only: same uid, no CPU limit
- Verified: `linux/src/thimsy-pdf-render/src/main.cpp:36,46-57` (RLIMIT_AS 768 MiB,
  oom_score_adj, SIGPIPE ignore; `setrlimit` failure ignored at :51); no
  RLIMIT_CPU/wall timeout, no uid drop, no seccomp/namespace — Poppler parses a
  hostile PDF as Nano's uid with Nano's filesystem access. Header comment (:10-12)
  claims a hostile PDF "can then cost this process, never Nano".
- Pattern: isolation claim stronger than mechanism; Syncthing/ShaderCompile modules
  do drop privileges and jail (session), this helper does not.
- Scenario: Poppler exploit → Nano-uid file access; CPU-loop PDF → helper hangs,
  synchronous Nano viewer waits (no timeout in main loop :116-141).
- Refactor: run as a dedicated uid or in the NanoJail-style namespace, RLIMIT_CPU +
  parent-side render timeout, check setrlimit result.
- Siblings: none in batch parse hostile files with less isolation; shade bundle
  loading is in-process in the game (by design, LD_PRELOAD).

### D08 MEDIUM NEW — session spawn has no timeout; Perf/Clock/Swap can wedge forever
- Verified: `linux/src/thimsy-session/src/core/Module.h` SpawnSpec/Context::spawn
  carries no timeout; `modules/Perf.cpp:214-246` (hook spawn, `running_` until exit,
  pending queue only dedupes tail/profile — alternating actions grow it unbounded);
  `modules/Clock.cpp:212-254` (`syncing_`/`daemonRunning_` until exit, `waiters_`
  accumulate unanswered); `modules/Swap.cpp:30-50` (same `running_` latch).
  Contrast `modules/Radios.cpp:53-58,94` and `modules/PadShell.cpp:109-116`, which
  implement the timeout+kill pattern by hand.
- Pattern: pattern exists, missed in siblings (cf. KNOWN shutdown-ESC).
- Scenario: a family hook / D40time / D15swap script hangs (NFS stall, deadlocked
  tool) → perf mode, NTP sync and swap changes silently stop for the boot; Clock
  requesters never answered.
- Refactor: timeout field on SpawnSpec enforced by Module host (kill group, deliver
  exit), default finite; delete per-module timers.
- Siblings: Debug.cpp ssh/password spawns (:387,:476) also untimed (D18);
  BtSleep/SystemName rely on tool-internal timeouts.

### D09 LOW NEW — FactoryReset fails open when /proc/mounts is unreadable
- Verified: `linux/src/thimsy-session/src/modules/FactoryReset.cpp:48-65` (mount
  check only runs `if (readAll("/proc/mounts"))`; on read failure it writes the
  erase flag and requests reboot anyway; `ctx.request("reboot")` result ignored,
  returns "ok").
- Pattern: silent-success/false-reporting family (KNOWN class, new instance).
- Scenario: /storage is tmpfs/unmounted and mounts unreadable → flag written to the
  wrong filesystem, UI told ok, reset silently never happens (or happens later
  unexpectedly when the flag surfaces).
- Refactor: fail closed on unreadable mounts; surface reboot-request failure.
- Siblings: mountType does not unescape `\040` in mount points (harmless for the
  fixed `/storage` argument; would bite reuse).

### D10 MEDIUM NEW — core/io pattern breaks concentrated in session/btagent/sharefs/update/eq
- Verified: `thimsy-session/src/core/PowerWatch.cpp` (core includes
  sys/mount, sys/reboot, signal, ioctl and forks — a core that performs power
  actions); `core/NanoJail.cpp:87-110` (core does unshare/mount/prctl);
  `core/Accounts.cpp:40-46` (core slurps /etc/passwd|group via ifstream);
  `thimsy-btagent/src/core/MediaBridge.cpp:73-170` (core walks the filesystem with
  openat/readlinkat); `thimsy-padd/src/core/HotkeyRouter.cpp` (core includes
  dirent.h and loads profiles from disk — also KNOWN quick-menu double-load);
  sharefs, update and eq have no core/io split at all (flat `src/`), unlike
  padd/stage/session/charge/btagent/pdf-render.
- Pattern: the architecture's own rule (pure core, io at edges, fakeable) applied
  unevenly; these cores cannot be host-tested without the real syscalls they embed
  (NanoJail/PowerWatch partially mitigate with ops tables).
- Scenario: test gaps exactly where privilege is highest (power, jail, accounts);
  MediaBridge's careful symlink walk is untestable as a pure function of a tree.
- Refactor: move syscall bodies to io/ behind the existing ops-table seams;
  give sharefs/update/eq the same core/io layout when next touched.
- Siblings: `libthimsy-plane/src/core/lease.c` includes fcntl.h;
  session `core/NodePolicy.cpp`/`ShareMounts.cpp` include dirent/sys/mount for
  constants only (benign).

### D11 MEDIUM NEW — missed sharing: GPT ×2, InputCodes ×2, hex/fail/now helpers ×many
- Verified: GPT parsing in `thimsy-session/src/io/Blkid.cpp:247-295` and
  `thimsy-update/src/Gpt.cpp:84-175` with divergent caps (D03);
  evdev code tables in `thimsy-padd/src/core/InputCodes.cpp` (+680-line
  `InputCodes.inc`, generated) and a hand-maintained subset in
  `thimsy-session/src/core/InputCodes.cpp:19-54`;
  `hexDigit` reimplemented in PadClass.cpp:23, LedEffects.cpp:55, sharefs Url.cpp:25,
  update Gpt.cpp:30; `bool fail(string*,string)` in 6 production files;
  monotonic-ms conversion in charge/main.cpp:47, Session.cpp:164,178,
  Launch.cpp:530, PlugWake.cpp:155, Stage.cpp:51; `kToolsLog`/`kDeferredLog`
  constants redeclared in 4/3 modules.
- Pattern: KNOWN duplicated-lists class, new instances inside linux/src; libthimsy
  is the obvious home and already linked by padd/session/stage.
- Scenario: validation fixes land in one GPT parser (as D03 shows), input-code
  additions in one table only.
- Refactor: libthimsy `gpt`, `input_codes`, `hex`, `time`, `fail` helpers; generate
  session's table from padd's .inc.
- Siblings: CRC32 also exists in Blkid.cpp:231 and update Hash.cpp.

### D12 MEDIUM NEW — god files vs the module pattern
- Verified sizes: `thimsy-session/src/Session.cpp` 2401 lines,
  `modules/Launch.cpp` 2218, `libthimsy-plane/src/shell/interpose.c` 2190,
  `shell/shade_pass.c` 2168, `thimsy-padd/src/main.cpp` 1383,
  `shell/menu_kms.c` 1368, `thimsy-btagent/src/io/DbusBus.cpp` 1202,
  `thimsy-padd/src/core/Router.cpp` 1107 (Router.h 498).
- Pattern: session modules are otherwise small and single-purpose; Session/Launch
  and the plane shell accumulate cross-cutting state (sleep steps, family hooks,
  node policy, launch env) that modules were created to avoid. Plane shell is one
  global `tp_g` shared by interpose/menu_kms/shade_pass/bfi_kms/hook.h (760 lines).
- Scenario: changes in one concern (e.g. sleep) must be reviewed against all
  others in the same TU; tp_g coupling makes shell files untestable in isolation
  (shell_test.c is 147 KB of fake-KMS harness compensating).
- Refactor: extract by reachability only (per KNOWN guidance for NanoMenuOverlay):
  Session sleep/power steps and node-policy application into modules; plane shell
  split tp_g into per-concern structs. Do not sweep.
- Siblings: tests mirror the problem: shell_test.c, e2e/test_e2e.py (136 KB),
  launch_test.cpp, chords_test.cpp.

### D13 LOW KNOWN — glob builds auto-include stray sources; stale "written, not run" CMake
- Verified: `thimsy-padd/CMakeLists.txt` (`file(GLOB ... src/core/*.cpp src/io/*.cpp
  CONFIGURE_DEPENDS)`, tests likewise), `thimsy-session/CMakeLists.txt` (module glob
  generates modules.inc); both carry "Written, not run here: the host has no CMake"
  headers. KNOWN CI finding covers daemon CMakeLists outside the gate; the glob
  consequence is the new part: any stray/backup .cpp dropped into src/core or
  src/modules silently joins the firmware build and (session) registers as a module.
- Refactor: keep glob (CU-REG-BUILD is deliberate) but add a checked-in manifest
  test asserting the globbed set, so additions are reviewed diffs.
- Siblings: Makefiles use wildcards the same way.

### D14 LOW NEW — socket bind: unlink-then-bind race, chmod after listen
- Verified: `thimsy-padd/src/io/Control.cpp:89-96` (unconditional `unlink(path)`,
  bind, listen, then chmod 0660/chown — a window with umask-default mode, and any
  file at the path is deleted); `thimsy-stage/src/io/Seqpacket.cpp:107-118`
  (lstat-checks S_ISSOCK but not owner, same lstat/unlink/bind race, chmod after
  bind). Plane's seqpacket.c does peer-cred correctly.
- Pattern: KNOWN padd tap trust hole is the severity driver; this is the bind-side
  sibling. Stage mitigates with SO_PEERCRED at accept (Stage.cpp:699).
- Scenario: pre-planted socket/file at the path in a writable /run/thimsy subdir is
  unlinked/replaced; brief world-accessible window before chmod.
- Refactor: bind in a 0700 dir, fchmod via /proc/self/fd or umask(0077) around bind,
  verify owner before unlink; one shared listenSeqpacket in libthimsy (padd and
  stage each have one).
- Siblings: overlay_link.c/rescue_link.c connect-side only.

### D15 LOW NEW — builtin crop shader duplicated byte-for-byte but for its comment
- Verified: `thimsy-shaders/builtin/4x3-cropped/crop.glsl` vs
  `8x7-cropped/crop.glsl` differ only in line 2 (diff verified); blur_h/blur_v are
  near-duplicates with axis swapped. Manifests reference per-bundle files, so the
  bundle format forces the copy — but nothing checks the two stay in sync.
- Refactor: generate both bundles from one source at build time, or a test asserting
  equality modulo the header line.
- Siblings: none; other builtin shaders are distinct.

### D16 LOW KNOWN — eq Android-parity permissive parsing, warning suppression
- Verified: `thimsy-eq/compat/cutils/properties.h:24-29` (documented libcutils
  parity: "12abc" is 12, base-0 ints); `src/EqChain.cpp:34-37` (four
  `-Wunused-*` diagnostic pragmas around the vendored GammaEqDsp.h include).
  Same class as KNOWN bfi.c permissive parse; intentional parity, recorded so the
  ledger disposition is explicit. Risk is only if a future reader assumes strictness.
- Refactor: none required; keep parity tests (eq_test/golden) as the guard.

### D17 MEDIUM NEW — plane shell: KMS dumb-buffer and GL state code triplicated
- Verified: dumb-buffer create/map/destroy sequences in `shell/menu_kms.c:184,213,303`,
  `shell/bfi_kms.c:449`, `shell/shade_pass.c:644` (identical handles/pitches/offsets
  idiom, DESTROY_DUMB at menu_kms.c:160, bfi_kms.c:400, shade_pass.c:612);
  GL state save/restore structs duplicated in `shell/menu_quad.c:109-184` and
  `shell/shade_pass.c:1743-1849`; texture parameter blocks repeated 7× across
  menu_quad/shade_pass/grid_gl.
- Pattern: missed sharing inside one library; libthimsy-shade's grid_gl already has
  the texture helper shape.
- Scenario: a KMS flag/tiling fix must land in three places; GL state leak fixed in
  menu_quad but not shade_pass (or vice versa) corrupts the game's rendering.
- Refactor: `shell/kms_dumb.{c,h}` and `shell/gl_state.{c,h}` shared by the three
  KMS users and both GL users.
- Siblings: wake-fd write idiom ×3 (interpose.c:567, menu_kms.c:77, shade_pass.c:312).

### D18 MEDIUM KNOWN — Debug module credential/SSH surface (instances in this batch)
- Verified in-batch anchors: `thimsy-session/src/modules/Debug.cpp:387,476`
  (untimed password/ssh script spawns, see D08), :318 (authorized_keys file checks).
  The critical key-only-SSH default-password finding and D50ssh enforcement gaps are
  KNOWN from the prior review; not re-argued. New sub-point only: the module's
  script spawns have no timeout, so a hung D50ssh leaves Debug state wedged.
- Refactor: as KNOWN Phase 0 + D08 spawn timeout.

### D19 LOW KNOWN — test skips that can pass green
- Verified: `thimsy-eq/tests/extplug_test.cpp:138,208-242` (GTEST_SKIP when plugin
  absent), `thimsy-session/tests/privileges_test.cpp:176,195,203` (root-only skips),
  `thimsy-stage/tests/e2e/test_e2e.py:283-353` (env/root skips). KNOWN silent-skip
  CI finding; these are the in-batch instances. Assertion density is otherwise
  high: only fakes/benches/golden-generators have <3 assertions (10 files, all
  legitimately non-asserting).
- Refactor: fail-on-SKIP under CI as KNOWN Phase 3.

### D20 LOW NEW — sharefs chmod/chown/utimens report success, change nothing
- Verified: `linux/src/thimsy-sharefs/src/FsCore.h:34` (documented: "chmod, chown
  and utimens succeed and change nothing"), implemented in FuseGlue.cpp:174 area.
- Pattern: silent-success family, here deliberate and documented — but callers
  (installers, rsync -p, backup tools) will believe modes/times were preserved.
- Scenario: a tool copies a tree to the share, verifies exit status only, and the
  restored copy later has wrong permissions/timestamps.
- Refactor: keep for compatibility but consider EPERM for chmod mode changes that
  differ from reported mode; at minimum document in README (currently only header).
- Siblings: statfs reports fabricated 1 TiB when server is silent (FsCore.cpp:36-38,
  documented, same shape).

### D21 LOW NEW — update apply writes images before checking boot+root both present
- Verified: `linux/src/thimsy-update/src/Updater.cpp:358-447` (jobs built and
  written, read back, GPT entries staged in memory; the
  `!(flags & kFlagBoot) || !(flags & kFlagRoot)` refusal is at :446, after all
  writes). Manifest parsing (UpdateFile.cpp:155-172) already requires boot+root,
  so this is reachable only if U-Boot-unchanged logic or a future manifest change
  drops a job — defence-in-depth ordering, wasted spare-half writes, and a
  confusing late "format" failure after minutes of writing.
- Refactor: assert required jobs before the first write.
- Siblings: `check(hashImages=false)` in apply reopens the file by path for writing
  (:390); hash-while-write catches a swap, but device/family were validated against
  the earlier open — bind both to one fd.

### D22 LOW NEW — NanoJail masks only mmc eMMC; other internal storage unmasked
- Verified: `linux/src/thimsy-session/src/core/NanoJail.h:8-14` (mask plan is
  mmcblk disks whose device/type is MMC; only CAP_MKNOD dropped from bounding set,
  NanoJail.cpp:110); `isNodeOfDisk` (NanoJail.cpp:41-51) knows only
  `<disk>`, `p<N>`, `boot<N>`, `rpmb` forms.
- Pattern: device-class assumption baked into a security boundary; root Nano in the
  namespace retains other caps.
- Scenario: a future device with UFS/NVMe internal storage (sd*/nvme*) gets no mask
  and no warning; Nano/game can open internal storage nodes.
- Refactor: derive internal disks from sysfs removable/transport facts rather than
  mmc type alone; log/kmsg when a non-removable disk is unmasked.
- Siblings: jailDirMasks is a fixed two-entry list (typec, configfs) — new kernel
  surfaces need manual addition.

### D23 LOW NEW — shade bundle_io: short read silently accepted
- Verified: `linux/src/libthimsy-shade/src/io/bundle_io.c:36-55` (`ts_read_file`
  caps size and checks S_ISREG, but a file that shrinks mid-read returns a short
  buffer with `got < st_size`; only LUT loading compares `got != want` — manifest
  and shader sources parse the truncated text).
- Pattern: bounds checked, completeness not — opposite of sharefs D01.
- Scenario: bundle on removable media yanked mid-load → truncated shader compiles
  or fails with a misleading parse error instead of a clean I/O error.
- Refactor: return NULL unless `got == st_size` (or expose got to all callers).
- Siblings: store_io.c persist read has the same shape (wipe-before-free there is
  good practice worth copying).

### D24 LOW NEW — USB MTP slot bind follows symlinks out of /storage
- Verified: `thimsy-session/src/core/UsbGadget.cpp:155-156` (drive path accepted if
  under `/storage/` and containing no `..` substring — a symlink component is not
  checked); `io/UsbIo.cpp:248-256` (bind-mounts the path as-is, remounts ro/rw).
- Pattern: textual path policy vs filesystem reality (cf. MediaBridge's openat walk,
  RunPaths' no-follow discipline elsewhere in the same daemon).
- Scenario: a symlink planted under /storage (by a game or extracted archive) points
  at e.g. /storage/.config or beyond; MTP export then exposes the target to a USB
  host, writable if the slot is rw.
- Refactor: resolve with openat2 RESOLVE_BENEATH or realpath+prefix recheck at bind
  time in UsbIo, matching RunPaths discipline.
- Siblings: ShareIo/Syncthing already do no-follow dir handling — reuse it.

### D25 LOW NEW — ALSA plugins trust environment for paths
- Verified: `libthimsy-audioroute/src/pcm_thimsy_route.c:579` and
  `thimsy_btaudio.c:455` (`THIMSY_RUN_DIR` from getenv, snprintf-truncated into
  PATH_MAX without error); `thimsy-eq/src/pcm_thimsyeq.cpp:77,272`
  (`THIMSY_DEVICE_JSON`, `THIMSY_AUDIO_ROUTE` from getenv). These run inside the
  game process (ALSA plugin), so the game already controls its env — impact is
  misrouting/confusion, not privilege. `strcpy` uses at pcm_thimsy_route.c:548,596-597
  are length-checked/constant and clean.
- Refactor: validate run-dir is absolute and exists; fail plugin open on truncation.
- Siblings: plane shell env trust (THIMSY_* socket paths) is the same shape in the
  LD_PRELOAD hook; session sets these, game inherits.

### D26 LOW NEW — thimsy-charge: display/key/power io assumes single-device world
- Verified: `thimsy-charge/src/io/Display.cpp:61-145` (probes card0..7, first that
  modesets wins; mmap of dumb buffer sized by driver-returned create.size);
  `io/Keys.cpp:36-96` (grabs every KEY_POWER evdev node; ungrab on destruction only);
  `io/Power.cpp:37-51` (writes bl_power to every backlight, wakealarm fixed rtc0 —
  cf. session Clock.h TODO that rtc0 identity is unverified per device).
- Pattern: charge screen is a second, smaller session with its own device policy
  that can drift from session's (backlights, RTC, power key).
- Scenario: two-panel device / wrong card order → charge picture on the wrong
  panel or black; rtc0 not the wake RTC → suspend with no wake alarm.
- Refactor: share device facts (device.json) with session instead of probing;
  record the Phase-0 checks in charge README as session modules do.
- Siblings: session Charge module spawns thimsy-charge and owns the policy split.

## Docs/data/build disposition summary

- Docs (22): READMEs per daemon accurately describe the core/io split and protocols;
  stale points are the CMake "written, not run" headers (D13) and Phase-0 TODO
  references (43 TODO/FIXME hits in 38 files, almost all explicit device checks —
  honest, but they are the only record; no in-batch index).
- Data (30): 13 LICENSE files (11 MIT identical, eq+sharefs Apache-2.0 identical —
  matches their source headers; pdf-render NOTICE covers Poppler), 6 shader
  manifests + 9 GLSL (D15), padd traces/goldens (20 .trace/.golden + 4 profiles),
  eq golden (105 KB, generated by gen_golden.py), pdf fixture. No orphaned data
  found; every manifest pass file exists.
- Build (12): 10 CMakeLists + Makefiles; source lists are glob/wildcard-based in
  padd/session/stage (D13) and explicit elsewhere with no missing production file
  found; plane/shade are Makefile-only (no CMakeLists) — consistent with the KNOWN
  CI gap. Install paths match the paths session/padd code expects
  (/usr/bin/thimsy-padd, libexec session/sharefs/update/pdf-render).
- Tests (181): assertion-dense, ASan/UBSan in Makefiles, fakes for KMS/GL/ALSA;
  skips at D19; e2e suites are the largest files and the least unit-like (D12).

## Top 5 NEW (for the parent report)

1. D01 sharefs unbounded spool download + listing bodies (disk-fill/OOM from server).
2. D02 thimsy-update unsigned + no anti-rollback (self-asserted integrity).
3. D06 btagent trusted/accepted before pairing completes, any service, forever.
4. D08 session spawn without timeout — Perf/Clock/Swap wedge on a hung script.
5. D04 sharefs curl proxy-env inheritance + FTP PASV bounce; D05 `..` name policy
   split is the same daemon's sibling.


---

# Batch E-linux-other-findings.md

# Batch E-linux-other adversarial review findings

Scope: thimsy-os linux-next 373eaef6bc5390799609d20c49cff524201e6a66; 887 files from E-linux-other.tsv. No fixes/commits. Dedupe baseline: linux-next-adversarial-review-2026-12-22.md. Ledger: E-linux-other-ledger.tsv (tab-separated; header path/class/status/findings_count/note).

## Counts

- Files: 887; by class: build/config=162, data/binary=19, docs=20, other/data=271, production=81, tests=176, vendored/generated=158
- Ledger status: dispositioned=228, reviewed=146, reviewed-finding=399, reviewed-test=114
- Findings: 38; by severity: Critical=1, High=11, Low=4, Medium=22; by dedupe: KNOWN=7, NEW=31
- Classification note: several executable production scripts are labelled other/data and mod_Thimsy.txt is labelled docs but is sourced shell; they were reviewed as production. kconfig.py is labelled build/config but is production Python. gpu_lock_test.c is labelled tests but reviewed as production-like dev tool.

## Top 5 new findings

- E01 Critical NEW — SSH loopback admission turns any local game/Nano process into a root-password oracle (linux/board/common/rootfs-overlay/usr/libexec/thimsy/ssh-gate:88; linux/board/common/rootfs-overlay/etc/init.d/deferred/D50ssh:11; linux/board/common/rootfs-overlay/etc/init.d/deferred/D50ssh:52)
- E02 High NEW — Firmware-pack check can publish ok for extra files, zero entries, and stale cache keys (linux/board/common/rootfs-overlay/etc/init.d/deferred/D62fwcheck:123; linux/board/common/rootfs-overlay/etc/init.d/deferred/D62fwcheck:147; linux/board/common/rootfs-overlay/etc/init.d/deferred/D62fwcheck:167)
- E03 High NEW — S00 uses firmware pack before integrity verification and accepts missing/malformed device identity (linux/board/common/rootfs-overlay/etc/init.d/S00base:274; linux/board/common/rootfs-overlay/etc/init.d/S00base:285; linux/board/common/rootfs-overlay/etc/init.d/S00base:294)
- E04 High NEW — wpa-action invalid static IPv4 flushes the working address and records success (linux/board/common/rootfs-overlay/usr/share/thimsy/net/wpa-action:48; linux/board/common/rootfs-overlay/usr/share/thimsy/net/wpa-action:160; linux/board/common/rootfs-overlay/usr/share/thimsy/net/wpa-action:204; linux/board/common/rootfs-overlay/usr/share/thimsy/net/wpa-action:213)
- E05 High NEW — D30net publishes Wi-Fi capability by direct redirection into group-writable props directory (linux/board/common/rootfs-overlay/etc/init.d/deferred/D30net:213; linux/board/common/rootfs-overlay/etc/init.d/deferred/D30net:219)

## Findings

### E01 — Critical — NEW — SSH loopback admission turns any local game/Nano process into a root-password oracle

- Verified location(s): `linux/board/common/rootfs-overlay/usr/libexec/thimsy/ssh-gate:88; linux/board/common/rootfs-overlay/etc/init.d/deferred/D50ssh:11; linux/board/common/rootfs-overlay/etc/init.d/deferred/D50ssh:52`
- Pattern: Trust boundary keyed to source address, not process identity; public default credential
- Concrete scenario: Wireless/USB debugging is enabled for a LAN host. A game, PortMaster script, browser helper or compromised Nano component connects to 127.0.0.1:22; ssh-gate admits loopback unconditionally and Dropbear accepts the public default root password unless changed. This is distinct from the known LAN default-password issue: the attacker need not be on the network at all.
- Refactor/fix direction: Do not admit loopback to the same Dropbear service, or require key-only auth for loopback and a per-boot local token; better, force password change before any SSH listener starts and bind separate listeners/policies per interface.
- Siblings/related: USB peer is IP-only at ssh-gate:103, so a Wi-Fi/Ethernet network numbered 10.73.0.0/24 can impersonate the gadget peer; compressed ULA fd::1 is missed by ssh-gate:49.
- Ledger files: `linux/board/common/rootfs-overlay/usr/libexec/thimsy/ssh-gate`, `linux/board/common/rootfs-overlay/etc/init.d/deferred/D50ssh`, `linux/configs/fragments/release.fragment`, `linux/configs/fragments/dev.fragment`

### E02 — High — NEW — Firmware-pack check can publish ok for extra files, zero entries, and stale cache keys

- Verified location(s): `linux/board/common/rootfs-overlay/etc/init.d/deferred/D62fwcheck:123; linux/board/common/rootfs-overlay/etc/init.d/deferred/D62fwcheck:147; linux/board/common/rootfs-overlay/etc/init.d/deferred/D62fwcheck:167`
- Pattern: Allowlist verification without set equality; cache key weaker than checked content
- Concrete scenario: D62 hashes only entries parsed from firmware.json. An unlisted firmware blob in firmware/ is ignored although the kernel loader can load it. A malformed/zero-entry manifest can reach the ok publication path. The cache key is only release+manifest_version, so changed files/device with same pair reuse stale ok.
- Refactor/fix direction: Parse with a real JSON parser, require device/release/manifest fields and at least the expected entry set, compare directory set exactly to manifest set, validate 64-hex hashes and normalized relative paths, and key cache by manifest hash plus device.
- Siblings/related: Manifest paths can contain ../ or symlinks; duplicate keys/entries and first-line parsing differ from JSON semantics.
- Ledger files: `linux/board/common/rootfs-overlay/etc/init.d/deferred/D62fwcheck`, `linux/tools/card_image.py`

### E03 — High — NEW — S00 uses firmware pack before integrity verification and accepts missing/malformed device identity

- Verified location(s): `linux/board/common/rootfs-overlay/etc/init.d/S00base:274; linux/board/common/rootfs-overlay/etc/init.d/S00base:285; linux/board/common/rootfs-overlay/etc/init.d/S00base:294`
- Pattern: Use-before-verify; fail-open identity check
- Concrete scenario: If firmware.json lacks a parseable device, pack_dev is empty, the mismatch check is skipped, and firmware_class.path is pointed at the pack. D62 runs later and is advisory, after module/firmware loading may already have consumed files.
- Refactor/fix direction: Require exact device match and manifest structural validity before setting firmware_class.path; ideally verify hashes in S00 or stage only verified files into a root-owned tmpfs.
- Siblings/related: Release/manifest version are logged, not enforced in S00; extra files are E02.
- Ledger files: `linux/board/common/rootfs-overlay/etc/init.d/S00base`, `linux/board/common/rootfs-overlay/etc/init.d/deferred/D62fwcheck`

### E04 — High — NEW — wpa-action invalid static IPv4 flushes the working address and records success

- Verified location(s): `linux/board/common/rootfs-overlay/usr/share/thimsy/net/wpa-action:48; linux/board/common/rootfs-overlay/usr/share/thimsy/net/wpa-action:160; linux/board/common/rootfs-overlay/usr/share/thimsy/net/wpa-action:204; linux/board/common/rootfs-overlay/usr/share/thimsy/net/wpa-action:213`
- Pattern: Validation weaker than consumer; active-state written before apply
- Concrete scenario: is_ipv4 accepts forms such as 999.999.999.999 and 1.2.3.4.5. apply_static flushes IPv4 addresses before add fails. The desired text was already moved to active, so later APPLY can consider it applied and not repair the now-addressless interface.
- Refactor/fix direction: Validate dotted-quad octets/prefix strictly, apply to a candidate state, verify address/route/DHCP process, and only then atomically publish active; on failure restore DHCP/previous state.
- Siblings/related: Duplicate keys do not clear earlier values; DISCONNECTED leaves address/proxy/active/udhcpc; IFACE/ID newline injection into active can forge dns/mtu lines for udhcpc.script.
- Ledger files: `linux/board/common/rootfs-overlay/usr/share/thimsy/net/wpa-action`, `linux/board/common/rootfs-overlay/etc/init.d/deferred/D30net`

### E05 — High — NEW — D30net publishes Wi-Fi capability by direct redirection into group-writable props directory

- Verified location(s): `linux/board/common/rootfs-overlay/etc/init.d/deferred/D30net:213; linux/board/common/rootfs-overlay/etc/init.d/deferred/D30net:219`
- Pattern: Root writes through replaceable name; inconsistent safe-publish pattern
- Concrete scenario: The props directory is group-writable without the protections D15swap documents. Nano can replace sys.thimsy.net.wifi with a symlink/hardlink before deferred D30net runs; root printf > truncates the target.
- Refactor/fix direction: Use the same root-owned temp + link/rename publication helper as swap/firmware-check, with lstat ownership/type checks and no follow.
- Siblings/related: Similar direct prop/run writes exist in S01props/S04board/D15swap/D20sound variants; centralize publish_prop().
- Ledger files: `linux/board/common/rootfs-overlay/etc/init.d/deferred/D30net`

### E06 — High — KNOWN — Card assembly silently reuses stale per-device genimage inputs

- Verified location(s): `linux/board/common/post-image.d/30-genimage.sh:30; linux/board/common/post-image.d/30-genimage.sh:37; linux/board/common/post-image.d/30-genimage.sh:55`
- Pattern: Stale artifact reuse; existence treated as freshness
- Concrete scenario: If an earlier card step is skipped, fails after partial output, or a previous run left rootfs.erofs/data.ext4/boot.img in cards/<id>/, genimage consumes them without hash, timestamp, device, release or input-manifest proof. A publishable card can mix current metadata with old root/boot.
- Refactor/fix direction: Write each run to a fresh staging directory or require a signed/hash manifest binding every input to target/device/release/commit; fail on unexpected pre-existing inputs.
- Siblings/related: Known stale publishable image theme; also 50-update-file and build.sh image dirs merge stale artifacts.
- Ledger files: `linux/board/common/post-image.d/30-genimage.sh`, `linux/board/common/post-image.d/lib/card.sh`, `linux/build.sh`

### E07 — Medium — NEW — Joey64 first-run partial seeding becomes permanent

- Verified location(s): `linux/package/joey64/first-run.sh:85; linux/package/joey64/first-run.sh:107; linux/package/joey64/first-run.sh:112; linux/package/joey64/first-run.sh:115; linux/package/joey64/first-run.sh:123`
- Pattern: Completion marker written despite optional-step failure; unescaped XML/mount parsing
- Concrete scenario: If ROM/data mkdir fails, variables are cleared but DataStore is still written with import_asked; existence of DataStore suppresses retry. If only one controls file exists, neither is seeded but DataStore still appears. tree_linux is inserted into XML without escaping, and /proc/mounts octal escapes are not decoded.
- Refactor/fix direction: Seed transactionally: write DataStore last only after required folders/files verify, or record per-item completion; XML-escape values and decode mount escapes.
- Siblings/related: joey64-run silently launches when seed files are missing; existing symlink DataStore suppresses seeding.
- Ledger files: `linux/package/joey64/first-run.sh`

### E08 — Medium — NEW — PortMaster run-port breaks relative script paths with directories

- Verified location(s): `linux/package/thimsy-portmaster/run-port:14; linux/package/thimsy-portmaster/run-port:15`
- Pattern: Validate path, change cwd, reuse original relative path
- Concrete scenario: run-port ports/foo.sh validates the file, cds to ports, then execs bash ports/foo.sh from inside ports, i.e. ports/ports/foo.sh. Bare filenames and absolute paths work, masking the bug.
- Refactor/fix direction: Canonicalize script to an absolute path before cd, or exec ./basename after cd; validate arguments before prepare side effects.
- Siblings/related: portmaster-prepare has no lock, tar merge never deletes removed files, sync failure still clears completion state, and relative symlink target calculation is cwd-based.
- Ledger files: `linux/package/thimsy-portmaster/run-port`, `linux/package/thimsy-portmaster/portmaster-prepare`

### E09 — High — NEW — build.sh internal --guarded flag is public CLI and bypasses the guard

- Verified location(s): `linux/build.sh:118; linux/build.sh:311`
- Pattern: Internal capability exposed as ordinary argument
- Concrete scenario: Any caller can run build.sh --guarded ... and skip build_guard lock/memory/load/Android-container checks that the normal path imposes. The flag is only a convention, not bound to the guard process.
- Refactor/fix direction: Pass guard proof via an inherited fd or a one-time token file created by build_guard, or make guarded mode an environment-free re-exec protocol not accepted from argv.
- Siblings/related: Build guard probes are env-overridable; Docker absence can be a note rather than refusal.
- Ledger files: `linux/build.sh`, `linux/tools/build_guard.sh`

### E10 — High — NEW — Buildroot and SDK trees are reused/executed on existence, not verified content

- Verified location(s): `linux/build.sh:333; linux/build.sh:571; linux/build.sh:572; linux/build.sh:588`
- Pattern: Existence-as-integrity for executable build inputs
- Concrete scenario: An interrupted or tampered /build/buildroot-$BR_VERSION directory is reused without checking against the pinned tarball. Tier SDK relocate-sdk.sh is executed based on presence, without hash/stamp binding to the tier build.
- Refactor/fix direction: Extract to a fresh directory, verify tarball hash before extraction and stamp extracted tree with hash; verify SDK tarball/relocate script hash before execution.
- Siblings/related: Docker image debian:trixie-slim and apt packages are unpinned; tier stamp is self-asserted text without image hashes.
- Ledger files: `linux/build.sh`

### E11 — Medium — KNOWN — Tier stamp can claim success before/without matching publish artifacts

- Verified location(s): `linux/build.sh:631; linux/build.sh:655`
- Pattern: Integrity marker not bound to artifacts
- Concrete scenario: Stamp is written before copying images to publish/images; copy failure can leave a success stamp. Card mode regenerates cards without updating stamp. Non-publish image dirs merge stale artifacts.
- Refactor/fix direction: Write stamp last after hashing/copying artifacts, include artifact hashes, and clean or namespace output dirs per build.
- Siblings/related: Known integrity-marker duplication; same device in multiple families silently picks last in card mode.
- Ledger files: `linux/build.sh`

### E12 — High — NEW — thimsy-import emit.sync managed-prefix check allows ../ escape and symlink-parent writes

- Verified location(s): `linux/tools/thimsy-import/thimsy_import/emit.py:46; linux/tools/thimsy-import/thimsy_import/emit.py:49`
- Pattern: Lexical prefix check instead of normalized containment
- Concrete scenario: A relpath such as generated/rk3566/../evil starts with a managed prefix and passes, then writes outside the managed directory. Existing symlinked parents also redirect writes/removals; check mode reads through symlinks.
- Refactor/fix direction: Normalize relpaths, reject absolute/.. components, resolve parent containment without following symlinks, and use dir_fd/openat-style no-follow writes.
- Siblings/related: Managed entries themselves are not traversal-validated; sync is not transactional.
- Ledger files: `linux/tools/thimsy-import/thimsy_import/emit.py`

### E13 — High — NEW — thimsy-import refresh tar/patch paths can escape scratch tree

- Verified location(s): `linux/tools/thimsy-import/thimsy_import/refresh.py:228; linux/tools/thimsy-import/thimsy_import/refresh.py:232; linux/tools/thimsy-import/thimsy_import/refresh.py:250; linux/tools/thimsy-import/thimsy_import/refresh.py:262; linux/tools/thimsy-import/thimsy_import/refresh.py:268`
- Pattern: Archive member and patch path traversal
- Concrete scenario: extract joins dest/rel where rel is tar member path after first component; top/../../evil writes outside dest. Patch touched paths are likewise not containment-checked before read/write/patch application.
- Refactor/fix direction: Reject absolute and .. components after normalization for tar members and patch paths; extract with a safe filter and verify resolved destination under scratch root.
- Siblings/related: Duplicate tar members last-win; fuzz application can leave a tree matching neither original nor intended series.
- Ledger files: `linux/tools/thimsy-import/thimsy_import/refresh.py`

### E14 — High — NEW — BL31 extract provenance is self-asserted JSON

- Verified location(s): `linux/tools/bl31_fit.py:32; linux/tools/bl31_fit.py:470; linux/tools/bl31_fit.py:476; linux/tools/bl31_fit.py:540`
- Pattern: Self-consistency mistaken for provenance
- Concrete scenario: An extract directory records source_kind and source_hashes_verified as plain JSON booleans/strings. Segment hashes prove only that files match the JSON; anyone can fabricate an extract claiming verified FIT provenance and swap will trust it.
- Refactor/fix direction: Bind extract to source hash with a MAC/signature or require re-verification from the original FIT/ELF; treat extract metadata as untrusted cache, not proof.
- Siblings/related: Weak FIT hash algorithms accepted; non-BL31 images in swap are copied without required hashes; stale segment files remain in reused extract dirs.
- Ledger files: `linux/tools/bl31_fit.py`

### E15 — Medium — NEW — Catalog build leaves stale board-id files and lock parity can skip missing info image

- Verified location(s): `linux/tools/catalog.py:1301; linux/tools/catalog.py:1483; linux/tools/catalog.py:1715`
- Pattern: Generated-tree sync without deletion; optional check for required artifact
- Concrete scenario: write_files writes changed files but does not delete generated board-id files for devices that stop being imported/disappear. Parity receives info_file=None when info.vfat is absent and can pass without comparing the info partition.
- Refactor/fix direction: Use managed-tree sync with deletion for generated outputs; make info image required when layout has an info entry.
- Siblings/related: UrlFetcher cache is URL-hash keyed without revalidation; lock output dirs retain stale assets; manifest_version can reset if previous lock is wrong/missing.
- Ledger files: `linux/tools/catalog.py`

### E16 — High — NEW — assets_allowlist install follows destination symlinks outside DEST

- Verified location(s): `linux/tools/assets_allowlist.py:584; linux/tools/assets_allowlist.py:612; linux/tools/assets_allowlist.py:613; linux/tools/assets_allowlist.py:627; linux/tools/assets_allowlist.py:634; linux/tools/assets_allowlist.py:693`
- Pattern: Source containment checked, destination containment not checked
- Concrete scenario: install resolves source but mkdir/copyfile follow symlinked destination parents/files. A pre-planted symlink in DEST redirects assets, replacements, licences, report or left-out writes outside DEST; partial installs remain on later errors.
- Refactor/fix direction: Create destination dirs with no-follow semantics, lstat each component, write via temp+rename in the destination directory, and roll back or stage the whole install.
- Siblings/related: FIFO/device sources are not type-checked before copyfile; ASSETS.md parsing is heuristic and can silently map rows to wrong paths.
- Ledger files: `linux/tools/assets_allowlist.py`

### E17 — Medium — NEW — GPU/Bluetooth packs reuse incomplete trees and miss files outside pattern lists

- Verified location(s): `linux/package/thimsy-gpu-pack/src/gpu_pack.py:53; linux/package/thimsy-gpu-pack/src/gpu_pack.py:124; linux/package/thimsy-gpu-pack/src/gpu_pack.py:201; linux/tools/bt_pack.py:76; linux/tools/bt_pack.py:324`
- Pattern: Pattern-list completeness and existence-based reuse
- Concrete scenario: gpu_pack reuses a prior pack if gpu.json exists, without driver/file/hash completeness. Mesa files outside PATTERNS or under a symlinked usr/lib/dri can remain in tier root or be omitted. bt_pack silently skips missing EXTRA/listed dirs and checks required programs by basename anywhere.
- Refactor/fix direction: Record and verify a pack manifest with driver, file hashes and completeness; derive Mesa file set from package file lists/ELF closure rather than patterns; fail on missing expected inputs.
- Siblings/related: Both duplicate copy/remove/mkfs.erofs logic; bt_pack duplicates elf_deps DT_NEEDED parsing.
- Ledger files: `linux/package/thimsy-gpu-pack/src/gpu_pack.py`, `linux/tools/bt_pack.py`, `linux/tools/elf_deps.py`

### E18 — Medium — NEW — elf_deps false-passes malformed ELF and same-name libraries anywhere

- Verified location(s): `linux/tools/elf_deps.py:52; linux/tools/elf_deps.py:109; linux/tools/elf_deps.py:195`
- Pattern: Name-only dependency satisfaction; parse failure treated as non-ELF
- Concrete scenario: Malformed/truncated ELF returns None and is skipped. DT_NEEDED is satisfied by any same-named file anywhere in the tree regardless of search path, RUNPATH, architecture or broken symlink target. Only GLIBC version needs are checked.
- Refactor/fix direction: Distinguish non-ELF from corrupt ELF and fail the latter; resolve libraries through target search paths/RUNPATH and ELF class/machine; check GLIBCXX/CXXABI and other version namespaces.
- Siblings/related: Whole files are read into memory; string offsets beyond EOF can yield empty/wrong names.
- Ledger files: `linux/tools/elf_deps.py`, `linux/tools/bt_pack.py`

### E19 — Medium — KNOWN — Placeholder hashes and TODO versions are pending, not release-blocking by default

- Verified location(s): `linux/tools/lint_packages.py:37; linux/tools/lint_packages.py:41; linux/tools/lint_packages.py:562; linux/package/libretro-flycast/libretro-flycast.mk:15; linux/package/seedlessds/seedlessds.mk:21`
- Pattern: Pending state exits success unless caller remembers --strict
- Concrete scenario: Many package .hash files contain TODO(G10) placeholders and several packages have VERSION=TODO. lint_packages reports pending but exits 0 without --strict; pin_hashes --check verifies only pinned files that are found and unknown --package silently succeeds.
- Refactor/fix direction: Make publish/release builds require strict lint and complete hash coverage; fail unknown package names and missing pinned downloads.
- Siblings/related: Known silent-skip/pending theme, with package-specific evidence across libretro/seedlessds/flycast/mame/yaba/mupen packages and most .hash files.
- Ledger files: `linux/tools/lint_packages.py`, `linux/tools/pin_hashes.py`, `linux/package/libretro-flycast/libretro-flycast.mk`, `linux/package/seedlessds/seedlessds.mk`

### E20 — Medium — NEW — defconfig release policy does not model Kconfig selects/defaults

- Verified location(s): `linux/tools/defconfig.py:875; linux/tools/defconfig.py:888`
- Pattern: Text-fragment policy vs effective Kconfig semantics
- Concrete scenario: Release checks inspect fragment values and overlay inittab, but Kconfig defaults/selects/implies or package defaults can enable getty/adbd/root login after make defconfig. --verify-config treats selected-but-not-set as warning only; --info prints errors=N but returns 0.
- Refactor/fix direction: Verify effective .config for publish targets and fail on forbidden effective symbols regardless of source; make --info exit nonzero on merge errors.
- Siblings/related: Fragment refs and target names are joined into paths without traversal validation; duplicate external symbols overwrite.
- Ledger files: `linux/tools/defconfig.py`, `linux/configs/fragments/release.fragment`, `linux/configs/fragments/dev.fragment`

### E21 — Medium — NEW — FIT verification checks only default configuration and accepts weak structural proofs

- Verified location(s): `linux/tools/fit.py:230; linux/tools/fit.py:240; linux/tools/fit.py:255; linux/tools/fit.py:459; linux/tools/fit.py:503; linux/tools/fit.py:579`
- Pattern: Partial readback verification
- Concrete scenario: verify_fit checks default config only; extra configurations/images can be inconsistent. Kernel is zstd-magic only, DTB is magic only, arch/load/entry and bootargs root/init are not fully verified. Precompressed kernel without frame content size skips overlap check. Stale boot.img remains on failure.
- Refactor/fix direction: Verify every configuration/image, DTB structure, load/entry ranges and bootargs; require content-size or decompress to measure; publish boot.img atomically and remove stale outputs on failure.
- Siblings/related: fit.py and bl31_fit.py duplicate FDT parsing with different duplicate semantics.
- Ledger files: `linux/tools/fit.py`, `linux/tools/bl31_fit.py`

### E22 — Medium — NEW — GPT/genimage checker coerces invalid sizes and warns on non-booting idbloader

- Verified location(s): `linux/tools/gpt_check.py:702; linux/tools/gpt_check.py:816; linux/tools/gpt_check.py:995`
- Pattern: Warning/coercion where layout validity is binary
- Concrete scenario: Zero-size partitions are coerced to one sector in checks. Bad RKNS idbloader magic is warning-only, so a card can pass with a non-booting loader. Duplicate partition names collapse in GUID pinning.
- Refactor/fix direction: Fail zero/negative/unaligned sizes, duplicate names/GUIDs and bad loader magic for families that require RKNS; keep warnings only for truly optional facts.
- Siblings/related: Genimage parser is a subset and can disagree with libconfuse on expressions/escapes.
- Ledger files: `linux/tools/gpt_check.py`, `linux/tools/card_image.py`

### E23 — Medium — NEW — card_image manifest/README generation trusts duplicate and placeholder-bearing inputs

- Verified location(s): `linux/tools/card_image.py:118; linux/tools/card_image.py:577; linux/tools/card_image.py:596; linux/tools/card_image.py:621`
- Pattern: Generated metadata without schema validation; predictable tmp
- Concrete scenario: firmware_json keeps first duplicate path and does not validate path/hash/source/device/release/manifest_version. README replacement is sequential, so model text containing @VERSION@/@DEVICE@ is substituted again. Predictable out.tmp follows symlinks and is not fsynced.
- Refactor/fix direction: Validate manifest schema and uniqueness, single-pass README substitution with control-character rejection, and O_EXCL temp+fsync+rename publication.
- Siblings/related: pin_cfg exact-line regex can refuse valid genimage formatting or insert into comment/string lookalikes.
- Ledger files: `linux/tools/card_image.py`

### E24 — Medium — NEW — Hotkey profile generation leaves stale profiles and follows output symlinks

- Verified location(s): `linux/tools/hotkey_profiles.py:197; linux/tools/hotkey_profiles.py:207; linux/tools/hotkey_profiles.py:214`
- Pattern: Generated output sync without deletion/containment
- Concrete scenario: Output directory stale profiles are not removed when definitions disappear. Writes follow symlinks and are non-atomic. --check does not verify definitions exist unless provision_paths are present, and definition IDs are used in paths without traversal validation.
- Refactor/fix direction: Managed-sync output dir, validate IDs as path components, write atomically, and make --check validate the full definition/profile graph.
- Siblings/related: Duplicate JSON keys last-win; malformed action/driver types can crash uncaught.
- Ledger files: `linux/tools/hotkey_profiles.py`

### E25 — Medium — NEW — ss_creds kept header and inputs sidecar create stale-secret and guessing-oracle risks

- Verified location(s): `linux/tools/ss_creds.py:144; linux/tools/ss_creds.py:170; linux/tools/ss_creds.py:185; linux/tools/ss_creds.py:194; linux/tools/ss_creds.py:208`
- Pattern: Cache trust and unsalted credential fingerprint
- Concrete scenario: A kept header is trusted if the inputs stamp matches; header content/mode/plaintext are not rechecked, so tampering persists. The .inputs sidecar is unsalted SHA256 over credential contents plus path/generator/tool, enabling offline guessing verification if leaked.
- Refactor/fix direction: Re-verify header properties on reuse, store stamp with a keyed MAC or in a root-only location, and avoid deterministic fingerprints of low-entropy credentials.
- Siblings/related: Sidecar write follows symlink; out dir chmod 0700 can change a pre-existing shared directory.
- Ledger files: `linux/tools/ss_creds.py`

### E26 — Medium — KNOWN — Init/config-as-code and shell JSON parsing create inconsistent trust semantics

- Verified location(s): `linux/board/common/rootfs-overlay/etc/thimsy/init.conf:6; linux/board/common/post-image.d/lib/card.sh:119; linux/board/common/post-image.d/lib/card.sh:120`
- Pattern: Sourced config and regex JSON as shared platform layer
- Concrete scenario: init.conf and card.conf are sourced as shell, so config can override tool variables and tunables. Shell JSON helpers take first matching key anywhere, truncate escaped quotes, and differ from Python/real JSON duplicate-key semantics. Family/device IDs flow into paths without consistent validation.
- Refactor/fix direction: Parse configs as data with allowlisted keys; use one JSON parser/helper for device/firmware/board facts; validate IDs/family names once at ingress.
- Siblings/related: Known duplicated credential/settings/build-prop parsing; D35/S04/D62 each hand-parse JSON differently.
- Ledger files: `linux/board/common/rootfs-overlay/etc/thimsy/init.conf`, `linux/board/rk3566/card.conf`, `linux/board/qemu-aarch64-virt/card.conf`, `linux/board/common/post-image.d/lib/card.sh`

### E27 — Medium — NEW — Post-image card.sh silently ignores unknown options and duplicate roles

- Verified location(s): `linux/board/common/post-image.d/lib/card.sh:67; linux/board/common/post-image.d/lib/card.sh:75; linux/board/common/post-image.d/lib/card.sh:94; linux/board/common/post-image.d/lib/card.sh:127`
- Pattern: Fail-open CLI parsing in build pipeline
- Concrete scenario: Unknown options/extra positionals are ignored. A typo such as --familyy=rk3566 can leave ROLE=none and exit 0 as skipped. Duplicate tier/hw roles last-win. Default device discovery does not validate IDs like THIMSY_DEVICES does.
- Refactor/fix direction: Reject unknown/duplicate arguments, validate family/device IDs, and require explicit role for card-producing invocations.
- Siblings/related: card_part_bytes awk parser coerces malformed sizes and ends partitions at first nested brace.
- Ledger files: `linux/board/common/post-image.d/lib/card.sh`

### E28 — Medium — KNOWN — 10-erofs silently degrades missing target/GPU/overlay/board-id inputs

- Verified location(s): `linux/board/common/post-image.d/10-erofs.sh:96; linux/board/common/post-image.d/10-erofs.sh:112; linux/board/common/post-image.d/10-erofs.sh:124; linux/board/common/post-image.d/10-erofs.sh:128; linux/board/common/post-image.d/10-erofs.sh:185; linux/board/common/post-image.d/10-erofs.sh:194`
- Pattern: Silent-success seam in image assembly
- Concrete scenario: TARGET_DIR unset still produces roots without modules/firmware. Missing GPU pack falls back to tier Mesa, missing family overlay is skipped, missing board-id boots unchecked. Stage reuse can carry contamination across devices; mkfs.erofs writes directly to final rootfs.erofs.
- Refactor/fix direction: Fail when expected inputs are absent for the selected family/device; fresh stage per device; write EROFS to temp and rename after verification.
- Siblings/related: Known symlink-stage/stale-image issue; EROFS level/pcluster config values are concatenated without numeric validation.
- Ledger files: `linux/board/common/post-image.d/10-erofs.sh`

### E29 — Medium — NEW — build.props values are written before sanitization and build type is inferred too narrowly

- Verified location(s): `linux/board/common/post-build.d/20-build-props.sh:59; linux/board/common/post-build.d/20-build-props.sh:142; linux/board/common/post-build.d/20-build-props.sh:146; linux/board/common/post-build.d/20-build-props.sh:151; linux/board/common/post-build.d/20-build-props.sh:157`
- Pattern: Env/config injection into property file; classification by two signals
- Concrete scenario: THIMSY_VERSION, target, arch and initially OS version are written to build.props without newline sanitization; printable check happens after writing. Builder-controlled values can inject arbitrary ro.* lines. Build type is release unless root login/getty, ignoring devtools/dropbear/adbd-like signals.
- Refactor/fix direction: Validate all property values before opening output, reject CR/LF/control, and derive build type from the same release policy used by defconfig.py.
- Siblings/related: clip() uses locale-sensitive cut -c, not guaranteed byte clipping for multibyte text.
- Ledger files: `linux/board/common/post-build.d/20-build-props.sh`, `linux/tools/defconfig.py`

### E30 — Medium — NEW — QEMU runner --work can delete the card and comma-bearing paths inject QEMU options

- Verified location(s): `linux/board/qemu-aarch64-virt/run-qemu.sh:51; linux/board/qemu-aarch64-virt/run-qemu.sh:102; linux/board/qemu-aarch64-virt/run-qemu.sh:105; linux/board/qemu-aarch64-virt/run-qemu.sh:120`
- Pattern: Destructive path aliasing; option-string injection
- Concrete scenario: If --work equals the card path or an existing important file, rm -f deletes it before copy. Drive/QMP paths containing commas are embedded in comma-separated QEMU option strings and can add fields. Dry-run quoting does not escape single quotes.
- Refactor/fix direction: Refuse work path aliasing card/input or existing non-temp files; use QEMU -drive/-qmp forms that escape commas or reject commas; shell-quote dry-run output correctly.
- Siblings/related: Grow/SMP/mem accept zero and fail late in QEMU.
- Ledger files: `linux/board/qemu-aarch64-virt/run-qemu.sh`

### E31 — Medium — NEW — ovz-run signals PIDs/groups identified by stale files and argv matching

- Verified location(s): `linux/tools/overlay-z/scripts/ovz-run:22; linux/tools/overlay-z/scripts/ovz-run:28; linux/tools/overlay-z/scripts/ovz-run:34; linux/tools/overlay-z/scripts/ovz-run:63; linux/tools/overlay-z/scripts/ovz-run:65`
- Pattern: PID reuse and spoofable process identity in dev tool
- Concrete scenario: Session is found by executable path string, Nano PID from file is signalled as a process group without comm/start-time validation, and game PID from prop is not numeric-validated. A stale/reused PID can stop/kill an unrelated group; session PID reuse can CONT the wrong process.
- Refactor/fix direction: Validate pid numeric, /proc/PID/stat starttime and comm/exe, and process-group leadership before signalling; record starttime with pidfiles.
- Siblings/related: rcK has the same game-PID-as-PGID pattern; D35/D50 pidfile helpers are duplicated with partial checks.
- Ledger files: `linux/tools/overlay-z/scripts/ovz-run`

### E32 — Low — NEW — Overlay/GPU test tools can report biased or false-pass measurements

- Verified location(s): `linux/tools/overlay-z/src/ovz_game.c:501; linux/tools/overlay-z/src/ovz_plane.c:501; linux/tools/gpu-lock-test/src/gpu_lock_test.c:501`
- Pattern: Measurement code without validity guards
- Concrete scenario: Overlay stats reservoir replacement is deterministic n%cap after full, NaN/inf poison summaries, foreign flip events can leave pending state, and plane dump truncates formats/enum names silently. GPU lock probe/status paths have stale GL error and stdout interleaving risks. These are dev tools, but their PASS/recorded outputs drive platform decisions.
- Refactor/fix direction: Use proper reservoir sampling or store all samples, reject non-finite samples, annotate truncated dumps, drain GL errors before measurement, and serialize status output.
- Siblings/related: ovz-sample maps check passes one SDL2 plus one SDL3 despite comment that two SDLs fail; mod_Thimsy display size accepts 0x0/huge values.
- Ledger files: `linux/tools/overlay-z/src/ovz_game.c`, `linux/tools/overlay-z/src/ovz_plane.c`, `linux/tools/gpu-lock-test/src/gpu_lock_test.c`, `linux/package/thimsy-portmaster/mod_Thimsy.txt`

### E33 — Medium — NEW — Package recipes duplicate libretro boilerplate and hide conditional/version drift

- Verified location(s): `linux/package/libretro/libretro.mk:1; linux/package/libretro-flycast/libretro-flycast.mk:15; linux/package/seedlessds/seedlessds.mk:21`
- Pattern: Missed sharing in package metadata; first-assignment linting
- Concrete scenario: Dozens of libretro recipes repeat version/site/licence/install boilerplate with small variations. lint_packages collects conditional assignments and first value wins, so effective Buildroot values can differ from linted values. TODO versions remain in flycast/mamearcade/mupen64plus-next/yabasanshiro/seedlessds.
- Refactor/fix direction: Generate libretro recipes from a table or a shared macro with explicit overrides; lint effective values via Buildroot variable expansion for publish targets.
- Siblings/related: Non-commercial licence cores are individually labelled but no single policy gate distinguishes redistributable vs non-commercial sets.
- Ledger files: `linux/package/libretro/libretro.mk`

### E34 — Medium — NEW — Schemas allow unsafe paths/defaults that downstream shell/make consumers do not

- Verified location(s): `linux/schema/device.schema.json:30; linux/schema/device.schema.json:62; linux/tools/thimsy-import/thimsy_import/fwinstall.py:1; linux/tools/thimsy-import/thimsy_import/devicejson.py:1`
- Pattern: Schema validity weaker than consumer safety
- Concrete scenario: Device/catalog/emulator schemas are draft-07 but the in-tree validator implements a subset with different $ref/pattern semantics. Firmware paths can contain spaces/make metacharacters that package_mk emits unquoted; download URL scheme and commit safety are not constrained.
- Refactor/fix direction: Align validator with JSON Schema or reject unsupported constructs; add path/URL/commit patterns at schema and generator layers; quote make output.
- Siblings/related: Recursive $ref can infinite-loop validator; JSON pointer ~0/~1 unescaping is missing.
- Ledger files: `linux/tools/thimsy-import/thimsy_import/fwinstall.py`, `linux/tools/thimsy-import/thimsy_import/devicejson.py`

### E35 — Medium — NEW — thimsy-import readers trust upstream tree links and heuristic parsers

- Verified location(s): `linux/tools/thimsy-import/thimsy_import/rocknix.py:1; linux/tools/thimsy-import/thimsy_import/dts.py:1; linux/tools/thimsy-import/thimsy_import/options.py:1; linux/tools/thimsy-import/thimsy_import/linuxmk.py:1`
- Pattern: Importer as parser of untrusted-ish upstream tree without containment
- Concrete scenario: rocknix.resolve follows symlinks/text-link files without containment, so an upstream tree can make the importer read arbitrary host files. DTS/options/linuxmk parsers are regex/heuristic and can silently take last match, ignore static branches, or misclassify dynamic values.
- Refactor/fix direction: Contain resolved paths under the ROCKNIX tree, record parser uncertainty as errors for security-relevant facts, and add differential tests against real shell/DTS parsers for sampled inputs.
- Siblings/related: Git HEAD ref path traversal, tag validation, dirty-tree state and handport classification are heuristic.
- Ledger files: `linux/tools/thimsy-import/thimsy_import/rocknix.py`, `linux/tools/thimsy-import/thimsy_import/dts.py`, `linux/tools/thimsy-import/thimsy_import/options.py`, `linux/tools/thimsy-import/thimsy_import/linuxmk.py`

### E36 — Low — KNOWN — Tests encode many behaviours but skip/false-pass seams remain

- Verified location(s): `linux/tests/test_rcs.py:1; linux/tests/test_packages.py:1; linux/tests/test_catalog_tool.py:1; linux/tests/qemu/test_qemu_boot.py:1`
- Pattern: Host tests with skips and fake tools; CI coverage gaps
- Concrete scenario: The batch has extensive host tests, but QEMU boot, cog patches, kernel patches, ss_creds and several rc/package tests skip when tools/fixtures are absent. Fake-tool tests can pass while real Buildroot/device paths remain unexercised. This matches the known silent-skip theme; individual files are dispositioned in the ledger.
- Refactor/fix direction: Make CI report skip reasons as failures for required capabilities, add device/QEMU smoke gates for boot/SSH/network/firmware paths, and add negative tests for E01-E16.
- Siblings/related: test_rcs.py is very large and string/fake based; splitting by subsystem would make missing coverage visible.
- Ledger files: `linux/tests/test_rcs.py`, `linux/tests/test_packages.py`, `linux/tests/test_catalog_tool.py`, `linux/tests/qemu/test_qemu_boot.py`

### E37 — Low — KNOWN — Vendored/generated patches and device data need provenance-bound regeneration, not hand drift

- Verified location(s): `linux/gpl/generated/rk3566/PROVENANCE:1; linux/generated/rk3566/firmware.json:1; linux/generated/catalog-index.json:1`
- Pattern: Generated artifacts checked in with partial provenance
- Concrete scenario: Generated rk3566/catalog/firmware/DTS/config files and 98 patches are dispositioned per file in the ledger. Several patches lack format-patch headers, duplicate patch numbers exist in device series, and SDL/Cog patches are large platform forks. Without regeneration checks in this batch, drift between generated outputs and importer inputs is only caught by golden tests for sampled families.
- Refactor/fix direction: Regenerate in CI and diff, require provenance headers or an explicit no-header allowlist, and fail duplicate patch numbers within a series unless order is declared in series file.
- Siblings/related: Known patch-series size/merge-driver concern; SDL2/SDL3 kmsdrm patches duplicate ~2.4k lines each.
- Ledger files: `linux/gpl/generated/rk3566/PROVENANCE`, `linux/generated/rk3566/firmware.json`, `linux/generated/catalog-index.json`

### E38 — Low — NEW — Docs describe security-sensitive defaults without a single release checklist

- Verified location(s): `linux/docs/init.md:1; linux/docs/session.md:1; linux/docs/update.md:1; linux/README.md:1`
- Pattern: Documentation drift risk for defaults and recovery
- Concrete scenario: Docs are extensive but security defaults are spread across init/session/update/README and fragment comments. A reader can miss that SSH default password, dev root login, firmware-pack advisory check and PortMaster script execution interact.
- Refactor/fix direction: Add a release security checklist generated from fragments/D50ssh/D62fwcheck facts and link it from README/init/session/update.
- Siblings/related: mod_Thimsy.txt is labelled docs but is sourced shell; classification should be production.
- Ledger files: `linux/docs/init.md`, `linux/docs/session.md`, `linux/docs/update.md`, `linux/README.md`, `linux/package/thimsy-portmaster/mod_Thimsy.txt`

## Coverage and gaps

- Every production/build file was reviewed individually at source level; tests, vendored/generated, data, docs and binary files have per-file ledger dispositions with size/hash and type-specific notes.
- No full Buildroot build, device boot, QEMU boot, or hardware test was run in this batch; binary files were dispositioned by metadata/hash/path, not executed or fully reverse-engineered.
- Large generated catalog/kernel config/DTS and patch files were checked for provenance, structure, duplicate/series issues and security-sensitive patterns; line-by-line semantic review of every vendored patch hunk is not claimed.


---

# Batch F-installer-tools-mods-findings.md

# Batch F-installer-tools-mods adversarial review

Head: `373eaef6` (worktree verified `373eaef6bc5390799609d20c49cff524201e6a66`). Files reviewed: 558/558. No fixes/commits.

Findings: 68 total; NEW 57, KNOWN 11; severity high 5, medium 34, low 29.

Counting rule: ledger `findings_count` counts findings whose Locations list references that file (primary or sibling location). Status is `reviewed-finding` iff count > 0, else `reviewed`.

Verification: bash -n all listed .sh; Python ast.parse all listed .py; JSON/YAML/XML parse (devcontainer is JSONC); duplicate JSON/YAML key scan; exact-duplicate scan; catalog i18n 22 files x 244 keys placeholder parity; registry/emulator/hotkey/profile/console/Dolphin cross-checks. Not run: cargo/flutter/dart/shellcheck (not on PATH), device/flash, full builds. Semantic translation quality and every guide sentence were not individually judged; guide duplication/support shape were checked.

## F01 [high] [NEW] Card/storage approval keys are newline-joined and collide

- Locations: `installer/app/lib/state/app_state.dart:472`, `installer/app/lib/state/app_state.dart:516`
- Pattern: Approval binding by ambiguous string concatenation
- Scenario: Paths containing newlines can make different drive/image/root tuples produce the same key, transferring a dry-run/preview approval to different inputs.
- Refactor: Use a structured record/tuple or length-prefixed/hash of canonical fields; add newline-path tests.
- Siblings: Both card and storage keys; other approval state is otherwise carefully bound.

## F02 [high] [NEW] Clean/free-up can race runs and stale workspace items

- Locations: `installer/app/lib/state/app_state.dart:403`, `installer/app/lib/state/app_state.dart:1455`, `installer/app/lib/widgets/free_up_space.dart:63`
- Pattern: busy excludes clean/prepare/one-shot work; no generation guard on clean list
- Scenario: Clean can delete scratch/image/backup while build/flash/card/storage uses it; changing workspace during listing can show/delete old-workspace items under the new workspace; dialog shows stale items while loading.
- Refactor: One operation gate in AppState, workspace generation on clean/space/catalog/plan loads, disable Run while loading.
- Siblings: checkSpace/loadCatalog/loadPlans/startBuild input capture have the same stale-completion shape.

## F03 [high] [NEW] Default-workspace writability probe follows a preplanted symlink and truncates its target

- Locations: `installer/app/lib/state/default_workspace.dart:92`
- Pattern: Predictable temp name + writeAsStringSync follows symlinks
- Scenario: In a shared Downloads/app folder a planted symlink at the predictable probe name truncates the target, then the link is deleted.
- Refactor: Create with exclusive/no-follow semantics in a private subdir, random suffix, verify identity before delete.
- Siblings: Lexical macFolderUsable and relative env fallbacks in same file do not resolve symlinks.

## F04 [high] [NEW] ProcessEngine._one can return success payload despite later error/failed result

- Locations: `installer/app/lib/engine/process_engine.dart:46`
- Pattern: Silent success: first matching event wins
- Scenario: Catalog/plan/space event followed by error and ok:false result is still returned as success; later errors are ignored.
- Refactor: Collect terminal result; fail if any error event or ok:false arrives, regardless of payload order.
- Siblings: Fake engine permissiveness and events.dart default-available amplify false confidence.

## F05 [medium] [NEW] Unbounded engine/app logs

- Locations: `installer/app/lib/engine/process_engine.dart:18`, `installer/app/lib/state/app_state.dart:46`
- Pattern: Unbounded in-memory log lists
- Scenario: Long flash/detect/tool stderr grows memory, clipboard and RunView join/render cost without cap.
- Refactor: Ring buffer with dropped-line marker; render tail/virtualized.
- Siblings: stderrLog, RunState.log, unknown-event JSON encoding.

## F06 [medium] [NEW] Engine event decoding is inconsistently defensive

- Locations: `installer/app/lib/engine/events.dart:29`, `installer/app/lib/engine/events.dart:473`, `installer/app/lib/engine/events.dart:630`
- Pattern: Mixed _s() coercion and direct as String? casts; permissive defaults
- Scenario: A non-string optional field throws, whole event including errors becomes a raw log line; Plan.available defaults true, worksOn treats unknown hosts as Linux-like, no JSONL line cap.
- Refactor: One schema decoder with typed coercion, explicit unknown-host handling, line cap.
- Siblings: Prompt/error/plan/guide/space/detected fields.

## F07 [medium] [NEW] Fake engine is a drifted second catalog and permissive oracle

- Locations: `installer/app/lib/engine/fake_engine.dart:163`, `installer/app/lib/engine/fake_engine.dart:424`, `installer/app/lib/engine/fake_engine.dart:443`
- Pattern: Second hand-maintained catalog; unknown device defaults to RG Cube
- Scenario: Linux small profile exists on devices but not fake profile list; unknown IDs silently exercise Cube; build/unlock/space/clean/storage/card omit real refusals.
- Refactor: Generate fake catalog from real catalog fixtures; throw on unknown ID; model refusal table.
- Siblings: Overlaps known fake/real parity concern; these drift examples are new.

## F08 [medium] [NEW] AppState async completions are not uniformly generation/handle guarded

- Locations: `installer/app/lib/state/app_state.dart:600`, `installer/app/lib/state/app_state.dart:679`, `installer/app/lib/state/app_state.dart:754`, `installer/app/lib/state/app_state.dart:1561`
- Pattern: Stale async completion overwrites newer state
- Scenario: Concurrent catalog/plan/space loads and _follow onDone can apply old results/approvals to new state; stream onError can leave running=true.
- Refactor: Generation token per load/run, onError terminal handling, snapshot inputs at start.
- Siblings: loadCleanItems, startBuild, card/storage approval callbacks.

## F09 [medium] [NEW] Shutdown/dispose do not cover one-shot engine work

- Locations: `installer/app/lib/state/app_state.dart:1434`
- Pattern: Incomplete lifecycle ownership
- Scenario: Catalog/plan/space/driver/clean one-shots are untracked; preseed cannot cancel and can hang close; dispose fire-and-forgets shutdown then completions may notify after dispose.
- Refactor: Track all engine futures, cancellable preseed, guard notifyListeners.
- Siblings: ProcessEngine exitCode wait is similarly unbounded except cancel.

## F10 [low] [NEW] Host defaults to Linux before catalog load; journey/reset state leaks

- Locations: `installer/app/lib/state/app_state.dart:240`, `installer/app/lib/state/app_state.dart:1733`
- Pattern: Wrong platform default and partial reset
- Scenario: Windows/macOS briefly get Linux filtering/driver logic; reset leaves dry-run/flash mode, clean/space errors and card/storage/preseed inputs.
- Refactor: Unknown host state until catalog; single reset table tested per step.
- Siblings: Duplicate journey modes also create duplicate radio keys.

## F11 [medium] [NEW] Home shell dialog flag drops host errors; language can change mid-run

- Locations: `installer/app/lib/screens/home_shell.dart:49`, `installer/app/lib/screens/home_shell.dart:111`
- Pattern: Shared modal flag for independent dialogs
- Scenario: Host error arriving while space dialog open is cleared then dropped; changing language during a run reloads catalog/plans and changes subsequent engine language.
- Refactor: Queue dialogs by kind; lock language while busy or snapshot per run.
- Siblings: Picker/dialog callbacks in screens lack uniform mounted/snapshot checks.

## F12 [low] [NEW] Journey screen hardcodes journey IDs; guide links lack scheme allowlist

- Locations: `installer/app/lib/screens/journey_screen.dart:1`, `installer/app/lib/widgets/common.dart:1`
- Pattern: Engine/catalog extensibility not honored; unvalidated external link
- Scenario: A third journey from engine is invisible/unselectable; catalog guide link is Uri.parse-launched without scheme allowlist.
- Refactor: Render journeys from plan data; allow https only (or explicit schemes).
- Siblings: formatBytes renders 0/negative as dash and 999999 as 1000 KB.

## F13 [low] [NEW] Search/sort and icon generation narrowness

- Locations: `installer/app/lib/state/device_search.dart:1`, `installer/app/tool/make_icons.py:1`
- Pattern: Hand-rolled text/path parsing
- Scenario: Search does not fold diacritics, sort unstable for equal maker/name; icon SVG parser handles only first d= absolute M/L/Z, no exponents/relative commands, non-atomic writes, no Android icon.
- Refactor: Normalize diacritics, stable sort key, real SVG path parser, atomic writes.
- Siblings: languages.dart zh-cn/pt-BR fallbacks; main.dart discards language-save result.

## F14 [medium] [NEW] linux-next devcontainer/compose still share nano-144 work volume

- Locations: `.devcontainer/devcontainer.json:2`, `.devcontainer/devcontainer.json:12`, `compose.yaml:11`, `compose.yaml:89`
- Pattern: Shared/platform mixing; branch state not isolated
- Scenario: On linux-next the shared thimsy-os-nano-work volume mixes downloads/images/artifacts with nano-144 despite comments promising per-branch work.
- Refactor: Branch-scoped volume/name or explicit shared-cache split.
- Siblings: Privileged compose service is documented for loop mounts but widens blast radius.

## F15 [low] [NEW] Host-tests duplicates apt and Nano fetch/compose blocks

- Locations: `.github/workflows/host-tests.yml:45`, `.github/workflows/host-tests.yml:103`, `.github/workflows/host-tests.yml:57`, `.github/workflows/host-tests.yml:114`
- Pattern: Missed sharing in CI
- Scenario: Setup drift between host and scenarios jobs silently changes coverage.
- Refactor: Composite action/reusable workflow for setup+compose.
- Siblings: Installer workflow repeats matrix/tool setup across jobs.

## F16 [medium] [KNOWN] Installer PR path filter omits pactool/lptool

- Locations: `.github/workflows/installer.yml:9`
- Pattern: Second hand-maintained path list
- Scenario: PR touching only scripts/pactool.py or scripts/lptool.py does not trigger installer CI (push list includes them).
- Refactor: Share one path list; add workflow lint comparing push/PR paths.
- Siblings: Known from prior review, still present at 373eaef6.

## F17 [medium] [NEW] Installer packaging masks missing license/notice and chmods all tools

- Locations: `.github/workflows/installer.yml:399`, `.github/workflows/installer.yml:400`
- Pattern: Silent success in release packaging
- Scenario: Missing LICENSE/NOTICE ships unnoticed; chmod +x tools/* makes libraries/data executable and masks failures; version grepped from first Cargo version line.
- Refactor: Fail on missing files, chmod named executables only, parse manifest version.
- Siblings: Floating windows/macos-latest, Rust stable, unpinned unzip; pins job scans only .yml.

## F18 [low] [NEW] Pubspec/Gradle/Android template leftovers

- Locations: `installer/app/pubspec.yaml:4`, `installer/app/pubspec.yaml:15`, `installer/app/android/app/build.gradle.kts:36`, `installer/app/android/app/src/main/AndroidManifest.xml:3`
- Pattern: Unpinned/template config
- Scenario: Version stays 0.1.0+1, intl:any, Gradle wrapper has no distributionSha256Sum, Android release uses debug signing and label thimsy_installer.
- Refactor: Pin intl, add wrapper checksum, real signing/label or remove Android target until shipped.
- Siblings: CI --enforce-lockfile mitigates pubspec only.

## F19 [medium] [NEW] Linux runner is non-unique; multiple installers can race one workspace

- Locations: `installer/app/linux/runner/my_application.cc:138`
- Pattern: No single-instance guard
- Scenario: Two app instances can run engines against same workspace/job/device unless engine locking fully mitigates.
- Refactor: Unique GApplication or workspace lock with clear refusal.
- Siblings: Windows/macOS runners have separate template issues below.

## F20 [low] [NEW] Windows runner null-deref and message-loop template bugs

- Locations: `installer/app/windows/runner/flutter_window.cpp:65`, `installer/app/windows/runner/main.cpp:18`, `installer/app/windows/runner/main.cpp:36`
- Pattern: Generated runner code not hardened
- Scenario: WM_FONTCHANGE dereferences flutter_controller_ without null check; CoInitializeEx result ignored; GetMessage -1 is truthy and loops.
- Refactor: Null-check, check COM result, handle GetMessage -1.
- Siblings: win32_window Create/Destroy/UnregisterClass/GetClientArea have sibling lifecycle issues.

## F21 [low] [NEW] macOS RunnerTests appears dead

- Locations: `installer/app/macos/RunnerTests/RunnerTests.swift:5`
- Pattern: False-confidence template test
- Scenario: Swift Testing imported but no @Test/suite annotation, so the test likely never runs.
- Refactor: Annotate or delete; assert test count in CI.
- Siblings: Generated registrants/CMake otherwise look standard.

## F22 [medium] [NEW] Catalog/engine/app versions are three hand-maintained values

- Locations: `installer/catalog/catalog.yaml:3`, `installer/engine/crates/thimsy-engine/src/lib.rs:51`, `installer/app/pubspec.yaml:4`
- Pattern: Second hand-maintained version list
- Scenario: catalog 0.1.0-test22 duplicates INSTALLER_VERSION while app remains 0.1.0+1; release packaging greps Cargo.
- Refactor: Single source generated into catalog/app or CI equality check.
- Siblings: Language lists in Dart/CLI/i18n files and error codes Rust/Dart are siblings.

## F23 [high] [NEW] Candidate devices look installable before they are buildable

- Locations: `installer/engine/crates/thimsy-engine/src/catalog.rs:355`, `installer/engine/crates/thimsy-engine/src/cli.rs:240`
- Pattern: Install support conflated with buildability
- Scenario: Only RG Cube has source/package/flash data, yet many of 31 candidates show guided/untested install; app next-step checks installability, users proceed to profile/plan failure.
- Refactor: Gate progression on buildable||linux, label candidates as not buildable in catalog event/UI.
- Siblings: Linux profile namespace small/medium vs Android light/medium/heavy adds confusion.

## F24 [medium] [NEW] Catalog validation leaves stringly-typed fields unchecked

- Locations: `installer/engine/crates/thimsy-engine/src/catalog.rs:166`, `installer/engine/crates/thimsy-engine/src/catalog.rs:187`, `installer/engine/crates/thimsy-engine/src/catalog.rs:283`, `installer/engine/crates/thimsy-engine/src/catalog.rs:488`
- Pattern: deny_unknown_fields but no enum/range/cross-field validation
- Scenario: kind/format/method/route/status, wait_seconds, duplicate profile/item/core IDs, guide links, artifact file plainness and flash list overlaps can be nonsense until late failure.
- Refactor: Enums + validate duplicates, ranges, links, overlaps/case-normalized flash lists.
- Siblings: Heavy profile flycast emulator/core ID collision is a concrete instance.

## F25 [low] [NEW] Device guide text duplicated by family

- Locations: `installer/catalog/devices/anbernic-rg405m.yaml:1`, `installer/catalog/devices/anbernic-rg405v.yaml:1`, `installer/catalog/devices/anbernic-rg505.yaml:1`
- Pattern: Missed sharing/template families
- Scenario: Identical guide blocks across ARC, RG405/505, RG406/476/556, RG477/557 and other families; fixes/i18n strings must be repeated.
- Refactor: Guide templates with per-device overrides, expanded at load.
- Siblings: Individual steps repeat up to 9 times; gamemt-e6-max lacks first_boot.

## F26 [medium] [KNOWN] Package/flash integrity remains self-asserted in places

- Locations: `installer/engine/crates/thimsy-engine/src/catalog.rs:37`
- Pattern: Unpinned latest package; job.json trust
- Scenario: Any well-formed package naming official firmware passes; prior review found flash does not rehash image against catalog and BL31-required write can report success for non-booting card.
- Refactor: Pin package/image hash or verify at flash; make BL31 swap part of success.
- Siblings: Known themes rechecked; catalog comment explicitly says nothing pins a build.

## F27 [medium] [NEW] build.rs follows symlinked catalog dirs and silently skips entry errors

- Locations: `installer/engine/crates/thimsy-engine/build.rs:6`
- Pattern: Recursive walk without cycle/error handling
- Scenario: Symlink cycle recurses indefinitely; read_dir flatten skips errors; only .yaml embedded; absolute include_str paths tie crate to repo layout.
- Refactor: Canonical visited set, propagate errors, include .yml or reject it, relative paths.
- Siblings: Catalog::from_dir and i18n source walk repeat symlink-walk shape.

## F28 [medium] [NEW] Shipped engine exposes maintainer dev/host/catalog seams

- Locations: `installer/engine/crates/thimsy-installer/src/main.rs:1`, `installer/engine/crates/thimsy-engine/src/cli.rs:20`
- Pattern: Test/maintainer surface in production binary
- Scenario: dev pack/bundle/download/catalog/i18n commands, hidden --host and arbitrary --catalog ship in installer engine; dev pack checks source hash after writing output.
- Refactor: Feature-gate dev commands, validate before write, document trust boundary.
- Siblings: THIMSY_ENGINE env override in Dart is the app-side sibling.

## F29 [medium] [NEW] Delta patch header controls allocation before verification

- Locations: `installer/engine/crates/thimsy-engine/src/delta.rs:28`
- Pattern: Untrusted hint_target_size -> with_capacity
- Scenario: Corrupt/malicious delta requests huge allocation/OOM before hash checks; hash args optional at API level.
- Refactor: Cap by expected size, stream apply, require hashes in type.
- Siblings: Archive extraction and read_at have unbounded-size siblings.

## F30 [medium] [NEW] i18n table is thread-local while engine is multithreaded

- Locations: `installer/engine/crates/thimsy-engine/src/i18n.rs:15`, `installer/engine/crates/thimsy-engine/src/i18n.rs:33`
- Pattern: Shared state stored per-thread
- Scenario: Progress/hints emitted from worker threads fall back to English; missing language file silently becomes empty table; zh-Hant-HK normalises wrong.
- Refactor: Arc<RwLock<Table>> global, fail on missing file, proper BCP47 normalisation.
- Siblings: Source-string scanner split at first #[cfg(test)] and hand-parses literals/escapes.

## F31 [medium] [KNOWN] Archive extraction lacks size cap and truncates output first

- Locations: `installer/engine/crates/thimsy-engine/src/archive.rs:151`, `installer/engine/crates/thimsy-engine/src/archive.rs:157`
- Pattern: First basename match, File::create before validation
- Scenario: Zip-bomb/oversized entry fills disk, symlink output followed, partial file remains, done may exceed entry size without check.
- Refactor: Cap by expected size, exclusive temp + rename, exact-name preference, verify size.
- Siblings: Known archive theme; MultiVolume truncated-file read returning 0 is a new sibling.

## F32 [low] [NEW] Detect cannot distinguish two same-model devices

- Locations: `installer/engine/crates/thimsy-engine/src/detect.rs:41`, `installer/engine/crates/thimsy-engine/src/detect.rs:50`
- Pattern: Identity by VID:PID/model only, first owner wins
- Scenario: Shared flashing IDs take first catalog label/mode; adb_model exact string first-wins; no serial/bus identity for connect-first matching.
- Refactor: Include serial/bus/port where available, ambiguous state when multiple.
- Siblings: Generic mode table duplicates catalog IDs.

## F33 [low] [NEW] Disk probe checks nearest existing ancestor only

- Locations: `installer/engine/crates/thimsy-engine/src/disk.rs:20`, `installer/engine/crates/thimsy-engine/src/disk.rs:37`
- Pattern: Ancestor/symlink/permission fallback can probe wrong filesystem
- Scenario: Workspace subdir mount or symlinked ancestor on FAT is missed; exists() false on permission falls to parent.
- Refactor: Probe created workspace dir itself and each destination parent; error on permission.
- Siblings: FAT32 max and free-space checks otherwise fail closed.

## F34 [low] [NEW] Events parent-gone is global/irreversible and progress can flood

- Locations: `installer/engine/crates/thimsy-engine/src/events.rs:12`, `installer/engine/crates/thimsy-engine/src/events.rs:190`
- Pattern: Global latch + rate-limit bypasses
- Scenario: Text stderr failure marks parent gone; finished/label-changing progress bypasses 200ms limit every call.
- Refactor: Per-reporter parent state, coalesce finished events.
- Siblings: Mutex poison unwrap in Reporter stage/progress.

## F35 [low] [NEW] Util helpers have TOCTOU and panic edges

- Locations: `installer/engine/crates/thimsy-engine/src/util.rs:65`, `installer/engine/crates/thimsy-engine/src/util.rs:177`, `installer/engine/crates/thimsy-engine/src/util.rs:203`
- Pattern: Metadata-then-read, unbounded read_at, slicing u*_at
- Scenario: Growing file hashes only prefix as whole; read_at allocates caller length; u32_at etc panic on short untrusted headers; write_atomic loses mode/ACL.
- Refactor: Hash to EOF and compare size, cap reads, checked accessors, preserve metadata.
- Siblings: utc_iso slicing breaks year>9999; human_bytes decimal vs Dart binary.

## F36 [medium] [KNOWN] Clean/storage/preseed symlink and identity gaps remain the known risk cluster

- Locations: `installer/engine/crates/thimsy-engine/src/cli.rs:356`
- Pattern: Path identity checked lexically or once
- Scenario: Prior review: clean deletes through symlinked parents, storage root identity weak/no recheck during copy, preseed arbitrary roots/dead profile consumer.
- Refactor: Canonical identity + no-follow traversal + recheck at use.
- Siblings: Marked KNOWN; do not recount as new.

## F37 [medium] [KNOWN] Fastboot/driver/tool trust gaps from prior review

- Locations: `installer/engine/crates/thimsy-engine/src/tools.rs:1`
- Pattern: PATH tool, cwd, stale lock, self-referential hashes
- Scenario: Prior review: fastboot from PATH, unlock cwd ".", driver hash self-reference, stale mkdir lock, sfdisk comma parsing unverified.
- Refactor: Bundle/pin tools, explicit cwd, lock owner/age, structured parsing.
- Siblings: KNOWN cluster.

## F38 [low] [NEW] Catalog from_dir/files handling silently ignores unknown YAML

- Locations: `installer/engine/crates/thimsy-engine/src/catalog.rs:428`, `installer/engine/crates/thimsy-engine/src/catalog.rs:455`
- Pattern: Prefix dispatch with no unknown-file refusal; sort only by order
- Scenario: Misplaced device/profile YAML is ignored, duplicate catalog/systems files last-win, equal profile order is filesystem-sort dependent.
- Refactor: Refuse unknown/duplicate files, sort by (order,id).
- Siblings: build.rs embedding only .yaml is sibling.

## F39 [low] [NEW] Error code selection may pick outer generic code

- Locations: `installer/engine/crates/thimsy-engine/src/error.rs:1`, `installer/app/lib/widgets/common.dart:1`
- Pattern: First EngineError in anyhow chain; duplicated code table
- Scenario: Wrapping with another coded error hides specific code/hint; Dart title table must be hand-synced.
- Refactor: Most-specific/deepest code wins; generate Dart table from Rust.
- Siblings: error_titles_test partially guards parity.

## F40 [medium] [NEW] verify-drafts can SKIP download/no-volume cases as non-failures

- Locations: `installer/tests/verify-drafts.sh:23`, `installer/tests/verify-drafts.sh:33`
- Pattern: Silent skip in release verification
- Scenario: Download failure or no 7z volumes records SKIP and continues; a broken release can look verified if caller ignores SKIP rows.
- Refactor: Exit nonzero on SKIP unless explicitly allowed per tag.
- Siblings: run-all rm -rf jobs; e2e sleeps/polling are flake-prone.

## F41 [low] [NEW] Fake spd_dump/tool doubles encode timing sleeps

- Locations: `installer/tests/fake-tools/spd_dump:142`, `installer/app/test/process_engine_test.dart:32`
- Pattern: Sleep-based synchronization in tests
- Scenario: FAKE_SPD_WAIT/no-prompt sleeps and sleep-30 children make cancellation tests timing-sensitive.
- Refactor: Event files/pipes with deadlines instead of fixed sleeps.
- Siblings: Rust fetch_http/tools tests also sleep.

## F42 [medium] [NEW] apply_pack/gen_systems are second writers of catalog data

- Locations: `installer/tools/apply_pack.py:1`, `installer/tools/gen_systems.py:1`, `installer/catalog/systems.yaml:1`
- Pattern: Generated/hand-edited catalog boundary
- Scenario: Pack URL/file edits and systems generation can drift from catalog validation/i18n extraction if run partially.
- Refactor: Atomic write + catalog check in same tool; --check in CI for both.
- Siblings: systems.yaml freshness is guarded by Rust test; apply_pack less so.

## F43 [low] [NEW] make-thimsy-build deletes work/output trees by constructed paths

- Locations: `installer/tools/make-thimsy-build.sh:76`
- Pattern: rm -rf on OUT-derived paths
- Scenario: OUT pointing at a shared/parent folder deletes thimsy-build and .work there; trap cleanup assumes ownership.
- Refactor: Refuse unsafe OUT, marker-file ownership check before rm -rf.
- Siblings: build_144/run-all/verify-drafts rm -rf siblings.

## F44 [medium] [KNOWN] thimsy-prop accepts any keys vs installer strict schema

- Locations: `libthimsy/tools/thimsy-prop.cpp:354`
- Pattern: Shared/platform schema mixing
- Scenario: Prior review: property tool accepts arbitrary keys while installer preseed/settings schema is strict; guesses about U-Boot format remain TODO-marked.
- Refactor: Shared schema table generated for both, reject unknown keys.
- Siblings: KNOWN; ConfigStore races/settings write failure also known.

## F45 [low] [NEW] libthimsy test utilities use predictable /tmp templates and stand-in gtest

- Locations: `libthimsy/tests/test_util.h:47`, `libthimsy/testing/gtest/gtest.h:1`
- Pattern: Test harness divergence
- Scenario: Predictable temp names and a 725-line gtest stand-in can mask real gtest semantics/order/skip behavior.
- Refactor: mkdtemp in private dir; periodic real-gtest run.
- Siblings: gtest_standin_test covers some semantics.

## F46 [low] [NEW] libthimsy Makefile/CMake are parallel build definitions

- Locations: `libthimsy/Makefile:134`
- Pattern: Missed sharing between build systems
- Scenario: Source/test/flag lists can drift between Make and CMake; clean rm -rf output dirs assumes O is safe.
- Refactor: Generate one from the other or CI matrix comparing target lists; guard O.
- Siblings: nano CMake/source lists have the same pattern.

## F47 [medium] [NEW] Mods repeatedly hand-roll download/cache/install/sudo patterns

- Locations: `mods/10-update-emulators.sh:41`, `mods/37-esde.sh:39`, `mods/40-added-apps.sh:35`, `scripts/modlib.sh:47`
- Pattern: Missed sharing despite modlib.sh
- Scenario: Curl-to-partial, apps.list grep, setup.sh sed, install+setfattr and work-dir cleanup are copied per mod with small variations.
- Refactor: Move fetch/app-list/setup-edit/install helpers into modlib with tests.
- Siblings: 45-* MaliSX2 mods and first-run mods are near-clones.

## F48 [medium] [NEW] Mod scripts edit setup.sh/apps.list by regex/sed

- Locations: `mods/10-update-emulators.sh:57`, `mods/45-replace-dolphin.sh:29`, `mods/46-scummvm-game.sh:29`
- Pattern: Regex editing of structured lists
- Scenario: Filenames/packages with regex or delimiter characters, duplicate lines or changed setup format silently miss or over-match.
- Refactor: Parser helpers in modlib/apps_list.py used by all mods.
- Siblings: scripts/apps_list.py exists but shell mods bypass it.

## F49 [low] [NEW] Console-picture custom metadata are 21 identical files; sources has extra systems

- Locations: `mods/console-pictures/metadata-custom/advision.xml:1`, `mods/console-pictures/sources.json:1`, `mods/console-pictures/theme-colours.json:1`
- Pattern: Template duplicated per system; registry mismatch
- Scenario: metadata-custom files are byte-identical label templates; sources.json includes cavestory/moonlight/quake with no metadata-global file, theme colours only moonlight/quake.
- Refactor: Generate custom files from one template; validate sources/theme/metadata sets equal or explicitly exempt.
- Siblings: metadata-global per-system variables are the real data.

## F50 [low] [NEW] Emulator/hotkey/profile registries do not line up

- Locations: `mods/emulators/flycast.json:84`, `mods/hotkeys/flycast.json:1`, `installer/catalog/profiles/heavy.yaml:1`
- Pattern: Second hand-maintained emulator lists
- Scenario: Hotkeys exist for armsx2/azahar/dolphin/drastic/hakux/vita3k/watermelonds with no mods/emulators entry; several emulator JSONs have no hotkey file; heavy flycast ID collides emulator/core.
- Refactor: One registry generating emulator/hotkey/profile references or CI cross-check with exemptions.
- Siblings: Linux hotkeys are a third partial list.

## F51 [low] [NEW] Dolphin Wii games table references profiles by display name

- Locations: `mods/dolphin-wii/games.json:1`, `tools/dolphin-wii/wii_layouts.py:1`
- Pattern: Name-as-key across generated data
- Scenario: 33 games reference profile display names/default; renaming a profile in games.json profiles or generator breaks lookup silently.
- Refactor: Stable profile IDs, validate every game ref and ini file exists.
- Siblings: Profile ini files themselves are consistent in count.

## F52 [medium] [NEW] Build scripts assume cache files are valid if present

- Locations: `scripts/fetch.sh:28`, `mods/48-panvk.sh:48`, `scripts/colorful_theme.sh:62`
- Pattern: Existence-as-validity cache
- Scenario: Interrupted/corrupt cached download is reused because [[ -f ]] skips fetch; partial rename helps only the downloading run.
- Refactor: Hash/size verify cached artifacts or fetch to content-addressed cache.
- Siblings: Many mods/scripts share curl partial pattern.

## F53 [medium] [NEW] Image patch scripts are large binary-format editors with subprocess parsers

- Locations: `scripts/patch_dtbo.py:894`, `scripts/sprd_drm.py:1`, `scripts/check_image_files.py:29`
- Pattern: Hand-rolled parsers for ext4/DTBO/vendor binaries
- Scenario: debugfs/tool output parsing and byte patching can silently misapply on new vendor images unless hash-gated everywhere.
- Refactor: Hash-gate inputs, structured parsers, golden-image tests per patch.
- Siblings: pactool/lptool/avb/ext4/erofs are siblings.

## F54 [low] [NEW] Checker scripts can pass on missing tool output

- Locations: `scripts/check_charger_binary.py:35`, `scripts/check_charger_rc.py:109`, `scripts/check_buttonmap_assets.py:64`
- Pattern: debugfs output scraping
- Scenario: Empty/failed debugfs output risks being read as absence/presence depending on checker logic.
- Refactor: Check return codes and require sentinel lines.
- Siblings: check_image_files Popen handling similar.

## F55 [low] [NEW] AOSP setup/build scripts are host-mutating and version-pinned by prose

- Locations: `scripts/aosp/setup_host.sh:1`, `scripts/aosp/system.sh:86`, `scripts/build_144.sh:65`
- Pattern: Privileged host setup, rm -rf output
- Scenario: setup_host runs as root for Ubuntu 22.04; build_144 rm -rf OUT; system.sh git/base checks are good but host drift is manual.
- Refactor: Containerize or verify host fingerprint; guard OUT path.
- Siblings: compose/devcontainer are the intended isolation.

## F56 [medium] [NEW] mame_portnames evals upstream-derived expressions

- Locations: `tools/arcade-inputs/mame_portnames.py:138`
- Pattern: eval with empty builtins on parsed source
- Scenario: Empty builtins still allows literal/operator tricks and huge ints; bare except hides parse failures as missing names.
- Refactor: ast.literal_eval-style integer expression parser with bounds.
- Siblings: Other arcade parsers regex-parse C/C++ source.

## F57 [low] [NEW] Arcade survey scripts are untested one-offs in production tree

- Locations: `tools/arcade-inputs/survey/count6.py:1`, `tools/arcade-inputs/survey/listxml_stats.py:1`
- Pattern: Survey code without tests/contracts
- Scenario: Zip/XML survey scripts assume member names/schemas; failures look like zero coverage.
- Refactor: Mark survey-only, add fixture smoke tests or move out of shipped tools.
- Siblings: merge.py 1013 lines is the real generator needing contract tests.

## F58 [low] [NEW] wrap_test deletes temp dir through system(rm -rf)

- Locations: `tools/arcade-core-wrap/test/wrap_test.cpp:425`
- Pattern: Shell deletion in C++ test
- Scenario: Path quoting is manual; TMPDIR with quote/space breaks or deletes wrong path.
- Refactor: std::filesystem::remove_all.
- Siblings: Other tests use /tmp templates.

## F59 [medium] [NEW] nano-tree registries: .d fragments vs monoliths are not obviously one source

- Locations: `tools/nano-tree/prefs.json:1`, `tools/nano-tree/control-keys.json:1`, `tools/nano-tree/include-census.json:1`
- Pattern: Registry duplication / generated freshness
- Scenario: prefs.json 474 rows vs prefs.d 60 rows and control-keys 108 vs 19: fragments are overlays, not union, so editors can update wrong layer; include-census is 11196-line generated snapshot.
- Refactor: Document overlay semantics in file headers, CI freshness/regeneration check, row-key duplicate check.
- Siblings: path-roots/ratchets/split_decisions are sibling registries.

## F60 [low] [NEW] nano-tree ratchet parsers are regex inventories

- Locations: `tools/nano-tree/nanotree/ratchets.py:160`, `tools/nano-tree/nanotree/prefs.py:1`, `tools/nano-tree/nanotree/controlkeys.py:1`
- Pattern: Regex source analysis as gate
- Scenario: Comments/strings/macros can evade or falsely trigger spawner/pref/control-key ratchets.
- Refactor: Compiler AST where feasible; adversarial parser tests.
- Siblings: Tests already include some evasion cases.

## F61 [low] [NEW] YabaSanshiro patch scripts are huge sed-style tree edits

- Locations: `tools/yabasanshiro2/patches/0010-custom-shader.sh:1`, `tools/yabasanshiro2/patches/0005-thimsy-hotkeys.sh:1`
- Pattern: Patch-as-shell-script
- Scenario: 2335-line custom-shader patch and hotkey table edits can partially apply on upstream drift; pad-name/default tables duplicated (known).
- Refactor: Fail on unmatched anchors, post-patch grep assertions, shared hotkey table.
- Siblings: Known Yaba table duplication; anchor checking is new emphasis.

## F62 [low] [NEW] Android helper apps/tools lack manifest/build parity checks

- Locations: `tools/android-games/AndroidManifest.xml:5`, `tools/gpu-lock-test/AndroidManifest.xml:6`, `tools/panvk-driver/AndroidManifest.xml:6`
- Pattern: Hand-built APK helpers
- Scenario: Manifests/Java helpers are built by shell scripts with separate signing/target assumptions.
- Refactor: Shared build helper and manifest lint in CI.
- Siblings: build_android_games/gpu_lock/panvk scripts repeat work-dir pattern.

## F63 [low] [NEW] Art generators embed SVG/XML by string formatting

- Locations: `tools/controller-art/arcade_panels.py:98`, `tools/controller-art/wii_drawings.py:86`, `tools/branding/make_vector_icon.py:98`
- Pattern: Unescaped template generation
- Scenario: Names/labels with XML characters can produce invalid SVG/vector drawable; no XML validation step.
- Refactor: xml escaping + parse generated output in generator.
- Siblings: make_icons/bootanimation/pack-in-art siblings.

## F64 [medium] [KNOWN] Known: credential/integrity/GPT/exFAT/atomic-write duplication

- Locations: `installer/engine/crates/thimsy-engine/src/util.rs:283`
- Pattern: Duplicated helpers
- Scenario: Recorded in prior adversarial review; rechecked as still applicable at file level.
- Refactor: Apply prior review refactor; do not recount as new.
- Siblings: See prior review for siblings.

## F65 [medium] [KNOWN] Known: settings keys/build-prop parsing duplication

- Locations: `libthimsy/src/config.cpp:1`
- Pattern: Duplicated schema/parsing
- Scenario: Recorded in prior adversarial review; rechecked as still applicable at file level.
- Refactor: Apply prior review refactor; do not recount as new.
- Siblings: See prior review for siblings.

## F66 [medium] [KNOWN] Known: CI image/firmware and daemon paths outside gate

- Locations: `.github/workflows/host-tests.yml:19`
- Pattern: CI coverage gap
- Scenario: Recorded in prior adversarial review; rechecked as still applicable at file level.
- Refactor: Apply prior review refactor; do not recount as new.
- Siblings: See prior review for siblings.

## F67 [medium] [KNOWN] Known: silent-success seam no-ops

- Locations: `libthimsy/src/kms.cpp:1`
- Pattern: Seam returns success without doing work
- Scenario: Recorded in prior adversarial review; rechecked as still applicable at file level.
- Refactor: Apply prior review refactor; do not recount as new.
- Siblings: See prior review for siblings.

## F68 [medium] [KNOWN] Known: emulator definition duplication

- Locations: `mods/emulators/retroarch.json:1`
- Pattern: Second hand-maintained list
- Scenario: Recorded in prior adversarial review; rechecked as still applicable at file level.
- Refactor: Apply prior review refactor; do not recount as new.
- Siblings: See prior review for siblings.



---

# Batch G-tests-findings.md

# Batch G-tests — adversarial review findings

Head `373eaef6` (worktree wt, verified rev-parse). 675 files reviewed individually (ledger: G-tests-ledger.tsv): 451 nano/test + 224 tests/; 211 .cpp, 148 .py, 59 .json, 41 .h, 30 .java, 24 .jsonl scenarios, rest fixtures/data. Totals in batch: 2,828 C++ TEST, 1,878 Python test methods, 19,142 EXPECT/ASSERT, 4,307 assertIn/assertNotIn. Checks run: per-file metrics/skip/sleep/assert scans, duplicate TEST/py-method scan (none), JSON/XML validity (only intentional watermelonds/broken), bash -n on shell files (ok), exact-duplicate hashing (8 groups/39 files), golden scene-vs-hash reconciliation, fixture reference scan. No fixes/commits. Dedupe vs linux-next-adversarial-review-2026-12-22.md (head 483ed0dd): KNOWN = same defect class already reported (new evidence/specifics noted); NEW = not in that report.

Findings: 30 (HIGH 5, LOW 3, LOW-MEDIUM 6, MEDIUM 12, MEDIUM-HIGH 4; NEW 24, KNOWN 6).

## G01 [HIGH] [NEW] Button-map golden test is currently unpassable: 4 scenes have no goldens

- **Location:** nano/test/buttonmap/goldens.sha256 (172 lines) vs scenes/ (30 scenes); buttonmap_golden_test.sh:68-84
- **Pattern:** 30 scenes x 7 sizes minus 2 theme scenes x2 = 200 frames expected; goldens hold 172. wii_classic/wii_nunchuk/wii_sideways/wii_skyward (28 frames) have no line, so want='' and every frame FAILs. TODO.md:159 acknowledges not re-blessed (needs Soong nano-buttonmap); dolphin_notmapped also changed unblessed.
- **Scenario:** Anyone running the Soong sh_test_host gets 28 failures unrelated to their change, so the suite is ignored/red-by-default and real rendering regressions hide in it. No host/CI job in this batch runs it, which is how it stayed broken.
- **Refactor:** Bless after eyeballing frames; add a cheap host check (scene set x sizes == golden keys) to tests/unit so drift fails in quick mode without the tool.
- **Siblings:** bootlogo goldens (complete: 4/4); shaderc corpus expected.tsv (G21); monitor_policy cases.tsv
- **Files touched in batch:** 34 (nano/test/buttonmap/NanoButtonMapLayout_test.cpp, nano/test/buttonmap/buttonmap_golden_test.sh, nano/test/buttonmap/goldens.sha256, nano/test/buttonmap/rgba2png.py, nano/test/buttonmap/scenes/arcade.json, nano/test/buttonmap/scenes/arcade2.json, nano/test/buttonmap/scenes/arcade3_compound.json, nano/test/buttonmap/scenes/arcade4.json …)

## G02 [HIGH] [KNOWN] Host Makefile: skipped programs and zero-program runs exit 0

- **Location:** nano/test/host/Makefile:107 (UNIT_SELECTED filter), :221-237 (SKIP echoes), :198-217 (UNIT_RUN), :256 (syntax-core exit 0)
- **Pattern:** PROGRAMS=<typo> filters to empty: check-unit runs 0 programs, prints '0 tests, 0 failed', exits 0. Header-missing and NANO_DATA-missing programs are echoed SKIP and excluded from totals; per-test GTEST_SKIP is counted (skipped) but never gated. Prior report: 'SKIP exits 0' - this is the mechanism plus the empty-selection hole.
- **Scenario:** CI image loses a -dev package or a program is renamed in unit-closure.txt: suite stays green with silently less coverage; a typo'd PROGRAMS= in a manual/CI invocation is a false green.
- **Refactor:** Fail on empty selection; fail SKIP under GITHUB_ACTIONS / THIMSY_REQUIRE_ALL=1 (scenarios mode already does this pattern in tests/run.sh:137-158); assert expected program/test counts.
- **Siblings:** check-headless-0 drm_host_test skip :502; tests/run.sh cxx skipped suites (G15); util.py quick/slow skips (G16)
- **Files touched in batch:** 2 (nano/test/host/DEPS.md, nano/test/host/Makefile)

## G03 [HIGH] [NEW] Python suite is largely source-text pinning: 4,307 assertIn/assertNotIn, extracted by first-occurrence brace heuristics

- **Location:** tests/unit/test_nano_units.py (598 assertIn, 140 tests); test_wifi_password.py:34-37 body(); test_dockghost52.py:29-32 method(); 30 files >70% assertIn/assertRegex
- **Pattern:** body()/method() take text.index(signature) to first '\n}\n'/'\n    }\n': a prototype, comment, call site or string containing the signature extracts the wrong span; assertIn passes if the pinned line is in a comment, dead branch, or #if 0. Conversely any reformat/rename breaks dozens of pins without behaviour change. 1,878 py tests but only 2,544 assertEqual.
- **Scenario:** A wiring change that keeps the pinned string but breaks the call (early return above it, wrong overload) passes; the suite's green says 'text present', not 'behaviour holds', for dual_screen/romseed/dual_focus (>90% pins).
- **Refactor:** One shared pin helper in tests/util.py (strip comments/strings, brace-match, require unique definition); ratchet assertIn ratio down as host-compiled tests replace pins; keep pins only for AOSP-only wiring.
- **Siblings:** shipped()/added()/section() reimplementations (G12); TODO.md-mention pins (test_romseed.py:331, test_wifi_password.py:232)
- **Files touched in batch:** 30 (tests/unit/test_armsx2_sd_settings.py, tests/unit/test_docker_setup.py, tests/unit/test_dockghost52.py, tests/unit/test_dockwake53.py, tests/unit/test_dual_focus.py, tests/unit/test_dual_screen.py, tests/unit/test_dual_switch.py, tests/unit/test_dualcrash.py …)

## G04 [HIGH] [NEW] Unchecked slurp/readFile: missing fixture reads as empty file

- **Location:** nano/test/unit/NanoButtonMapReaders_test.cpp:38-43 (17 files define slurp); nano/test/host/compat/compat_test_util.h:96-105 readFile; headless_test_util.h:66-74
- **Pattern:** slurp() never checks ifstream state: missing/unreadable fixture, wrong NANO_TEST_FIXTURES, or a renamed fixture tree returns '' - identical to a legitimately empty fixture. Only NanoDeviceKeys_test.cpp:22-26 asserts. Same shape in both readFile helpers.
- **Scenario:** Fixture path breaks in Soong/host layout: parser tests assert empty rows/no bindings and pass; the failure mode the fixture existed to catch becomes invisible.
- **Refactor:** Checked slurp in nano_test_util.h (ASSERT/throw with path), delete local copies (G11); readFile returns optional or asserts in test helpers.
- **Siblings:** writeFile/put unchecked in several files; fixtureDir() fallback 'test/fixtures' nano_test_util.h:20-27
- **Files touched in batch:** 18 (nano/test/buttonmap/NanoButtonMapLayout_test.cpp, nano/test/host/compat/compat_test_util.h, nano/test/host/headless/tests/headless_test_util.h, nano/test/unit/NanoArcadeRemap_test.cpp, nano/test/unit/NanoButtonLabels_test.cpp, nano/test/unit/NanoButtonMapNano_test.cpp, nano/test/unit/NanoButtonMapReaders_test.cpp, nano/test/unit/NanoButtonMap_test.cpp …)

## G05 [HIGH] [NEW] TempDir failure yields empty path, then '/name' at filesystem root; fuzz scratch falls back to shared /tmp

- **Location:** nano/test/unit/nano_test_util.h:29-34 makeTempDir; nano_test_fs.h:14-25 TempDir; nano/test/fuzz/fuzz_util.h:16-20
- **Pattern:** mkdtemp failure (TMPDIR unwritable/full) returns ''; most of ~33 TempDir users never ASSERT path non-empty (only ~10 do), and operator/ then builds '/file' - writes at root (fail as user, succeed/pollute as root in container) or vacuous passes. fuzz scratchDir falls back to '/tmp' itself with fixed names in.zip/bios.bin/theme.xml: parallel fuzzers/users collide and a pre-planted symlink is followed by writeFile O_TRUNC.
- **Scenario:** CI runs as root with a bad TMPDIR: tests write outside the sandbox and can pass against leftover state; two archive fuzzers share /tmp/out and delete each other's extraction.
- **Refactor:** TempDir constructor asserts/aborts on failure; fuzz scratch abort if mkdtemp fails, O_EXCL per-input names.
- **Siblings:** compat ScratchDir compat_test_util.h:57-72 and headless TmpDir headless_test_util.h:52-64: same empty-path shape (StoreTest asserts, headless users mostly don't)
- **Files touched in batch:** 5 (nano/test/fuzz/fuzz_util.h, nano/test/host/compat/compat_test_util.h, nano/test/host/headless/tests/headless_test_util.h, nano/test/unit/nano_test_fs.h, nano/test/unit/nano_test_util.h)

## G06 [MEDIUM-HIGH] [NEW] Unbounded waits: several tests hang forever instead of failing

- **Location:** nano/test/e2e/NanoFileJob_e2e_test.cpp:798 while(!seen) usleep; nano/test/unit/NanoMonitorHolder_test.cpp:106,110; mini_server.h:92-105 + route_server.h:82-95 destructor join
- **Pattern:** No deadline on condition waits; HTTP server destructors join connection threads whose sendAll blocks indefinitely if client stops reading (no shutdown of conn fds, stop_ only checked between blocks). One regression = whole binary/CI job hangs to the 120-min timeout with no test name (shim prints name only after body, G09).
- **Scenario:** Deadlock in FileJob cancel or MonitorHolder apply turns a 1-line failure into a burned CI slot and no attribution.
- **Refactor:** Shared eventually(cond, deadline) with failure (compat_test_util.h:109-117 already has one - reuse); shutdown conn sockets in server destructors.
- **Siblings:** MtpEp0_test.cpp fixed sleeps 100-1500ms x11 (bounded but slow/flaky); fake_audio_test.cpp:47-52 local eventually copy
- **Files touched in batch:** 5 (nano/test/e2e/NanoFileJob_e2e_test.cpp, nano/test/host/fixtures/http/mini_server.h, nano/test/unit/NanoMonitorHolder_test.cpp, nano/test/unit/media_apps/route_server.h, tests/fixtures/mtp_ep0/MtpEp0_test.cpp)

## G07 [MEDIUM-HIGH] [NEW] Scenario runner: validator holes, instantaneous negatives, unscaled press hold, dead-process timeout

- **Location:** tests/e2e/nano_scenario.py:225-427 _validate, :831-845 wait_for, :1034-1038 press; scenarios/navigate.jsonl:20
- **Pattern:** Validation gaps: bool passes as int (within_ms/hold_ms), prop-cond operand types unchecked (contains:5 -> TypeError not ScenarioError), expect_file with no/multiple ops, expect_launch {} matches any Core launch, child_exit/display/shell-rule fields unchecked, duplicate JSON keys silently last-wins, duplicate device nodes. expect_no_* check instantly (documented 'wait first') with no lint; navigate.jsonl claims 'nothing launches' but only asserts no 'am start' shell - a fake-launcher launch would pass. press hold_ms ignores time_scale (wait/feed scale). wait_for keeps polling to full deadline after process death.
- **Scenario:** A scenario typo silently weakens the assertion it was written for; slow CI (time_scale>1) shortens effective key holds and flakes; crashed Nano costs 10s+ per step before failing.
- **Refactor:** Tighten validator (types, exactly-one-op, non-empty launch, dup keys via object_pairs_hook); require wait/expect before negatives or add settle_ms; scale press; fail wait_for fast on exit.
- **Siblings:** pending.json esde_theme_download first-guess presses (G22); README scenario table missing overlay_launch_switch/overlay_power_hold (second list drift)
- **Files touched in batch:** 26 (nano/test/host/scenarios/README.md, nano/test/host/scenarios/boot_home.jsonl, nano/test/host/scenarios/esde_store_cube_card.jsonl, nano/test/host/scenarios/esde_theme_download.jsonl, nano/test/host/scenarios/first_boot_setup.jsonl, nano/test/host/scenarios/global_shaders.jsonl, nano/test/host/scenarios/global_shaders_linux.jsonl, nano/test/host/scenarios/hud_over_game.jsonl …)

## G08 [MEDIUM-HIGH] [NEW] Three HTTP test servers with divergent semantics; range/status/symlink holes mask client bugs

- **Location:** nano/test/host/fixtures/http/http_fixture.py:66-76 parse_range, :174-190 _file, :141-142 /status; mini_server.h:215-228 /range; route_server.h (third skeleton)
- **Pattern:** Range: py clamps b>=size and allows open-ended, C++ requires b<size and closed form else 200 full body; neither returns 416 for unsatisfiable or suffix ranges - a resume client that mishandles 416 is never tested and 200-vs-206 divergence means host fake and Linux curl paths are tested against different oracles. /status/9999 or /status/0 raises in send_response (dropped conn, looks like network error). _file follows symlinks out of root, no URL-decoding (%20 file unreachable, query ignored). mini_server/route_server duplicate accept/send/serve skeleton (~90 lines each) plus py routes reimplemented.
- **Scenario:** Http seam range-resume or status handling regresses on one platform while its fixture still passes; fixture root symlink serves host files to the jail (network shared).
- **Refactor:** One route table/spec shared by py+C++ (generated or contract test asserting same answers); 416/suffix support; status clamp 100-599; realpath containment in _file.
- **Siblings:** test_http_fixture.py skips TLS without openssl :136 (G10)
- **Files touched in batch:** 4 (nano/test/host/fixtures/http/http_fixture.py, nano/test/host/fixtures/http/mini_server.h, nano/test/host/fixtures/http/test_http_fixture.py, nano/test/unit/media_apps/route_server.h)

## G09 [MEDIUM] [KNOWN] Fallback gtest shim diverges from libthimsy stand-in and real gtest

- **Location:** tests/fixtures/nano_gtest/gtest/gtest.h:77-80,116,148-158; tests/unit/test_nano_units.py:37-38 (prefers libthimsy/testing)
- **Pattern:** Prior report: 'two gtest stand-ins vs real CI gtest'. Specifics: GTEST_SKIP counts as passed with no skip count in summary; main() has no exception catch (one throw aborts binary, remaining tests unrun, name printed only after body); no EXPECT_FLOAT_EQ/ADD_FAILURE/EXPECT_STRNE (87+ uses in tree compile only under other harnesses); traces() not thread_local; duplicate TEST names silently double-register. On linux-next libthimsy/testing (725 lines, catches, counts skips) shadows it, so the shim is dead-but-divergent fallback for nano-144 checkouts.
- **Scenario:** Same test file passes/fails/skips differently by checkout; a throwing test on the fallback path loses the whole program's results.
- **Refactor:** Delete shim and require libthimsy/testing, or generate it from it; add skip count + catch + name-before-body.
- **Siblings:** stubgen/glstub generic zero-return stubs (known stub budget)
- **Files touched in batch:** 1 (tests/fixtures/nano_gtest/gtest/gtest.h)

## G10 [MEDIUM] [KNOWN] Skip-on-fixture-failure masks product bugs; environment skips are the norm

- **Location:** nano/test/unit/media_apps/media_apps_ffmpeg_test.cpp:425,478,528... (11x writeTone/writeVideo fail -> GTEST_SKIP); imagedecoder_isobmff_test.cpp:684-1030 (20x); NanoButtonMap_test.cpp:894-1115; i18n_check.py:494-601
- **Pattern:** Prior report: silent skips green. Worse subclass: media_apps skips when its own tone/video fixture generation fails - an encoder regression becomes a skip, not a failure. Image decoder skips per-format when library/encoder absent, so AVIF/HEIF/JPEG/WebP coverage depends on host packages. ButtonMap/QuickEmuMenu skip without THIMSY_DIR/ANDROID_BUILD_TOP; i18n skips 6 tests without sources.
- **Scenario:** A host/CI image change quietly removes whole format/feature areas; fixture-generation breakage is indistinguishable from missing optional deps.
- **Refactor:** Skip only on preflight capability probe, fail on fixture generation after probe passes; CI asserts skip count == expected list.
- **Siblings:** Esde ziparchive tests (DEPS.md:23), shader corpus (G21), fake_boot_test.cpp:182,195 host-state skip
- **Files touched in batch:** 6 (nano/test/host/compat/imagedecoder_isobmff_test.cpp, nano/test/host/compat/imagedecoder_test.cpp, nano/test/host/headless/tests/fake_boot_test.cpp, nano/test/i18n_check.py, nano/test/unit/NanoButtonMap_test.cpp, nano/test/unit/media_apps/media_apps_ffmpeg_test.cpp)

## G11 [MEDIUM] [NEW] C++ test helpers duplicated per file instead of shared: slurp x17, writeFile/put/mkdirs/realDir/removeTree/eventually/TempDir x3

- **Location:** nano/test/unit/NanoArcadeRemap_test.cpp:29 slurp (17 files); e2e realDir in NanoBiosWorker_e2e_test.cpp:33/NanoFileJob_e2e_test.cpp:46/NanoAppFiles_test.cpp:22...; removeTree in compat/headless/archive_fuzzer
- **Pattern:** nano_test_util.h/nano_test_fs.h exist but hold only fixtureDir+TempDir (66 lines); every file re-rolls file IO with divergent error handling (G04), removeTree copies differ on read-only dirs (nftw remove vs recursive unlink, both ignore failures - chmod 0555 fixtures leak), eventually copied in fake_audio vs compat util.
- **Scenario:** Fixing unchecked-slurp or read-only cleanup means editing 17+ files; copies drift (one asserts, rest don't) so behaviour depends on which test you read.
- **Refactor:** Grow nano_test_fs.h into the one helper header (checked slurp/spit/put/mkdirs/realDir/removeTree/eventually), delete locals, ratchet new local definitions.
- **Siblings:** Python/Java equivalents G12; HTTP servers G08
- **Files touched in batch:** 35 (nano/test/archive/NanoArchive_test.cpp, nano/test/buttonmap/NanoButtonMapLayout_test.cpp, nano/test/e2e/NanoBiosWorker_e2e_test.cpp, nano/test/e2e/NanoFileJob_e2e_test.cpp, nano/test/host/compat/compat_test_util.h, nano/test/host/headless/tests/headless_test_util.h, nano/test/unit/NanoAppFiles_test.cpp, nano/test/unit/NanoArcadeRemap_test.cpp …)

## G12 [MEDIUM] [NEW] Python/Java harness duplication: shipped/body/method/added per file; Java expect-main copied 19x

- **Location:** tests/unit/test_dolphin_wii.py:59 shipped, test_ds_layouts.py:273, test_flycast_app_launch.py:26, test_hotkeys_first_game.py:60, test_trigger_pins.py:52...; nano/test/java/*Check.java sFailures pattern x10 + tests/fixtures checks
- **Pattern:** Each py file re-derives patch/nano/AOSP source resolution with slightly different fallback+skip behaviour (some skip, some fail, some read stale tree); method/body extractors x9. Java checks each copy sFailures/expect/main/System.exit (~15 lines x19) with divergent messages ('all passed' vs 'PASS n cases') that py drivers then string-match.
- **Scenario:** A source-resolution fix (e.g. stale AOSP tree) lands in one file and the other six keep testing stale code; Java driver breaks when a check's success string changes.
- **Refactor:** Move shipped/added/body/method into tests/util.py (screen_arrangement.shipped_text is the de-facto lib - promote it); one Java Check base/helper source compiled with each check.
- **Siblings:** util.py already centralises run/need/java_tools - the pattern exists, missed here
- **Files touched in batch:** 45 (nano/test/java/GammaosDockGhostCheck.java, nano/test/java/GammaosEarlyUnmutesCheck.java, nano/test/java/GammaosMonitorAudioCheck.java, nano/test/java/GammaosNanoScreenPinCheck.java, nano/test/java/GammaosPlugWakeCheck.java, nano/test/java/GammaosScreenArrangementCheck.java, nano/test/java/MtpHostKeepCheck.java, nano/test/java/NanoAppSuspendPolicyAudioCheck.java …)

## G13 [LOW-MEDIUM] [NEW] Exact-duplicate fixture trees and generated-oracle fixtures

- **Location:** nano/test/fixtures/buttonmap/retroarch/*/Xbox~20Wireless~20Controller~202020.cfg x6 identical; retrogame_joypad.cfg x6; retroarch.cfg x5; ppsspp.ini x3; esde capabilities.xml x3; monitor_policy/cases.tsv 3396 lines
- **Pattern:** 8 exact-duplicate groups / 39 files: per-scenario trees copy whole configs, so updating the 'shipped' pad config means editing 6 copies or they silently diverge into different baselines. monitor_policy cases are generated from nano-144 Java (gen_cases.py) - oracle is the old implementation, so a shared bug in both is blessed; 326KB TSV reviewed by nobody.
- **Scenario:** Fixture drift makes reader tests pass against configs no device ships; generated cases lock in legacy behaviour including bugs.
- **Refactor:** Fixture builder/composition (base tree + per-case overrides) in the test; mark generated files with regen check in CI.
- **Siblings:** .keep empty markers x8 (intentional, git needs them); comic/archive binaries (G19)
- **Files touched in batch:** 48 (nano/test/fixtures/buttonmap/ppsspp/mixed/data/media/0/PSP/SYSTEM/controls.ini, nano/test/fixtures/buttonmap/ppsspp/mixed/data/media/0/PSP/SYSTEM/ppsspp.ini, nano/test/fixtures/buttonmap/ppsspp/nosection/data/media/0/PSP/SYSTEM/controls.ini, nano/test/fixtures/buttonmap/ppsspp/nosection/data/media/0/PSP/SYSTEM/ppsspp.ini, nano/test/fixtures/buttonmap/ppsspp/shipped/data/media/0/PSP/SYSTEM/controls.ini, nano/test/fixtures/buttonmap/ppsspp/shipped/data/media/0/PSP/SYSTEM/ppsspp.ini, nano/test/fixtures/buttonmap/retroarch/history/content_history.lpl, nano/test/fixtures/buttonmap/retroarch/malformed/data/media/0/Android/data/com.retroarch.aarch64/files/retroarch.cfg …)

## G14 [MEDIUM] [NEW] Golden scripts: orphan goldens unchecked, --keep arg crash, PATH tool fallback, bless without diff

- **Location:** nano/test/buttonmap/buttonmap_golden_test.sh:17-24,39,68-85; bootlogo_golden_test.sh:17-24,40,58-74
- **Pattern:** Only scenes->goldens direction checked: deleting a scene leaves orphan golden lines forever (coverage shrinks silently). --keep without arg: $2 unbound under set -u, cryptic crash. Tool lookup falls back to PATH nano-buttonmap/nano-bootlogo (wrong/stale binary blesses goldens). --bless overwrites with no diff/confirmation; bootlogo want= strips space/newline but not CR (CRLF checkout false-fails). Duplicated script skeleton x2.
- **Scenario:** Blessing with a stale PATH tool commits wrong goldens that then 'pass'; deleted scene coverage loss invisible.
- **Refactor:** Shared golden.sh library; check both directions + duplicate keys; require explicit tool path for --bless; usage error on missing arg.
- **Siblings:** G01 missing goldens is the live instance
- **Files touched in batch:** 7 (nano/test/bootlogo/base_1280x720.sha256, nano/test/bootlogo/base_640x480.sha256, nano/test/bootlogo/bootlogo_golden_test.sh, nano/test/bootlogo/status_1280x720.sha256, nano/test/bootlogo/status_640x480.sha256, nano/test/buttonmap/buttonmap_golden_test.sh, nano/test/buttonmap/goldens.sha256)

## G15 [MEDIUM] [KNOWN] tests/run.sh cxx: skipped suites still 'every suite passed'; lock and copy-list fragility

- **Location:** tests/run.sh:90-108 (flock/copy), :199-254 (suites)
- **Pattern:** Prior report: CI/coverage gaps. Specifics: btagent-program skipped without dbus, plane check-shell skips without headers, reduced check-unit-0 set - all still exit 0 with 'every suite passed' (reduced noted, skips not summarised). No flock -> no lock, concurrent runs share build trees. Cache key is cksum of path (32-bit, collisions share trees). /mnt copy tar list is hand-maintained second list - new test dir not in list silently absent in WSL runs. -j1 serial (known).
- **Scenario:** Developer/CI green while dbus/plane/unit-full never ran; WSL copy missing a new suite passes by absence.
- **Refactor:** End-of-run skipped/reduced summary + fail-on-skip in CI; derive copy list from git ls-files; stronger key (sha256).
- **Siblings:** Makefile skips G02
- **Files touched in batch:** 1 (tests/run.sh)

## G16 [MEDIUM] [NEW] tests/util.py: mode selection via skip, env leakage, manifest/rmtree edges

- **Location:** tests/util.py:36-52 TestCase.setUp, :80-90 rmtree, :141-190 run, :248-258 have_userns
- **Pattern:** quick/slow selection is implemented as skipTest in setUp: a 'slow' run reports hundreds of skips and a mis-tagged test silently never runs in either mode's count anyone checks. run() inherits full os.environ (host env leaks into tests; only modrun cleans a hand list). rmtree onerror chmods parent dirs (mutates outside tmp if symlink parent). manifest() os.walk follows symlinked dirs by default? (followlinks False but records link + walks? dirnames includes link, walk won't descend) - mode recorded for dirs but not symlink target mode. have_userns has no timeout.
- **Scenario:** Env-dependent flakes (THIMSY_*/AOSP set in shell) pass locally, fail CI or vice versa; slow tests rot unnoticed.
- **Refactor:** Select by loader filter not skip; run(env_clean=) default scrub THIMSY_*; timeout on probes.
- **Siblings:** modrun CLEAN_ENV hand list G18
- **Files touched in batch:** 2 (tests/unit/test_util_run.py, tests/util.py)

## G17 [MEDIUM-HIGH] [NEW] setup_sandbox binds host /etc,/dev,/usr writable into chroot; timeout orphans; fake pm always succeeds

- **Location:** tests/fixtures/setup_sandbox.py:82-95 binds, :128-145 run, :28-52 FAKES
- **Pattern:** mount --rbind /etc /dev /usr with no ro remount: setup.sh under test runs as userns-root mapped to caller and can modify caller-owned host files under /etc (and /dev nodes) - sandbox is not a sandbox for writes. subprocess.run timeout kills unshare but no --kill-child: chroot child keeps running/mounts. Fake pm: unknown subcommands exit 0, install-create always session 42; getprop/setprop key mangling tr . _ collides (a.b_c vs a_b.c).
- **Scenario:** A buggy/malicious setup step damages host config during tests; fake-pm success masks setup calling pm wrongly.
- **Refactor:** Bind ro (remount bind,ro like nano_jail.py:281), --kill-child, fake pm exit 2 on unknown, collision-free prop files.
- **Siblings:** nano_jail.py does ro remounts - pattern exists, missed here; modrun shims G18
- **Files touched in batch:** 4 (tests/e2e/test_cache_mods.py, tests/e2e/test_offline_mods.py, tests/e2e/test_setup_sandbox.py, tests/fixtures/setup_sandbox.py)

## G18 [MEDIUM] [NEW] modrun/shims: always-success sudo/setfattr/sleep, env hand-list, unshimmed host tools

- **Location:** tests/e2e/modrun.py:9-38; tests/shims/sudo,setfattr,sleep,aapt,avbtool
- **Pattern:** sudo shim execs anything (by design in userns) but setfattr/sleep log-and-succeed: a mod that fails to set security labels or relies on sleep timing passes. CLEAN_ENV is a hand list of 10 vars; other THIMSY_*/build vars leak. Only 6 tools shimmed - mods calling other host tools run the real ones (host-dependent). aapt shim cat "$3.xmltree" unquoted-ish, avbtool unknown commands succeed silently.
- **Scenario:** Offline-mod tests pass on dev host with tools/cache the device build won't have; label-setting regressions invisible.
- **Refactor:** Shim unknown-command failure; scrub env by prefix; assert shim log expectations per mod (some tests do).
- **Siblings:** curl shim correctly fails 97 - the model
- **Files touched in batch:** 7 (tests/e2e/modrun.py, tests/shims/aapt, tests/shims/avbtool, tests/shims/curl, tests/shims/setfattr, tests/shims/sleep, tests/shims/sudo)

## G19 [MEDIUM] [KNOWN] Fuzzers: no input caps (except ES-DE), archive extraction can fill disk, no corpus in tree

- **Location:** nano/test/fuzz/archive_fuzzer.cpp:29-42, bios_zip_fuzzer.cpp, nds_banner_fuzzer.cpp, json_fuzzer.cpp; shade_bundle_fuzzer.cpp
- **Pattern:** Prior report: fuzzers AOSP-only/not in CI. Specifics: only esde_theme caps at 256KB; archive fuzzer extracts arbitrary 7z/zip to scratch with no size/entry cap (zip bomb fills TMPDIR, removeTree after); json fuzzer unbounded nesting input to parser (stack). No seed corpus committed beside targets, so 'run for an hour' starts from zero each time.
- **Scenario:** Fuzz run DoSes its own host / finds only shallow inputs; extraction path - the dangerous one - is the least bounded.
- **Refactor:** Cap input size per target, extract with quota, commit seed corpus from fixtures (archive/*.7z, comic.cbz).
- **Siblings:** huge.7z fixture declares 600MB solid block - unit test covers, fuzzer doesn't
- **Files touched in batch:** 15 (nano/test/fixtures/archive/aes.7z, nano/test/fixtures/archive/bad.7z, nano/test/fixtures/archive/comic.cbr, nano/test/fixtures/archive/comic.cbz, nano/test/fixtures/archive/copy.7z, nano/test/fixtures/archive/good.7z, nano/test/fixtures/archive/huge.7z, nano/test/fixtures/archive/trunc.7z …)

## G20 [MEDIUM] [NEW] Coverage holes vs production in-batch: JPEG/WebP decode, DS layout host, real ES-DE themes, Java wiring

- **Location:** nano/test/host/compat/imagedecoder_test.cpp:20,473 TODO; DsScreenLayout_test.cpp (excluded from host lists, sources.txt); NanoEsdeTheme_test.cpp:284/NanoEsdeSystemName_test.cpp:314 skip without zip; nano/test/java (10 checks)
- **Pattern:** JPEG (EXIF orientation) and WebP (still+animated) decode have no fixture - sniff-only. DsScreenLayout runs only in Soong (needs drastic-nano sources) so host CI never sees it. Real-theme ES-DE tests skip without NANO_DATA/Colorful zip. Java checks cover 10 classes; rest of framework wiring is py source pins (G03).
- **Scenario:** Format/layout regressions ship while host suite green; coverage map overstates by counting skipped/excluded files as tests.
- **Refactor:** Commit small JPEG/WebP fixtures (generated, licence-clean); list excluded-from-host tests in one ratchet file with reason.
- **Siblings:** shader corpus G21, scenarios pending G22, archive RAR extract unsupported-by-design
- **Files touched in batch:** 4 (nano/test/host/compat/imagedecoder_test.cpp, nano/test/unit/DsScreenLayout_test.cpp, nano/test/unit/NanoEsdeSystemName_test.cpp, nano/test/unit/NanoEsdeTheme_test.cpp)

## G21 [MEDIUM] [NEW] Shaderc corpus test: empty expectation list, bless-mode inside test, lenient list parser

- **Location:** nano/test/unit/shaderc/ShadercCorpus_test.cpp:73-88 readList, :90 skip, :114-119 write+skip; corpus/expected.tsv:2 'no rows yet'
- **Pattern:** Without THIMSY_SHADERC_CORPUS it skips; with corpus it fails on empty list - so it has never passed. THIMSY_SHADERC_CORPUS_WRITE makes the test rewrite the expectation file then GTEST_SKIP (bless-in-test, no diff). readList silently skips malformed lines (no tab) and duplicate keys overwrite in map - a corrupted list shrinks coverage silently. findPresets follows no symlinks, silently skips unreadable dirs.
- **Scenario:** Corpus regression gate is decorative until SL1; when populated, parser leniency can hide dropped presets.
- **Refactor:** Fail on malformed/duplicate rows; write mode to temp + diff; populate list or remove test from counts.
- **Siblings:** golden bless G14
- **Files touched in batch:** 2 (nano/test/unit/shaderc/ShadercCorpus_test.cpp, nano/test/unit/shaderc/corpus/expected.tsv)

## G22 [LOW-MEDIUM] [KNOWN] Pending scenario with first-guess key sequences; scenario count vs README drift

- **Location:** nano/test/host/scenarios/esde_theme_download.jsonl:7,13,15,19 TODO(G10); pending.json; README.md scenario table
- **Pattern:** Prior report: 24 E2E scenarios not in CI (now: scenarios mode + CI per README - improved). Remaining: the one pending scenario's presses are guesses, so when NanoArchive lands it will fail for navigation reasons, not download reasons; README table omits overlay_launch_switch and overlay_power_hold (hand list drift, G07).
- **Scenario:** Pending work underestimated; docs misstate coverage.
- **Refactor:** Split pending reason: navigation unverified vs archive missing; generate README table from files or check in test.
- **Siblings:** test_pending_scenarios only checks reason length >20
- **Files touched in batch:** 3 (nano/test/host/scenarios/README.md, nano/test/host/scenarios/esde_theme_download.jsonl, nano/test/host/scenarios/pending.json)

## G23 [MEDIUM] [NEW] Platform assumptions: root, case-sensitive FS, /proc, struct layout, umask, locale/time

- **Location:** nano/test/unit/NanoRaConfig_test.cpp:291-299; NanoDolphinWii_test.cpp:400-426 lockDir; tests/e2e/test_nano_headless.py:385,406 struct l==8; nano_scenario.py:586-601 input_event llHHi; test_as_owner.py:16,27
- **Pattern:** Tests assume Linux/POSIX, 64-bit long, little-endian input_event, /proc, symlink+chmod semantics, non-root for unwritable-dir (skip as root) and root for owner repair (skip as user) - so neither branch runs on a given host and both can rot. Fixture trees rely on case-sensitive names (Snes9x/SNES.rmp both present) - checkout on case-insensitive FS (Windows/macOS default) collides. Mode assertions assume umask not interfering where chmod not explicit.
- **Scenario:** Windows/macOS checkout or root container silently loses/collides tests; aarch64 vs x86_64 struct/time differences untested.
- **Refactor:** Document host matrix; case-collision check in data lint; run root+nonroot variants in CI containers.
- **Siblings:** util.java_tools AOSP JDK paths linux-x86 only
- **Files touched in batch:** 5 (nano/test/unit/NanoDolphinWii_test.cpp, nano/test/unit/NanoRaConfig_test.cpp, tests/e2e/nano_scenario.py, tests/e2e/test_as_owner.py, tests/e2e/test_nano_headless.py)

## G24 [LOW-MEDIUM] [NEW] a64.py disassembler oracle accepts reserved encodings

- **Location:** tests/a64.py:47-165 disassemble
- **Pattern:** Masks ignore reserved bits in several families (add-imm shift field beyond bit22, ldr/str opc/size combos, b.cond cond=14/15, movz hw for 32-bit): an invalid/reserved word can decode to plausible text and match a test expectation, blessing a bad binary patch. No range check w<2^32. Unknown -> '? hex' is the right failure mode, but coverage of 'unknown' is incomplete.
- **Scenario:** sprd_drm patch tests pass on an encoding the CPU would trap on.
- **Refactor:** Tighten masks per ARM ARM reserved fields; property-test vs objdump where available (skip otherwise).
- **Siblings:** cpio/lp/pac fixture builders G25
- **Files touched in batch:** 1 (tests/a64.py)

## G25 [LOW] [NEW] Fixture builders (cpio/lp/pac/systree/bootlogo/dtbo) are untested code that tests trust

- **Location:** tests/fixtures/cpio.py:20-32 members; lp.py/pac.py build; systree.py payload/read_payload
- **Pattern:** cpio.members: truncated archive -> int(b'',16) ValueError or namesize=0 loop risk, no trailer check beyond name; builders encode format assumptions duplicated from production parsers (same author, same misunderstanding = green). No unit tests for builders themselves except via consumers.
- **Scenario:** Builder bug + parser bug cancel; malformed-input tests actually feed well-formed input.
- **Refactor:** Round-trip builder tests vs independent tool (cpio/tarfile) where available; fuzz members() truncation.
- **Siblings:** a64 oracle G24
- **Files touched in batch:** 6 (tests/fixtures/bootlogo.py, tests/fixtures/cpio.py, tests/fixtures/dtbo.py, tests/fixtures/lp.py, tests/fixtures/pac.py, tests/fixtures/systree.py)

## G26 [LOW-MEDIUM] [NEW] Giant test files: second-list maintenance and review blindness

- **Location:** tests/unit/test_nano_units.py 3220 lines/246KB; NanoButtonMapReaders_test.cpp 4813 lines; test_vendor_patches.py 2460; NanoRomSeed_test.cpp 1942; GammaosScreenArrangementCheck.java 1202
- **Pattern:** PROGRAMS/MULTI/PLAIN lists in test_nano_units.py duplicate unit-closure.txt/Android.bp source lists (third copy): adding a unit test requires updating closure + possibly PROGRAMS + Android.bp, with only partial ratchets. Files this size get skimmed; helper duplication (G11/G12) hides inside.
- **Scenario:** New test file compiles in Soong but never runs on host (or vice versa) - DsScreenLayout is the documented instance.
- **Refactor:** Generate PROGRAMS from unit-closure.txt; split by subsystem; ratchet file size.
- **Siblings:** G03 pins concentrate here
- **Files touched in batch:** 5 (nano/test/java/GammaosScreenArrangementCheck.java, nano/test/unit/NanoButtonMapReaders_test.cpp, nano/test/unit/NanoRomSeed_test.cpp, tests/unit/test_nano_units.py, tests/unit/test_vendor_patches.py)

## G27 [LOW] [NEW] Weak assertions that cannot fail meaningfully

- **Location:** nano/test/host/compat/imagedecoder_isobmff_test.cpp:751 repeat==INFINITE||repeat>=0; NanoButtonMapReaders_test.cpp:1243 !in.empty()||!combos.empty(); :1247 EXPECT_GT(n,250); test_script_modes.py:40-50 not-in-index skip
- **Pattern:** Disjunctive/range assertions pass for almost any output; count thresholds (n>250, checked>40) pass while individual cases regress. script_modes: script absent from git index is skipped by design - new direct script forgotten in index passes. No tautologies found (only EXPECT_EQ(1,1) inside a shim self-test string, test_nano_units.py:1452) - credit.
- **Scenario:** Slow coverage erosion: 30% of cases can break before a threshold trips.
- **Refactor:** Exact counts/sets where deterministic; thresholds only with comment why.
- **Siblings:** assertIn pins G03 are the larger class
- **Files touched in batch:** 3 (nano/test/host/compat/imagedecoder_isobmff_test.cpp, nano/test/unit/NanoButtonMapReaders_test.cpp, tests/unit/test_script_modes.py)

## G28 [LOW-MEDIUM] [NEW] stubgen/glstub: generated zero-return stubs, selftest checks one symbol

- **Location:** nano/test/host/stubgen/gen.py:420-495 generate; selftest.sh:44-50; glstub/gen.py:84-100
- **Pattern:** Generated stubs return Zero<T> for every dropped/GL function: production code calling them gets plausible success (known stub budget in prior report, test-side view). selftest verifies only nanoRgbFollowSample logged once; other stubs' log-once/return values checked only via core.cpp bad-bits. glstub parse_nm and stubgen parse_nm are separate implementations with different weak-symbol handling.
- **Scenario:** Host tests pass against stubs that hide missing implementation; nm format change breaks one generator only.
- **Refactor:** Assert stub call counts per test (budget ratchet exists for headers - extend to calls); share parse_nm.
- **Siblings:** gtest shim G09
- **Files touched in batch:** 11 (nano/test/host/glstub/README.md, nano/test/host/glstub/gen.py, nano/test/host/glstub/glstub.h, nano/test/host/glstub/glue.c, nano/test/host/stubgen/gen.py, nano/test/host/stubgen/selftest.sh, nano/test/host/stubgen/testdata/core.cpp, nano/test/host/stubgen/testdata/core.nm …)

## G29 [LOW] [NEW] i18n_check and esde_parser_check: standalone tools with skip/print semantics

- **Location:** nano/test/i18n_check.py:422,494-601; nano/test/esde_parser_check.cpp:36-160
- **Pattern:** i18n_check skips when sources unreachable (green in wrong tree); esde_parser_check is a manual dump tool with hardcoded Art Book Next expectations, outside Soong modules, print-based PASS/FAIL - not run by any suite in batch, so it rots while README documents it as a check.
- **Scenario:** Documented checks that never run give false confidence.
- **Refactor:** Wire esde_parser_check into host Makefile with fixture theme or mark manual-only in README.
- **Siblings:** G20 real-theme skip
- **Files touched in batch:** 3 (nano/test/esde_parser_check.cpp, nano/test/i18n_check.py, nano/test/log/log.h)

## G30 [LOW-MEDIUM] [NEW] Headless fake tests test the fakes; firmware/fake pairs duplicate

- **Location:** nano/test/host/headless/tests/fake_*_test.cpp (21) + firmware_*_test.cpp (6)
- **Pattern:** 21 fake_* tests verify host fakes behave as fakes (necessary) but count toward suite totals as if production coverage; firmware_* variants re-test same seam with opposite answers, duplicated setup. fake_boot skips if host has DE state file (host-state dependence).
- **Scenario:** Coverage totals inflate; seam contract drift between fake and firmware caught only where pair exists.
- **Refactor:** Label fake-tests in totals; contract test table driving both implementations from same cases.
- **Siblings:** scenarios are the real integration check G07
- **Files touched in batch:** 35 (nano/test/host/headless/main_headless.cpp, nano/test/host/headless/tests/drm_host_test.cpp, nano/test/host/headless/tests/fake_appskb_test.cpp, nano/test/host/headless/tests/fake_audio_test.cpp, nano/test/host/headless/tests/fake_boot_test.cpp, nano/test/host/headless/tests/fake_display_test.cpp, nano/test/host/headless/tests/fake_emulators_test.cpp, nano/test/host/headless/tests/fake_evdev_test.cpp …)

## Verified good / no finding

- No duplicate TEST or Python test-method names (no silent shadowing). No tautological assertions in real tests. ASan/UBSan host builds, -Werror, scenario mode fail-on-skip, util.run process-group timeout kill, jail ro-remounts, curl shim failing loudly, archive fixtures covering AES/truncated/huge/link/traversal, monitor-policy 3,396 generated cases, buttonmap reader fixture breadth. Fixture/data files with no individual finding are dispositioned in the ledger (consumed by name/tree/glob; .keep markers and broken-JSON fixture intentional).


---

# Batch H-docs-data-vendored-findings.md

# Batch H — docs / data / vendored (435 files) — thimsy-os linux-next `373eaef6`

Review only; no fixes/commits. Ledger: `H-docs-data-vendored-ledger.tsv` (435 rows + header;
207 docs, 135 other/data, 70 data/binary, 23 vendored/generated; 39.2 MB total, of which
`patches/thimsy/` is 22.3 MB). Deduped against
`~/workspace/projects/linux-next-adversarial-review-2026-12-22.md` (head `483ed0dd`):
only H4 and the apt/Rust half of H6 were already there (KNOWN); everything else is NEW
to that report, even where the repo's own docs already record the underlying fact.

Method, per class: every file got a ledger disposition. Docs: header/status read,
relative-link check (73 relative links, 8 broken — all H3), backtick repo-path
extraction (4,034 refs, 225 distinct missing, mostly runtime/future/shorthand paths;
the load-bearing ones are in H2/H3), status claims spot-verified against code at HEAD.
Data/binary: magic-vs-extension (no mismatches), PNG/WebP dimensions, exact-duplicate
hashing (only 4 duplicate pairs, all intentional: 2 Flutter xcconfigs, 2 IDEWorkspaceChecks,
2 shader-preset aliases ×2), zip listing, JSON/JSONL/ARB/CSV/TSV parsing, cross-file
set comparisons (pack-in art/licenses/media, console pictures, cores, ARB keys).
Vendored/generated: generator presence, series/header provenance, pin consistency
across every file that records the same pin.

Verified good (not findings): all 54 pack-in-art PNGs referenced exactly once in
`pack-in-media.txt`, 24 rom-license files map to the bundled games, 23/23 console
WebPs (all 1080×1080) in `console-pictures/LICENSE` + `sources.json`; all 22 ARB
locales have exactly en's 284 keys with matching placeholders; all 18 protocol
samples are valid JSONL with documented event types and no personal paths;
`bootanimation.zip` is stored/uncompressed with 1980 timestamps, deterministic
generator, hold frame intentionally identical to last fade frame; buttonmap TSV
headers carry generator, upstream commit, lock sha and licence; `added-apps.txt`
(13 entries) and `bundled-roms.txt` (27 lines) pin every download by sha256 with a
source URL; Cargo.lock (151 pkgs) and pubspec.lock pin with checksums;
MAME pixel-grid marginals (`mame0289_widths/heights.txt`) exactly match
`mame0289_screens.csv` (23,479 screens); patch-series concatenation sha256 matches
the `series` header and no target file appears in two parts.

## Findings

### H1 MEDIUM NEW — Core source pins contradict each other across data files
- Evidence: `mods/buttonmap-arcade/fbneo.tsv:5` and `tools/arcade-inputs/pins.txt:14-15`
  say the shipped FBNeo nightly (lock sha `53887976…`) is upstream `20b55252…`
  (read from the binary's `library_version`), but `mods/retroarch-cores.src.lock:13`
  pins the same lock sha to `72481e64…` via the `~at:2026-12-05T05:00:00Z` inference.
  `docs/linux/DECISIONS.md:3070-3073` admits the pin "may be behind Android's binary"
  (4 commits that morning) — but the lock file itself carries no caveat, and
  `docs/linux/IMPLEMENTATION.md:1026,1442` still frames I10 as "built from the commit
  the lock pins / same commit". Worse, `pins.txt:8-9` records MAME's commit
  `cbcc8281…` from the binary's `build_version`, while
  `mods/retroarch-cores.src.lock` (mamearcade line) says `pending:not-in-cache`;
  flycast is also `pending:not-in-cache`, mupen64plus_next/yabasanshiro
  `pending:not-in-android-build`. DECISIONS:302/2914 and IMPLEMENTATION:1026 also
  still say "14 pinned, other 19 pending" — actual lock: 32 rows, 28 pinned, 4 pending.
- Scenario: Linux builds FBNeo from a different commit than the Android core the
  buttonmap table (and its `#lockSha256` build gate) was generated from; a reader
  trusting src.lock over pins.txt (or vice versa) regenerates tables/recipes against
  the wrong tree. MAME/Flycast Linux recipes stay unpinned despite the commit being
  already recorded in-repo for MAME.
- Refactor: one pin record per core consumed by both `core_sources.py` and
  `tools/arcade-inputs` (pins.txt generated from, or checked against, src.lock);
  mark inferred (`~at:`) pins as inferred in the lock; fill mamearcade from pins.txt;
  fix the 14/19 counts or drop counts from prose.

### H2 MEDIUM NEW — Current-state docs carry stale status headers at HEAD
- Evidence: `docs/linux/IMPLEMENTATION.md:3` "Status: design only; nothing in it has
  been built or run" — the same file later records BUILD-2 etc. and `linux/` is a full
  Buildroot tree at HEAD. `docs/linux/DEVICE-CATALOG.md:3,7-8` "Design only: nothing
  here is built" and directs the reader to `installer/docs/linux-cfw-flow.md`, which
  does not exist in this tree (also cited `IMPLEMENTATION.md:1134`).
  `docs/linux/FEATURE-GAPS.md` summary and `docs/linux/PARITY.md` header are compiled
  2026-11-30 snapshots ("nothing of it built", "written, uncompiled") presented above
  rows that DECISIONS later amends. `README.md:5-17` presents the branch as
  "modified build of GammaOS Next v1.2 (Full edition)… Prebuilt firmware: none" with
  no Linux build entry point at all, while the tree contains the Linux build and
  README itself mentions it only in passing (`README.md:86,100-107`).
  Root plans (`mtp_plan.md`, `nonroot_nano_plan.md`, `android_launcher_plan.md`, …)
  say "Not started" for work DECISIONS records as written; mitigated by
  `TODO.md:3` ("Statuses in some plan files are stale; this list is the current view")
  but IMPLEMENTATION/PARITY/FEATURE-GAPS/README have no such banner.
- Scenario: a new contributor (or agent) reads the architecture doc first, believes
  nothing is built / follows a missing companion doc, and designs against a
  three-week-old snapshot; parity/gap rows get re-litigated or double-implemented.
- Refactor: dated "snapshot, superseded by DECISIONS §X" banner on audit/parity/gaps
  docs, status line updated in IMPLEMENTATION/DEVICE-CATALOG, README gains a
  Linux-build section (or explicit "Android build only; Linux is docs/linux/…").

### H3 MEDIUM NEW — Personal absolute paths baked into docs (broken refs + privacy)
- Evidence: `first_boot_game_launch_plan.md:9,38-40,64,74-75,85` links to
  `/home/michaeltadlock/gammaos-src/…` and `/home/michaeltadlock/thimsy/…` (7 of the
  8 broken relative links in the batch); `PLAN.md:15`, `external_display_routing_plan.md:7,9`,
  `global_shader_extension_plan.md:49` same home path;
  `docs/linux/audit-2026-11-26/{design.md:515,facts.md:1,inv_arch.md:1,inv_paths.md:14-15,inv_props.md:179}`
  cite `C:\Users\krist\AppData\Local\Temp\claude\<uuid>\…\scratchpad\` as the location
  of counting scripts/outputs; `docs/linux/OWNER-AUDIT.md:3` `C:/Users/krist/code/…`;
  `docs/linux/DECISIONS.md:2923` `G:\thimsy-linux-logs\…`, `/home/kris/…`.
- Scenario: evidence for audit counts is unrecoverable for anyone else (scratchpad
  paths), links 404 in any rendered view, and the owner's local usernames/layout are
  published with the repo.
- Refactor: repo-relative paths + commit pins for code refs; commit or drop scratch
  inventories; scrub home paths in a one-off pass (history rewrite is owner's call).

### H4 MEDIUM KNOWN — Patch series duplicates nano/ (22 MB), merge drivers per-clone
- Already in adversarial review §6 ("Patch series 15 parts/400k lines/22MB duplicating
  nano 36MB… merge drivers per-clone only"). Confirmed here: 15 parts, 1,529 distinct
  target files, concat sha256 verified against `patches/thimsy/series:4`,
  `.gitattributes` marks parts `-diff -text linguist-generated` with
  `merge=nanopatch`, so reviews/web merges don't see or correctly merge them without
  `nano_tree.py install-driver`. Generator presence is good (series header names it).
- Refactor: as adversarial report (bootstrap check; consider generate-at-import).

### H5 MEDIUM NEW — Documented unlicensed-asset REPLACE list still ships; removal plan status stale
- Evidence: `ASSETS.md:49,56` "KEEP 22, REPLACE 22, ASK 8… REPLACE (all of these ship
  today)" — PS3 Rodin fonts, PS3 XMB icon/normalmap sets, DSi sprites/fonts/sounds,
  etc. (`ASSETS.md:88-133`); `ATTRIBUTION.md:9` "Files still to be replaced are not
  listed here; they are not covered by any license."
  `plan_remove_unlicensed_files.md:3` still says "Status: planned, not started…
  nothing else here has been changed yet", yet Daijisho/MiXplorer are removed
  (`README.md:61-67`), Gilroy/Akrobat/quake.webp replaced (`ASSETS.md:27-42`), and
  `ASSET-REVIEW.md:3` still says "research only; nothing changed".
- Scenario: the legal-risk inventory is excellent but its status fields understate
  progress and overstate nothing — a release decision made from these headers alone
  either blocks on already-fixed items or, worse, treats "planned" as "handled".
  The REPLACE assets themselves remain the redistribution risk the docs describe.
- Refactor: per-row status (shipped/replaced/dropped + commit) in ASSETS.md as the
  single tracker; plan/ASSET-REVIEW headers point to it instead of restating status.

### H6 LOW-MEDIUM KNOWN (extended) — Docker/build pinning is inconsistent
- Known part: adversarial §6 "apt unpinned, Rust stable unpinned".
  New specifics: `tools/yabasanshiro2/Dockerfile:6` pins `ubuntu:24.04@sha256:168a…`
  but `.devcontainer/Dockerfile:7`, `tools/dolphin/Dockerfile:4`,
  `tools/hakux/Dockerfile:4` use bare `ubuntu:24.04`. `.devcontainer/Dockerfile:63-82`
  curls avbtool/mkbootimg by release tag with no hash, `:100-101` pipes rustup
  `stable`, `:106-109` unpacks the Flutter tarball with no checksum — while
  dolphin/hakux/yaba Dockerfiles checksum their SDK/Gradle downloads (SHA1/SHA256).
  `tools/dolphin/Dockerfile:46-47` and hakux `:43` install unversioned
  `platform-tools` beside pinned NDK/CMake.
- Scenario: devcontainer/tool images drift silently; a compromised or rotated
  download enters the firmware build environment undetected, unlike the
  checksum-verified paths in the same repo.
- Refactor: digest-pin all base images (yaba is the template), hash the three
  devcontainer downloads, pin platform-tools or record why not.

### H7 LOW NEW — Android installer icon is the stock Flutter icon; generator omits Android
- Evidence: all five `installer/app/android/.../mipmap-*/ic_launcher.png` are the
  default Flutter blue "F" (palette-checked: `#54c5f8/#01579b/#29b6f6`), while
  macOS/Windows/Linux icons are the Thimsy logo generated by
  `installer/app/tool/make_icons.py`, whose `main()` writes only mac/win/linux.
  `installer/app/README.md` says Android shows "comes in a later version", so this
  is placeholder branding in a shipped scaffold, not a user-facing bug today.
- Refactor: extend make_icons.py to Android densities (or delete the android/
  scaffold until the engine is bundled there).

### H8 LOW NEW — `base209.txt` is an empty, unreferenced file
- Evidence: 0 bytes, no reference anywhere in the tree (`grep base209` empty),
  arrived via merge `bcccecfe` (PR #124). Every other root file is a named plan/doc.
- Scenario: none functional; it is exactly the kind of merge artifact that makes
  reviewers distrust a tree. Refactor: delete, or rename/document if it is a marker.

### H9 LOW NEW — `spd_dump.patch` has no provenance header; pin lives only in CI
- Evidence: `installer/tools/spd_dump.patch:1` starts directly with `diff --git`
  (1 file, 1,215 lines, flashing-tool changes incl. Windows driver loading);
  upstream repo/commit are only in `.github/workflows/installer.yml`
  (`SPD_DUMP_REPO`/`SPD_DUMP_COMMIT`, applied `:164,256`), unlike
  dolphin/hakux patch series whose `series` files pin upstream + per-patch source,
  and `installer/README.md:18` which describes what but not which upstream.
- Scenario: patch can't be rebased/audited from the file alone; if the workflow env
  changes, the patch's base is lost. Refactor: series-style header comment with
  upstream commit + licence (Unlicense per `universal_installer.md:114`).

### H10 LOW NEW — Flutter scaffold drift in installer metadata/lock
- Evidence: `installer/app/.metadata` lists `ios/Runner.xcodeproj/project.pbxproj`
  as unmanaged but there is no `installer/app/ios/` (platforms: android/linux/macos/
  windows); `pubspec.lock` consequently carries iOS/web plugin packages
  (file_selector_ios/web, flutter_web_plugins) for platforms the app doesn't ship.
- Scenario: `flutter migrate`/upgrade tooling and dependency audits chase phantom
  platforms. Refactor: regenerate metadata for shipped platforms; prune lock via pub.

### H11 LOW NEW — Two shipped image sets have no generator in the repo
- Evidence: `docs/thimsy.png` (229×387, README masthead) has attribution
  (`ATTRIBUTION.md:15`) but no generating script found; the 23
  `mods/console-pictures/images/*.webp` have exemplary provenance
  (`LICENSE` + `sources.json`, per-photo author/licence) but no cutout/compositing
  script in-repo, unlike pack-in-art (`tools/pack-in-art/`) and bootanimation/icons.
- Scenario: images can't be regenerated at new sizes/styles or re-derived if a
  source photo's licence is challenged; provenance is documented, process isn't.
- Refactor: commit the compositing script (even if semi-manual) or note "manual,
  sources.json is the record" in console-pictures/LICENSE.

### H12 LOW NEW — Pixel-grid research data: 14 unverified rows, duplicated marginals
- Evidence: `tools/pixel_grid/native_resolutions.csv` 570 rows, 14 with
  `source=unverified` (lines 78,114-115,385,419,432-438,465,487);
  `mame0289_widths.txt`/`heights.txt` are exact marginals of
  `mame0289_screens.csv` (verified equal, 23,479 screens) — three files, one dataset,
  no generator in the batch (`mame_tally.py` exists beside them).
- Scenario: detector tables derived from unverified rows inherit the guess;
  marginals can drift from screens.csv on the next MAME tally.
- Refactor: mark unverified rows' consumers, or verify/drop; generate marginals in
  mame_tally.py and check in CI, or delete them.

### H13 LOW NEW — Licence-text duplication/bloat in rom-licenses
- Evidence: 24 files, 716 KB; the two ScummVM licences differ in only 4 lines
  (folder vs .scummvm wording); `Blimp Chicken DS.nds.license.txt` is 238 KB for a
  CC0 game (full CC0 + library notices), chro.mono 100 KB, Vacpyre 88 KB, Anarch
  81 KB. `PACK-IN-GAMES.txt:6-9` already allows a CC link instead of full text.
  Also most `license=` URLs in `bundled-roms.txt`/`pack-in-media.txt` point at repo
  roots or `blob/main|master` (mutable) — mitigated by the embedded texts.
- Scenario: minor image/repo bloat and two near-identical files to keep in sync;
  mutable licence URLs can silently change meaning.
- Refactor: generate the ScummVM pair from one template; pin licence URLs to the
  release commit where the game download already is.

### H14 LOW NEW — `display.inc` listed as a padd fragment but does not exist
- Evidence: `libthimsy/include/thimsy/padd_settings.d/README.md:5-7` and
  `fragments.inc:12,32-34` list/include `display.inc` (DUAL-2) via `__has_include`;
  the directory contains only actions/chords/fragments/leds/mouse/router/xform.
  DUAL-2 landed as session/Nano code (DECISIONS CU-DUAL-14/15) without this fragment.
- Scenario: harmless at compile time (optional include), but the registry README
  misstates which packages own fragments — the exact thing the registry exists to
  make clear. Refactor: drop display.inc from both lists or add the fragment.

### H15 LOW NEW — ASSETS/ATTRIBUTION scope statements lag the tree
- Evidence: `ASSETS.md` (audit text) "The patch adds no binary asset" — the series
  now contains 9 `GIT binary patch` test fixtures
  (`patches/thimsy/0009-nano-test.patch`: aes/bad/comic/copy/good/huge/trunc archives
  + malformed retroarch.cfg). `ATTRIBUTION.md:3` credits "every image, font and sound
  in the Thimsy OS 1.0a image" — Linux-image assets are covered only piecemeal
  (e.g. charging sound row), so the completeness claim doesn't extend to linux-next's
  own image.
- Refactor: date/scope the claims ("1.0a Android image, audited 2026-11-12") and add
  a Linux-image section or pointer.

### H16 LOW-MEDIUM NEW — Decision/TODO/README scale defeats "current truth" lookup
- Evidence: `docs/linux/DECISIONS.md` 1.46 MB / 3,500 lines, append-only with
  in-place amendments ("Amended by…", "Corrected by CU-REVIEW-…"); `TODO.md`
  928 KB / 3,136 lines, 1,204 open vs 302 checked boxes; `README.md` 233 KB /
  3,484 lines mixing product doc, changelog and build manual;
  `OWNER_DECISIONS_45.md` 584 KB, `linux_handheld_plan.md` 392 KB. The same decision
  is typically restated in DECISIONS + TODO + plan + FEATURE-GAPS/PARITY (H1/H2 are
  instances where the copies diverged).
- Scenario: readers (human or agent) grep one copy and act on a superseded version;
  every status fix must be made in 3-5 places, so it often isn't.
- Refactor: keep DECISIONS as the log, but generate a current-state index
  (id → latest amendment) and make TODO/README link rather than restate; archive
  checked TODO sections by build.

### H17 LOW-MEDIUM NEW — RetroArch core lock pins hashes to rolling "latest" URLs; docs contradict
- Evidence: `mods/retroarch-cores.lock` pins sha256 of the 2026-12-05 nightlies but
  29 URLs are `buildbot.libretro.com/nightly/android/latest/…`;
  `mods/retroarch-cores.txt:4` and `README.md:26` claim cores are "updated to the
  latest buildbot nightly at build time", while the consumer
  (`mods/10-update-emulators.sh:27-30`, `README.md:2105`) uses the lock unless
  `REFRESH_CORES=1`, and fails closed with "no longer the file in LOCK" once the
  nightly rotates (cache is by sha, so warm caches keep working).
- Scenario: a fresh clone after the next nightly cannot build the Android image
  until someone refreshes the lock (which also invalidates buttonmap tables, H1);
  the txt/README claim sends builders looking for a refresh that isn't happening.
- Refactor: mirror locked cores like added-apps/game-mirror releases, or document
  the lock-refresh as a required pre-build step and fix cores.txt/README wording.

## Counts

- Files reviewed: 435/435 (ledger rows), 101 files carry ≥1 finding, 108 assignments.
- Findings: 17 (15 NEW, 2 KNOWN: H4, H6-apt/Rust part).
  Severity: 0 critical/high, 5 medium (H1-H5), 3 low-medium (H6,H16,H17), 9 low.
- Batch-class note: 8 CMakeLists, 3 .hook shell scripts, 7 .inc registry fragments,
  14 shader files and 4 Dockerfiles are code/build logic classified docs/data in
  this batch; they were checked as data (provenance/pinning/consumers, `bash -n`
  for hooks) — logic review belongs to their code batches.

## Top 5 NEW

1. H1 — FBNeo/MAME core pins contradict across src.lock vs pins.txt/buttonmap.
2. H2 — IMPLEMENTATION/PARITY/FEATURE-GAPS/README status headers stale at HEAD;
   DEVICE-CATALOG's companion doc missing.
3. H3 — Personal absolute paths (home dirs, Claude scratchpad) in 11 docs.
4. H5 — 22 REPLACE (unlicensed) asset rows still ship; removal-plan status stale.
5. H17 — Core lock hashes pinned to rolling "latest" URLs; cores.txt/README claim
   the opposite of the consumer.
