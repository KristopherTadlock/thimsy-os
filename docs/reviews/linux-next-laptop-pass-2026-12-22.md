# linux-next adversarial review — laptop pass (2026-12-22, main-chat request)

Review only. No fixes, no merges, #137 untouched, #110–#113 untouched.

## Laptop state established (relay reachable again)
- Relay: reachable (sync/state/resources OK; amber memory, tiny jobs only used).
- `C:/Users/krist/code/thimsy-os`: branch nano-144 @ 1db06f9f, dirty only 2 untracked files (wii_top200_*), not linux-next.
- No local `linux-next` branch and no linux-next worktree on the laptop. `origin/linux-next` = 373eaef6bc5390799609d20c49cff524201e6a66, and `ls-remote` confirms GitHub linux-next is the same commit. 4,514 files.
- Identity proof: laptop `git ls-tree -r origin/linux-next | sha256sum` = ce4fd3c2… which exactly matches the tree file from the earlier file-by-file pass; ledger paths are identical to tree paths (diff empty). Therefore all 272 PR #160 findings are **confirmed-on-laptop by tree identity**; none are VM-only. Inventory: production 1,600; tests 1,242; build/config 541; docs 331; vendored/generated 181; data/binary 95; other/data 524. Batches A366 B493 C507 D593 E887 F558 G675 H435 = 4,514.
- Divergence found: worktree `C:/Users/krist/code/thimsy-os-hakux-linux`, branch hakux-linux @ 86ce7514 (2026-12-22 08:18 PT), clean, = linux-next + 3 commits, 41 files (hakuX on Linux). Reviewed file-by-file below. Working tree not altered; no branch switched.

## NEW CRITICAL (found independently by two batches, spot-verified)
**Any game/port/browser can set root's SSH password, factory-reset, or apply an unsigned OS update.** Games run as uid/gid 1000 (same as Nano, `Session.cpp:78`, `Launch.cpp:1322`); jail masks only eMMC/typec/configfs (`NanoJail.h`), leaving `/run/thimsy/props` (2770 group nano, key files 0660) writable by the game. Root session executes verbs from `sys.thimsy.session.request` with no caller authentication (`Requests.h:5`, `Session.cpp:103`). `debug:set-password:<nonce>` (`modules/Debug.cpp:239,346-399`) accepts a password file merely owned by uid 1000 in nano-owned `/run/thimsy/nano`, pipes it to root `thimsy-ssh-passwd`; game can also flip `persist.thimsy.ssh.enabled`. Same primitive: `factory-reset`, `update:<path>` (unsigned image, D02 → now critical in combination), `launch` with attacker argv/env incl. LD_PRELOAD bypassing NanoEmuDefs guards. Distinct from known default-password critical: works after user sets a strong password. Fix order: mask props/nano dirs in game namespace + per-boot token on privileged verbs (days); then uid split nano/game/svc + socket peer identity (uid+cgroup+token); signed update manifest + anti-rollback.

## Other new findings (linux-next tree)
- MEDIUM-HIGH: installer catalog URLs no scheme validation; file:// and http:// accepted, package download unsigned (`catalog.rs`, `fetch.rs:655-658`) — MITM firmware package via http catalog entry.
- MEDIUM: package download size-unbounded, approx_size never a cap (`fetch.rs:504-530,714-750`); cache reuse trusts same-name replacement.
- MEDIUM: NanoSyncthing REST client unbounded read, per-read timeout, unescaped ids/API key in request (`NanoSyncthing.cpp:47-95`); raw-socket HTTP in shared code bypassing Http seam.
- MEDIUM: wpa passphrase quoting unescaped (`Network.cpp:161,680-692`): `"` breaks legit passwords, newline injects wpa control commands. SSID was hex-encoded; password missed it.
- MEDIUM: release-policy gate forbids only adbd/adb/getty/root-login; gdbserver/strace/devtools/evtest pass publish check (`defconfig.py:588-600`); dead adbd exception.
- MEDIUM: CI pin-check job trigger gap — PR touching only host-tests.yml never runs pins job (`installer.yml:6-11`); regex misses .yaml/quoted/docker://.
- MEDIUM: installer e2e flash test never runs in CI (`installer/tests/e2e.sh` manual only).
- LOW-MEDIUM: device.json family unsanitized → root-sourced shell path (`thimsy-prop.cpp:255`, `lib.sh:462-469`); modlib setup-step insertion append-only duplicates old blocks (`modlib.sh:58-104`); FileOpsPosix::makeDirs follows symlinks, 0777 (`FileOpsPosix.h:52-68`).
- LOW: clippy without test-hooks leaves safety-sensitive conditional code unlinted; three device registries with no cross-check (installer 32 YAML vs linux board JSON vs mods).
- Architecture quantified: 1,239 distinct property keys, 1,632 get + 618 set sites in shared nano; libthimsy 42 files vs nano 1,817 + linux 1,480; atomic-write reimplemented ≥8× bypassing libthimsy; linux Launcher.cpp 1,695 lines vs firmware 128 (core logic trapped in platform); /storage is single trust domain (SD/MTP/Syncthing/share/game writers reach root-consumed persist.props/defs/update).

## Severity corrections to PR #160 findings
- D02 unsigned update HIGH → CRITICAL in combination with session-request chain.
- A3 stb_image HIGH extended: libpng path identical uncapped decode, hit first (`NanoThemeEngine.cpp:1182-1216`).
- F01 High → Low/Medium (self-inflicted only); F03 High → Low (probe name has pid+µs); E13 High → Medium (tar traversal gated by patch paths); B-N2 High → Medium; C04 High → Medium (sandboxed).
- E19 scale: 47/55 package .hash files contain zero real hashes, but force-check-hashes fails closed; --fetch is TOFU.
- Sample verification: 20 high/medium findings re-read at cited lines across A–H, all confirmed as written except corrections above. Verified-good: sdcard target checks, drivers pkexec path, workflow permissions/pinning baseline, Cargo/pubspec locks.

## hakux-linux delta (41 files, all NEW findings)
Medium: dashboard install half/empty-data state blocks completion (case-variant xbe, empty data folder accepted); zip dashboard unrestricted vs folder allowlist (arbitrary C: content); hakux-run /proc/mounts parsing breaks on spaces/colons/globs in card-controlled volume names; savestate link follows symlinks below mount + production env test-seams (THIMSY_ROOT/HAKUX_BIN/HAKUX_HOME); BIOS slot fallback writes Android paths on Linux, reported installed; visibility family denylist fail-open on unknown family/RAM, 1800≠2GB; hakuX home duplicated in 5 places, ButtonMapPaths hardcodes despite definition (extends K8).
Low: reader config branch drops menu hotkey, sentinel-as-platform-flag; slot registry 4 hand lists already inconsistent; tarball installed verbatim every tier, ISA unchecked, mesa3d Config.in inconsistency; test gaps at new seams; docs drift. Good: hakux.hash SHA-256 pins tarball+source+28 licence files.
Refactors: one emulator-facts registry; capability-based visibility fail-closed; shared *-run wrapper library; dashboard as one validated unit; ReaderPaths by table.

## Refactor roadmap (updated)
Phase 0 (days): mask props/nano in game jail, token on privileged verbs, sshpw Nano-only, SSH credential single-source fail-closed, screenshot fstat, systems quarantine, sdcard overlap, catalog https-only.
Phase 1: principal separation (game/svc uids, peer identity, /storage views excluding .config/thimsy for game/MTP/Syncthing).
Phase 2: single-source lists in libthimsy (keys/settings/defs/credential/atomic/GPT/device catalog, generated views, grep ratchets); silent-success sweep (seam results checked).
Phase 3: signed update + anti-rollback + confirmation bound to hash; installer flash rehash; CI truth (daemon CMake, fail-on-SKIP, scenarios, pins trigger, e2e fixture).
Phase 4: seam convergence, LaunchPlan/SettingsTable extraction, ShellGate shrink-only.

## Gaps
No device verification; uid/permission claims from code/init/docs at 373eaef6, not observed on hardware. No code executed this pass (plain reads + relay tiny git queries). Vendored/binary dispositioned, not line-reviewed. hakux delta large files read in delta-touched sections; patch files sampled ~200 lines as generated series.
