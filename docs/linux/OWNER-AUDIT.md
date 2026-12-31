# Owner audit list: decisions made for you, not yet confirmed

Compiled 2026-11-29 from the `linux` branch of `thimsy-os-linux` (read only). Line numbers are for that checkout. Paths without a folder are at the repository root; `DECISIONS.md` and `AUDIT.md` are in `docs/linux/`, and `portmaster.md`, `media-decode.md` and `archive-and-manuals.md` are in `docs/linux/research/`.

**Groups 1 to 5 are answered** (owner, 2026-11-29, `DECISIONS.md` OA-64): each of their items now opens with its answer. Groups 6 to 13 and the appendix are still open.

Rules used: an item is listed if it was decided by the coordinator, decided autonomously, or proposed for your audit, and no OA-1 to OA-60 answer settles it. Items an OA answer settled or that are marked superseded are left out (see "Left out" at the end). When several files repeat a decision, it is listed once, with every place it appears.

Tags: **ATTENTION** means user-visible behaviour, data safety, security, licensing, or hard to reverse. **DEFAULT** means a technical choice you can accept in bulk.

## Counts

| # | Group | Items | ATTENTION | DEFAULT |
|---|---|---|---|---|
| 1 | Storage and the attach prompt | 13 | 12 | 1 |
| 2 | SSH and security | 12 | 11 | 1 |
| 3 | Per-device emulator sets, saves and systems | 17 | 8 | 9 |
| 4 | Build and licensing | 12 | 8 | 4 |
| 5 | PortMaster and research recommendations | 7 | 3 | 4 |
| 6 | Card image and boot | 10 | 6 | 4 |
| 7 | Feature scope and devices | 6 | 6 | 0 |
| 8 | Bluetooth, kernel and hardware | 15 | 5 | 10 |
| 9 | Theme | 6 | 3 | 3 |
| 10 | MTP | 6 | 3 | 3 |
| 11 | Non-root | 1 | 1 | 0 |
| 12 | Settings inventory | 2 | 0 | 2 |
| 13 | Wave 1-5 implementation choices and design | 19 | 0 | 19 |
| | **Total** | **126** | **66** | **60** |

After the list: an appendix of open questions that have a recommendation but no decision yet (not counted above), and the items left out. A57, A58 and A60 were open questions, not decisions, so they moved to the appendix (P3 and P11); their ids are not reused.

---

## 1. Storage and the attach prompt (12 ATTENTION, 1 DEFAULT)

**A1. "Yes" on a card with no set for this device copies the device's set there first.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: when you answer "Yes" for a card that has no emulator set for this unit, Nano first copies the device's own set to the card (each file, then `picks.json`, then `device.json` last), and then uses the card's copy.
- Why: OA-46's rule; the card needs a set to write changes into, and the device's own files are never changed.
- You would notice: the first "Yes" on a new card takes a moment, and the card gains `emulator_config/devices/<id>/`.
- Sources: DECISIONS.md OA-56 coordinator note (l.1347); per_device_config_plan.md §4.2 step 2 (l.368), §7 (l.555); LIBRARY-FORMAT.md 4.24, §10 (l.719); usb_storage_plan.md §2 ("Choosing a drive at any time"); TODO.md l.356, l.372.

**A2. A run cut short by a power cut, with its card still in, is saved into that card at the next start.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** changed. The attach prompt is remembered: Thimsy remembers the last attached storage device used for settings and playlists; a reboot does not ask again; the same card removed and put back is used at once; a new card asks to switch to it. The power-cut take-back (OA-60 Q34's exception) is dropped: no power-cut handling for now. Done in per_device_config_plan.md §4.1 and §5.6, LIBRARY-FORMAT.md, usb_storage_plan.md (step/w20-audit) and `nano/NanoStorageUse.h` (step/w20-audit-next, uncompiled).
- Decided: after a crash, power cut, flat battery or reboot during a game, if the same card is still attached at the next start, the run's changed emulator settings go into that card's set before the prompt, and they stay even if you then answer "No". A PC edit made since wins over the run's file.
- Why: otherwise a power cut loses that run's settings; this is the one recorded exception to "a card is read or written only after Yes".
- You would notice: settings changed in a game survive a power cut; a card is written before you are asked about it.
- Sources: DECISIONS.md OA-60 Q34 (l.1358); per_device_config_plan.md §5.6 (l.481), §7 (l.555), §9 Q34 (l.677); LIBRARY-FORMAT.md 4.24 (l.477), §10 (l.719); usb_storage_plan.md §2; TODO.md l.373.

**A3. Changes are held in the emulators' live files while a card cannot take them for a moment.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** not implemented. No hold or retry for a card that turns read-only, a failed write or the grace period; such changes are lost (OA-60 Q34). Removed from the plan, LIBRARY-FORMAT.md and usb_storage_plan.md.
- Decided: while the card in use is read-only, fails a write, or is inside the 10 s reconnect grace, changes stay in the live files and go into the card's set if it takes writes again or comes back inside the grace. OA-60 Q34 itself says only that such changes are lost.
- Why: a dock or hub that power-cycles the port should not lose a change.
- You would notice: a drive that blips off and on keeps your changes; one gone longer than the grace loses them.
- Sources: per_device_config_plan.md §4.1 (l.363), §4.3, §5.5; LIBRARY-FORMAT.md 4.24 (l.476), §10 (l.721); usb_storage_plan.md §2 (l.69); TODO.md l.373.

**A4. Switching storage during a game waits until the game closes.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** not guarded. A switch during a game is not deferred (very unlikely). Removed from the docs.
- Decided: a "Yes" to a new storage device given while an emulator runs takes effect only after the emulator exits and the old card has taken that run's changes.
- Why: switching mid-game would split one run's settings between two cards.
- You would notice: the switch happens after you quit the game, not at once.
- Sources: per_device_config_plan.md §4.4, §9 Q33 (l.676); usb_storage_plan.md §2 (l.65); LIBRARY-FORMAT.md 1.1, 4.24, §10 (l.721); TODO.md l.351, l.373.

**A5. A drive with no settings on it is not asked about while another is in use.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: OA-60 Q33's "ask even while another is in use" applies only to a drive that holds an emulator set, `ES-DE/` or `Thimsy/theme.json`.
- Why: a plain ROM or blank drive would otherwise interrupt with a prompt it cannot satisfy.
- You would notice: plugging in such a drive while a card is in use shows no prompt, and its files are not used.
- Sources: usb_storage_plan.md §2 (l.65); per_device_config_plan.md §4.4; LIBRARY-FORMAT.md §10 (l.721); TODO.md l.373.

**A6. When the drive in use leaves and another is still attached, Nano asks about the other.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: Nano asks about the remaining drive as at an attachment, or lists them when there are several. The drive that left is a removal, so its unsaved changes are lost.
- Why: no drive is used without a "Yes".
- You would notice: a prompt right after pulling one of two drives.
- Sources: per_device_config_plan.md §4.4 (l.383); TODO.md l.373.

**A7. ES-DE's store mode keeps working on a device not set up for external storage.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: with Move Emulator Files off (Android `emu_sd` off), a library store moved to the card with "Move ES-DE to microSD" is still used; only the card's emulator sets and theme are ignored.
- Why: keeps today's Android behaviour for users who only moved ES-DE.
- You would notice: nothing changes for such users.
- Sources: per_device_config_plan.md §4.1 (l.352), §9 Q32 (l.675); LIBRARY-FORMAT.md l.47, 4.24, 4.26, §10 (l.721); usb_storage_plan.md §2 (l.63); TODO.md l.351, l.373.

**A8. A play-journal line kept for an absent card expires after 30 days, as today.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: play starts recorded on the device for a card keep the shipped 30-day expiry.
- Why: OA-60 withdrew the no-expiry waiting lines; this returns to shipped behaviour.
- You would notice: a game played with its card away for over 30 days does not get that play counted on the card.
- Sources: per_device_config_plan.md §2.5 (l.197), §7 (l.551); LIBRARY-FORMAT.md 4.2, §10 (l.721); TODO.md l.373.

**A9. A folder you chose inside an emulator is copied onto the card before Nano points the emulator at the card.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** changed. Moving files to an SD card is explicit, through the menus; nothing copies a user-chosen folder on its own. Otherwise merge where possible; the card always wins (per_device_config_plan.md §2.7).
- Decided: with a card in use, if an emulator's storage key names a folder you set yourself (ScummVM `savepath`, Eden storage), files the card's folder lacks are copied there from your folder first; a file both hold stays as the card has it; your folder is left alone; Settings says so once.
- Changed at W39-SYNC035B (nano-144 internalonly-1, internalonly-6): Vita3K's `pref-path` and Azahar's storage are off this list, because their folders never go to the card now.
- Why: never drop your files and never make clash copies.
- You would notice: a one-time notice, and your saves appear on the card.
- Sources: DECISIONS.md OA-55 review findings 4 (l.1335); per_device_config_plan.md §2.7 (l.246), §10 item 4 (l.686); LIBRARY-FORMAT.md 4.15, §10 (l.718); TODO.md l.372.

**A10. On Linux, the emulator set and shared storage move with "Move Emulator Files" to slot 2.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: moving the emulator files to the slot-2 card also copies this unit's set from the boot card to slot 2 (unless slot 2 already has one, which is kept), and moves the boot card's shared storage (saves, installed content) into slot 2 with nothing overwritten. From then on the boot card's set is the device's own set, used whenever slot 2 is out or you answer "No".
- Why: otherwise the boot card's set, the only up-to-date one, would never be used again after slot 2 is set up.
- You would notice: saves are used from slot 2 after the move; with slot 2 out, the boot card's older copy is used.
- Sources: per_device_config_plan.md §4.8 (l.416); LIBRARY-FORMAT.md 4.24 (l.481); TODO.md l.372.

**A11. (Proposed) After Linux's move back from slot 2, an offer to copy slot 2's set, not an automatic copy.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided (proposal): the move back copies no set; Nano then offers §4.5's copy into the card set on request. The order of the move-back steps is not yet written (open review finding 3).
- Why: OA-56 withdrew the earlier choice that copied slot 2's set over the boot card's.
- You would notice: an offer after the move back.
- Sources: per_device_config_plan.md §4.8, §7 (l.553), §10 open finding 3; LIBRARY-FORMAT.md §10 ("Proposed with OA-56, open").

**A12. (Proposed) A notice for a held switch, and two clean-ups around it.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** not implemented: no held-switch notice, no dropping of a pending switch, no play-journal flush at a switch (per_device_config_plan.md §4.4, §10 open findings 8 and 9).
- Decided (proposal, marked "to mark for owner audit"): a switch held during a game shows "Switching after the game closes" with an offer to close the game; a held "Yes" whose new card is pulled before the switch is dropped; at a switch, the old card's pending play-journal lines are written into its gamelists first.
- Why: today the held switch is silent, and the old card's play counts would be left behind.
- You would notice: the notice, and play counts kept on the old card.
- Sources: per_device_config_plan.md §10 open findings 8 and 9 (l.703-704).

**A13. The Storage Drive setting's key name and row.** DEFAULT
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: Settings > Storage > Storage Drive, stored as `persist.gammaos.nano.storage.drive` (name proposed), listing Internal Storage and every drive with free space and what it holds; setup's "keep files on the microSD card" sets it to the card.
- Why: OA-60 confirmed one Storage Drive setting (one storage drive plus the boot drive, for now). Only the key name, marked "name proposed", and what the row lists are still open.
- You would notice: one row instead of two.
- Sources: usb_storage_plan.md §2 (l.61-62), question 3 (l.118); DECISIONS.md OA-60 "USB storage plan Q3" (l.1359); TODO.md l.57.

## 2. SSH and security (11 ATTENTION, 1 DEFAULT)

**A14. SSH starts on in dev builds and off in release builds, with the same `thimsy` password in both.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: `persist.thimsy.ssh.enabled` unset means on in dev and off in release; `persist.thimsy.ssh.any_network` unset means LAN only; dev builds use the `thimsy` default too.
- Why: a known password is acceptable only while SSH is off unless the user turns it on; this also fixes dev builds' empty password, which dropbear refuses.
- You would notice: release users must turn SSH on in Settings.
- Sources: DECISIONS.md OA-3 "decided autonomously within OA-3" (l.1093); W7-SSH-4 (l.1187); W7-PREFS-R3 (l.1268).

**A15. The LAN-only rule uses BusyBox `tcpsvd` and a small shell gate, not a firewall.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept: by default only devices on the LAN can connect over SSH.
- Decided: `tcpsvd` runs `dropbear -i` once per connection behind a sh gate that reads `TCPREMOTEADDR`; it fails closed; a bare IPv4 address (no port) is accepted, a bare IPv6 address is not handled.
- Why: the RK3566 kernel config is not in the repo, the image has no nft or iptables, and this is testable in the fake root with no kernel option.
- You would notice: nothing, unless a parse problem refuses a LAN connection.
- Sources: W7-SSH-1 (l.1184), W7-SSH-11 (l.1194).

**A16. The image keeps a locked `/etc/shadow`; SSH binds a generated copy only while it runs.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: the read-only root keeps Buildroot's shadow (root locked on release); D50ssh binds a copy from `/run` over it only while SSH runs, and deletes it only after the unmount succeeds. This departs from OA-3's work text (the hash baked into the image), and dev images' serial-console root password stays empty.
- Why: no root password exists while SSH is off, the release checks are untouched, and your own hash applies with no rebuild.
- You would notice: nothing over SSH; on a dev image's serial console, root has no password.
- Sources: W7-SSH-2 (l.1185), W7-SSH-10 (l.1193), W7-C-3 (l.1247).

**A17. The default password hash is a fixed constant.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: a SHA-512 crypt of "thimsy" with the fixed salt "ThimsyDefault", stored in D50ssh and checked by a test.
- Why: reproducible builds; the password is public anyway; no plaintext on disk.
- You would notice: nothing.
- Sources: W7-SSH-3 (l.1186).

**A18. A bad custom password file locks password login instead of falling back to `thimsy`.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: your hash is one line in `/storage/.config/thimsy/ssh/root.hash` (mode 0600; missing means the default); a link, an empty file or anything that is not a crypt hash locks the password. Key logins still work.
- Why: fail closed.
- You would notice: after a damaged file, password login is refused until "Restore default password".
- Sources: W7-SSH-4, W7-SSH-5 (l.1187-1188).

**A19. Root's home and `authorized_keys` live on the card's ext4 data partition.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: `/storage/.config/thimsy/home/root/.ssh/authorized_keys`, bound over `/root` on dev builds and on release builds with SSH on; links are refused and modes reset each boot; turning SSH on after boot runs a new `S00base home` action.
- Why: dropbear reads `~/.ssh`, and keys survive updates.
- You would notice: anyone who can write the card's data partition (a Linux PC) can add a key.
- Sources: AUDIT.md wave 3 (a) 5 and wave 3 note (l.55, l.68); DECISIONS.md gfix-6, GF2-6 (l.977); W7-SSH-6 (l.1189).

**A20. Turning SSH off leaves open sessions running; at most 10 connections.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: stopping SSH ends the listener only; `tcpsvd -c 10`.
- Why: matches the old dropbear behaviour, and limits memory on 1 GB devices.
- You would notice: an SSH session already open survives switching SSH off.
- Sources: W7-SSH-7 (l.1190).

**A21. Secrets in the settings store.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** changed. The ScreenScraper developer credentials must not be readable on the device by anyone: not through thimsy-prop get, list or watch, logs or files. `persist.gammaos.scraper.ssdevid` and `ssdevpw` are dropped (coordinator, for owner audit), so the only copy is the obfuscated one compiled into Nano (OA-59); done on step/w20-audit. Other secrets (the user's account, the TGDB key) stay as decided.
- Decided: `thimsy-prop list` and `watch` redact values by key-name heuristics, `get` does not; `persist.props` is mode 0600; `install.json` on a user-writable partition can add only `ro.thimsy.install.*`. The removable-card exposure is noted in the plan.
- Why: keep secrets out of logs, and keep a card file from setting system keys.
- You would notice: nothing.
- Sources: AUDIT.md waves 1-2 (a) 10 (l.20); DECISIONS.md G1a-9, G1a-10, G1a-12 (l.379-382), I46 (l.342).

**A22. Release builds are recognised by having no root login and no serial getty.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: "release" is inferred from those two facts (G2e-12); root login is locked except in dev targets (G2a-4; OA-3's SSH password is applied only while SSH runs, A16).
- Why: one rule that the release checks and D50ssh share.
- You would notice: nothing; a wrong inference would leave dev services on or off.
- Sources: AUDIT.md waves 1-2 (a) 8 (l.18); DECISIONS.md G2a-4 (l.416), G2e-12 (l.509), I37 (l.333).

**A23. The D-Bus activation helper stays setuid root in every image.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: `usr/libexec/dbus-daemon-launch-helper` stays in every tier root (root:root 4750), even on devices without Bluetooth.
- Why: Buildroot's permissions table names it and the build fails without it; nothing runs it without `dbus-daemon`.
- You would notice: nothing; it is one more setuid file on images without D-Bus.
- Sources: W7-BT-9 (l.1207).

**A24. The ScreenScraper software name sent is `thimsy-os`.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept: the software name is `thimsy-os`.
- Decided: the scraper identifies itself as `thimsy-os` with your developer credentials.
- Why: matches the project's name.
- You would notice: nothing, but it must match what your ScreenScraper developer account expects.
- Sources: DECISIONS.md OA-59 (l.1350).

**A25. SSH implementation details.** DEFAULT
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: SSH tests live in `test_rcs.py` with a new `sha_crypt.py` (W7-SSH-8); a start counts as failed only when `tcpsvd` exits non-zero within the start window (W7-SSH-9); commit 4444bbb was made from the index because of `core.fileMode=false` (W7-SSH-12).
- Why: reuse of the fake root; a test fake that exits 0; git's mode handling.
- You would notice: nothing visible.
- Sources: DECISIONS.md l.1191, l.1192, l.1195.

## 3. Per-device emulator sets, saves and systems (8 ATTENTION, 9 DEFAULT)

**A26. "Copy emulator settings from another device" copies across platforms only what the definitions mark compatible.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: copying an Android set to Linux (or back) copies only emulators whose definitions mark their settings files compatible; the rest are skipped and listed.
- Why: Android and Linux builds of an emulator often use different config formats or values.
- You would notice: a list of skipped emulators after a cross-platform copy.
- Sources: DECISIONS.md OA-55 Q7 (l.1318); per_device_config_plan.md §4.5, §9 Q7 (l.647); LIBRARY-FORMAT.md 4.24, §10 (l.718); TODO.md l.372.

**A27. Quick Resume's preview uses RetroArch's save and system folders.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: the preview, which runs the core inside Nano, uses the save and system folders from this device's `retroarch.cfg` (the save folder beside the ROM as shipped), not `/data/system/nano_cache`.
- Why: files a core keeps itself (Sega CD `scd_U.brm`, Saturn backup RAM, Beetle memory cards) are then not split in two.
- You would notice: Quick Resume sees the same saves as the game.
- Sources: DECISIONS.md OA-55 review finding 5 (l.1335); per_device_config_plan.md §5.6 (l.489), §10 item 5 (l.687); TODO.md l.372.

**A28. Migration from a shipped Android build: the card's old emulator settings become this device's card set.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: the device's own set is made only from its own files. The emulator settings shipped builds kept on the card (`retroarch.cfg`, `config/`, user `autoconfig/` and the folder emulators' files) are copied card to card into `devices/<id>/` at the first "Yes" for that card. RetroArch's large folders (thumbnails, downloads) stay where they are and are pointed at. Nothing from a card is written into the device's own files.
- Why: OA-56, a card never changes the device's own data; this replaces an earlier copy that overwrote settings changed on the device.
- You would notice: after the update, with the card out, the device runs on the settings it held itself.
- Sources: DECISIONS.md OA-56 coordinator note (l.1347); per_device_config_plan.md §6.1 step 4 (l.506), §7 (l.550), §10 item 8 (l.690); LIBRARY-FORMAT.md 4.17, §10 (l.719); TODO.md l.372.

**A29. Migrated music playlists go to the device's own folder, not the card.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** changed: migrated music playlists go to the card (OA-48), not the device.
- Decided: user playlists from `nano_music.json` are written to the device's `Thimsy/playlists/` on internal storage; a name already taken becomes `<name> (<model name>).m3u8`. This departs from OA-48, which moved them to the card.
- Why: under OA-56 they are the device's data, and a card in use shows its own beside them.
- You would notice: old playlists stay on the device, not on the card.
- Sources: per_device_config_plan.md §6.1 step 7 (l.509), §7 (l.550); LIBRARY-FORMAT.md 4.22 (l.438), §10 (l.719).

**A30. The compatibility floor is kept for `names.json`, `index.json` and the ES-DE labels.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** changed: the compatibility floor is dropped (OA-55 Q12); Linux writes `names.json`, `index.json` and its scrape data normally (LIBRARY-FORMAT.md 1.4, 4.11).
- Decided: until the first Thimsy Android release that carries the card-contract changes has written a card, Linux never rewrites `names.json` or `index.json` in place, keeps every Android label, keeps its scrape index on internal storage (titles in gamelist `<name>`, art in `downloaded_media`), and `format.json` stays at major 1. OA-55 Q12 dropped the floor only for the per-device files.
- Why: shipped Android builds read no format version and would misread a changed file.
- You would notice: nothing; scraping on Linux before the floor keeps its index on the device.
- Sources: DECISIONS.md interop Q12 (l.1140), W7-INTEROP-5, W7-INTEROP-7 (l.1230, l.1232); LIBRARY-FORMAT.md 1.4, §10 (l.718); per_device_config_plan.md §10 item 8; TODO.md l.372.

**A31. Linux RetroArch screenshots stay on internal storage.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: screenshots are not written to the card.
- Why: keeps `ROMs/` clean.
- You would notice: Linux screenshots do not travel with the card.
- Sources: DECISIONS.md W7-INTEROP-10 (l.1235); LIBRARY-FORMAT.md §10.
- Replaced 2026-12-28 (CU-CARD-FILES-11): beside the game on the card, as on Android.

**A32. Linux's default cores match the Cube's, except PlayStation.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** deferred: Linux's default emulators and cores are decided later; the Linux build mainly targets low-end devices, so its defaults will probably differ from the RG Cube's. Today's table is a placeholder (linux_handheld_plan.md section 6.2).
- Decided: on RK3566, Linux uses the Cube's (Large) RetroArch default core for every system except PlayStation (`pcsx_rearmed` instead of `mednafen_psx_hw`); N64, DS and Dreamcast differ because Android's defaults are Android-only apps. The Linux core defaults are their own column.
- Why: the same core keeps saves and behaviour the same between devices.
- You would notice: PlayStation runs a different core on Linux.
- Sources: DECISIONS.md Q10 answered (l.210-215), D12 (l.94).

**A33. Arcade core by RAM, and no second PlayStation memory card.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** deferred: Linux's default emulators and cores are decided later; the Linux build mainly targets low-end devices, so its defaults will probably differ from the RG Cube's. Today's table is a placeholder (linux_handheld_plan.md section 6.2).
- Decided: `mamearcade` is the arcade default on 2 GB images and `mame2003_plus` on 1 GB; `pcsx_rearmed_memcard2 = "none"` on Linux. (Q10's MAME `cfg/` part was replaced by OA-55 Q24.)
- Why: `mamearcade` is about 257 MB and tight in 1 GB (guess); card 2 would leave a file beside the ROMs for one core only.
- You would notice: 1 GB devices need MAME 2003-Plus ROM sets, 2 GB devices current MAME sets.
- Sources: DECISIONS.md "Q10's three small choices" (l.187-192).

**A34. A trailing `.` in a chip serial is written as `_` in the set's id.** DEFAULT
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: in `<platform>-<serial>`, a trailing `.` becomes `_`.
- Why: FAT and exFAT drop a trailing dot from folder names.
- You would notice: nothing visible.
- Sources: per_device_config_plan.md §1, §10 item 8 (l.690); LIBRARY-FORMAT.md 4.24 (l.448), §10 (l.718); TODO.md l.372.

**A35. Per-device picks on the card (`picks.json`) wait for phase 3.** DEFAULT
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: phase 2 does local picks only; `picks.json` on the card comes in phase 3, after the linux-next rework.
- Why: the wave 8 pick code must be reworked first.
- You would notice: nothing visible.
- Sources: DECISIONS.md OA-56 coordinator note (l.1347); per_device_config_plan.md §8 phase 3 (l.628); LIBRARY-FORMAT.md 4.25 (l.501), §10; TODO.md l.364, l.367.

**A36. No play journal on the card.** DEFAULT
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: play starts are recorded on the device and flushed to the card's gamelists when the card is present.
- Why: starts made with the card out are of games not on that card.
- You would notice: nothing visible.
- Sources: DECISIONS.md interop Q6 (l.1139); per_device_config_plan.md §2.5 (l.197); LIBRARY-FORMAT.md l.7.

**A37. Nobody rewrites `systems.json` unless every launch field stays byte-identical.** DEFAULT
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: Linux does not write `systems.json` until its writer keeps every system's launch fields verbatim; the same rule now binds Android.
- Why: Android rebuilds the file from structs, and the two writers would ping-pong.
- You would notice: nothing visible.
- Sources: DECISIONS.md W7-INTEROP-4 (l.1229); LIBRARY-FORMAT.md 4.8, §10.

**A38. `card.json` is written only where `emulator_config/` already is.** DEFAULT
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: `card.json` goes only where `emulator_config/` exists or Linux creates it for its own data; aliases are objects `{id, kind, platform, source, first, last}`, and a writer's `contract` field marks the floor.
- Why: an ES-DE-only card should not gain a folder that Android's foreign-card check might react to.
- You would notice: nothing visible.
- Sources: DECISIONS.md W7-INTEROP-6, W7-INTEROP-8 (l.1231, l.1233); LIBRARY-FORMAT.md §10.

**A39. Card-contract format choices.** DEFAULT
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: LIBRARY-FORMAT.md lives at the repo root (W7-INTEROP-1); path form (d) is written `/storage/%CARDID%/<rel>` and `%CARDID%/<rel>` is also read (W7-INTEROP-14); schemas of new Thimsy files are strict, those of Android files already in use allow unknown fields, and readers never refuse a file for an unknown field (W7-INTEROP-16).
- Why: one shared contract doc; match what `systems.json` already writes; forward compatibility.
- You would notice: nothing visible.
- Sources: DECISIONS.md l.1226, l.1239, l.1241; LIBRARY-FORMAT.md §10.

**A40. What remains of D8, the card contract.** DEFAULT
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: `/storage/<VOLID>` is the canonical card path on Linux; exFAT recommended, FAT32 accepted. (Its sharing set and `systems.linux.json` were replaced by OA-46 to OA-55.)
- Why: section 7 of linux_handheld_plan.md.
- You would notice: nothing visible.
- Sources: DECISIONS.md D8 (l.56-61).

**A41. Linux paths for emulator definitions (proposed).** DEFAULT
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: shipped definitions in `/usr/share/thimsy/emulators/`, user ones in `/storage/.config/thimsy/emulators/`.
- Why: read-only image for shipped files, the data partition for yours.
- You would notice: nothing visible.
- Sources: user_emulators_plan.md §1 (l.188); per_device_config_plan.md §2.8.

**A42. Linux core library names follow the Android buildbot.** DEFAULT
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: recipes name cores as Android does (`mednafen_vb`, not ROCKNIX's `beetle_vb`); an alias column in `mods/retroarch-cores.txt` covers real differences.
- Why: fewer aliases, fewer mistakes.
- You would notice: nothing visible.
- Sources: DECISIONS.md "Linux core library names" (l.194-199).

## 4. Build and licensing (8 ATTENTION, 4 DEFAULT)

**A43. Repositories and licences (D6).** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: everything lives in this fork under `linux/` (a BR2_EXTERNAL tree). MIT for Thimsy's code and FlipBase's files; `libthimsy/` a second MIT area; `linux/gpl/` holds copyleft material under each item's own licence (GPL-2.0 kernel, U-Boot and ROCKNIX imports, GPL-3.0 RetroArch patches, zlib SDL patches); the rest stays Apache-2.0; sources published as `git archive` tarballs and the whole repo at each release tag. Can be split out later with `git subtree split`.
- Why: one commit versions Nano, the shared lists and the image; directory-level licences that `legal-info` follows.
- You would notice: what licence each folder carries.
- Sources: DECISIONS.md D6 (l.40-46), I5, I9, I41 (l.296, l.300, l.337).

**A44. Firmware ships only with a known licence (D24).** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** changed: the device catalog with firmware sourced per device (OA-61 to OA-63). Pulling firmware from the device itself stays a possible later source, not decided.
- Decided: only `linux-firmware` files with a WHENCE licence ship; the rest is to be fetched from the user's own device at install time; a device whose firmware can be neither is left out.
- Why: keeps the image redistributable without makers' blobs.
- You would notice: some devices may lack Wi-Fi or other parts until the installer fetches firmware.
- Sources: DECISIONS.md D24 (l.165-170), G2d-13 (l.488); AUDIT.md waves 1-2 (a) 11 (l.21).

**A45. Only allowlisted assets ship.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** changed: no licence gate on shipping; everything committed ships (the ASSETS.md KEEP-only allow-list no longer applies to committed files). The replacement assets are used where they exist (Urbanist for Gilroy, Barlow for Akrobat and the rest ASSETS.md records); the original ships where an asset has not been replaced yet; replacing the rest is later work (TODO.md). Done in thimsy-data's packaging on step/w20-audit.
- Decided: `thimsy-data` installs only `ASSETS.md`'s KEEP rows; undocumented data files are kept under ATTRIBUTION.md's licences.
- Why: a D16 condition for a public image.
- You would notice: a missing asset shows a fallback.
- Sources: DECISIONS.md I38 (l.334), G2d-12 (l.487); AUDIT.md waves 1-2 (a) 11 (l.21).

**A46. `nano/NOTICE` declares GPL-2.0+ for the Kanji table and AC-3.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: GPL-2.0+ for `NanoOskKanji.h` (SKK-JISYO) and for liba52/NanoAc3, the latter only with `NANO_WITH_AC3=ON`.
- Why: an honest licence for those parts (I41).
- You would notice: nothing visible; the Linux Nano binary carries GPL parts.
- Sources: DECISIONS.md gfix-9 (l.799); AUDIT.md wave 3 (a) 6 (l.55).

**A47. Nano's XMB fonts: Barlow Semi Condensed under Akrobat's file names.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: `thimsy-data` installs Barlow Semi Condensed Medium and SemiBold (OFL-1.1) as `nano_xmb/fonts/akrobat-{regular,semibold}.ttf`, with `Barlow-OFL.txt`, exactly as Android's `mods/50-nano.sh` does (same files, same sha256s, held equal by a test), from full-URL downloads not yet tried in Buildroot. These are Nano's own XMB fonts, not the ES-DE theme's; OA-1 already decided the theme's font swap.
- Why: Nano's XMB loads those file names; Akrobat is denied and cannot ship.
- You would notice: Nano's XMB menu text in Barlow Semi Condensed, as on Android.
- Sources: DECISIONS.md gfix-10 (l.800); AUDIT.md wave 3 (a) 6 (l.55).

**A48. The RK3566 hardware pack is publishable.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: G2a-9 treats the RK3566 hardware pack as fine to publish.
- Why: what it contains passed the licence checks.
- You would notice: nothing visible.
- Sources: DECISIONS.md G2a-9 (l.421); AUDIT.md waves 1-2 (a) 8 (l.18).

**A49. A public alpha, as a GitHub pre-release, on conditions (D16).** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: public once the legal-info sources, the Buildroot tarball, the `linux/` tree and `git archive` of the repo at the tag are published beside it, FlipBase's notice and a "based on FlipBase, with device patches from ROCKNIX; not affiliated" line are in place, every imported patch has a provenance line, and no asset marked REPLACE or ASK ships; release targets only. Note: its SSH condition ("dropbear off or key-only, root password locked") now reads as OA-3's off-by-default switch with the known password.
- Why: later waves need testers, and an SD-only alpha cannot harm a unit.
- You would notice: the alpha is public.
- Sources: DECISIONS.md D16 (l.114-120), I37, I38, I41 (l.333-337).

**A50. FlipBase is taken by a subtree merge with its history.** DEFAULT
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: `git merge --allow-unrelated-histories -X subtree=linux` at a pinned commit; Thimsy's files win except licence files: FlipBase's `LICENSE` kept as `LICENSE.FlipBase`, its `NOTICE` kept.
- Why: keeps FlipBase's history and credit.
- You would notice: nothing visible.
- Sources: DECISIONS.md D19 (l.136-142), I42 (l.338).

**A51. One card assembler for the installer and the published images (D13).** DEFAULT
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: a Rust crate in the installer engine makes both the installer's cards and the plain `.img.zst` files; `genimage` until Phase 4, checked by `gpt_check.py`.
- Why: about 83 products would make about 66 GB of images per release (guess).
- You would notice: nothing visible.
- Sources: DECISIONS.md D13 (l.99-105).

**A52. Image structure: a userland per CPU tier, GPU packs, a hardware pack per family (D25).** DEFAULT
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: as written, with a fallback to one full Buildroot tree if GPU packs cannot be built per tier.
- Why: about 10 to 20 h for a full rebuild instead of 30 to 60 (guess).
- You would notice: nothing visible.
- Sources: DECISIONS.md D25 (l.172-177).

**A53. A separate `thimsy-linux` WSL2 distro on D:.** DEFAULT
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: at `D:\WSL\thimsy-linux`, apart from `thimsy-aosp`.
- Why: keeps host packages and disk apart from the Android build.
- You would notice: nothing visible.
- Sources: DECISIONS.md "Build distro" (l.201-206).

**A54. The second review's five rules are accepted (D17).** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** changed: cards may be cloned; a clone counts as the same card. With two clones in one device, one wins and the other is ignored: the one attached first, or at start the one in the lower slot (coordinator, for owner audit). Done in thimsy-session's `VolumePolicy` (step/w20-audit-next, uncompiled) and the docs.
- Decided: all five, with the `/storage/roms` clause moot: (1) two drives with the same volume id (cloned from one image) are refused, so neither is used, with a message; (2) `dirsync` on both filesystems; (3) the fsck rule (vfat only when dirty, exFAT when flagged or not cleanly unmounted), since changed by OA-13: a check only when the filesystem says it is dirty; (4) a per-game emulator that is in the image but off in the device's profile falls back to the system default; (5) emulator definitions are imported from internal storage and from the ES-DE Drive, always through the import screen. OA-55 Q21 settles where definitions live (this device's set on the card, used only after the import screen accepts them); the import folders overlap appendix P1 D11. Still yours to confirm: rules 1, 2, 4 and what is left of 5.
- Why: each was the reviewed recommendation.
- You would notice: a cloned card next to its twin makes neither drive usable; a game set to an emulator the profile turned off runs on the system's default.
- Sources: DECISIONS.md D17 (l.122-127), OA-13 (l.1112), OA-55 Q21 (l.1330); linux_handheld_plan.md decision 17 (l.1500), §7.3; usb_storage_plan.md "Risks" (l.111).

## 5. PortMaster and research recommendations (3 ATTENTION, 4 DEFAULT)

**A55. PortMaster lives in an ext4 image file on the ROM partition.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: `Thimsy/PortMaster.img`, loop-mounted at `/storage/ports` by thimsy-session; a plain folder is the fallback. *Replaced by the owner, 2026-12-30: ordinary folders in `ROMs/ports` (CU-PORTS-FOLDERS).*
- Why: the ROM partition is exFAT and `noexec`; an ext4 image keeps ports' symlinks and exec bits.
- You would notice: one large file on the card; a damaged image affects every port (an fsck round trip is in the device test).
- Sources: DECISIONS.md OA-55 Q22 (l.1331); per_device_config_plan.md §2.5, §9 Q22 (l.662); LIBRARY-FORMAT.md 4.20 (l.421), §10 (l.718); portmaster.md §5 (l.237), §9 Q1 (l.318); TODO.md l.372.

**A56. A small root broker for ports' `sudo` calls (`pm-esudo`).** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided (proposal): ports' `$ESUDO` runs a Thimsy client; the session only mounts squashfs runtimes from `PortMaster/libs/` onto `nano`-owned folders in `$HOME`, read-only with `nosuid,nodev`, refusing links, and unmounts them when the port's process group ends. Everything else runs unprivileged, the GUI included.
- Why: Nano and games run as `nano` with no new privileges, but ports mount runtimes.
- You would notice: nothing, unless a port needs another root action, which then fails.
- Sources: portmaster.md §3.5; DECISIONS.md W7-RES-1 (l.1272).

**A59. Software video decode for the alpha; hardware decode after it.** ATTENTION
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** changed: the Linux build uses hardware video decoding (the V4L2 request API: H.264 on Hantro, HEVC and VP9 on rkvdec where the kernel has them), with software decoding only as the fallback; not deferred past the alpha.
- Decided (recommended): the alpha decodes in software at snap sizes; H.264 on the Hantro block comes after the alpha, HEVC and VP9 once the VDPU346 driver reaches the imported kernel.
- Why: OA-24 allows software decode at snap sizes, and hardware decode needs out-of-tree FFmpeg patches today.
- You would notice: large theme or snap videos may use more CPU or stutter on the alpha.
- Sources: media-decode.md §10 ("Not decided here, for the coordinator", l.153); DECISIONS.md W7-RES-2 (l.1273).

**A61. FFmpeg's libraries are linked into Nano behind a player-level interface.** DEFAULT
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: FFmpeg libraries in Nano, behind a player-level `nanoplat` media interface (Android code moved verbatim); hardware decode via the V4L2 request API; not libmpv, ffplay, rkmpp or GStreamer.
- Why: smallest change for a verbatim Android move; one decoder for video and music.
- You would notice: nothing visible.
- Sources: media-decode.md §10; DECISIONS.md W7-RES-2 (l.1273).

**A62. libarchive for archive browsing.** DEFAULT
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: libarchive (BSD) with zlib and liblzma, behind the unchanged `nanoarc` API; it also replaces the theme-install `unzip`; guard PPMd and very large dictionaries before the alpha.
- Why: one library for zip and 7z, no RAR licence issue.
- You would notice: nothing visible.
- Sources: archive-and-manuals.md §9; DECISIONS.md W7-RES-3 (l.1274).

**A63. PDF manuals through Poppler out of process.** DEFAULT
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided: first ES-DE's `es-pdf-convert` built by an MIT Thimsy recipe, behind a new `nanoplat` PDF interface, with PDFium kept on Android; `thimsy-pdf-render` only if page turns are too slow. (PDFium for Linux later is an open question: appendix P11.)
- Why: Poppler in-process would change Nano's licence.
- You would notice: nothing visible, unless page turns are slow.
- Sources: archive-and-manuals.md §9 item 2; DECISIONS.md W7-RES-3 (l.1274).

**A64. PortMaster paths and glue (proposals).** DEFAULT
- **Answered (`DECISIONS.md` OA-64, 2026-11-29):** kept as written.
- Decided (proposal): `/roms/ports` is a link in the root to `/storage/ports`; one-folder layout (`HM_*_DIR=/roms/ports`); `PM_CAN_MOUNT=N`; `CFW_NAME=Thimsy` from `/etc/os-release`; Thimsy's own MIT `control.txt` and `mod_Thimsy.txt`, copied again at each start; the image mounted `exec,nosuid,nodev` when the card is adopted; `/dev/uinput` as `root:uinput` 0660.
- Why: matches what ports and ROCKNIX expect, without root.
- You would notice: nothing visible.
- Sources: portmaster.md §3.2 to §3.6.

## 6. Card image and boot (6 ATTENTION, 4 DEFAULT)

**A65. First boot repartitions the boot card.** ATTENTION
- Decided: D60firstboot moves the backup GPT to the card's end, creates the games entry 2 MiB after the last image entry (GF2-1; since W7-CARD-1 that is entry 6 at 2411 MiB, behind the info entry) with `sfdisk --force`, formats it and retypes it. This is the one place Linux writes a partition table.
- Why: the image stays small; the games drive fills the card.
- You would notice: the first boot takes longer; a power cut there is the risk point.
- Sources: AUDIT.md waves 1-2 (a) 3 (l.13); DECISIONS.md G2e-6, G2e-7 (l.503-504), GF2-1 (l.972), W7-CARD-1 (l.1171).

**A66. How the boot disk is found.** ATTENTION
- Decided: S00base finds it from the mounted root first, then `root=PARTUUID=`, then `root=/dev/NAME`, and never guesses a PARTUUID that matches two partitions; an eMMC boot gives a tmpfs `/storage`. Init and the session act only on the boot disk.
- Why: it decides which disk every later write touches.
- You would notice: nothing, unless detection is wrong.
- Sources: AUDIT.md waves 1-2 (a) 4 (l.14); DECISIONS.md G2e-1, G2e-4 (l.498, l.501), I40 (l.336).

**A67. Which partitions Linux mounts as drives.** ATTENTION
- Decided: only vold's types (basic data, Linux data) are drives; on the boot disk only the one named "games"; Linux reserved and Linux home are never mounted; the info entry is retyped Linux reserved after first boot (confirmed by OA-33).
- Why: keeps Linux off Android's and the boot card's own partitions.
- You would notice: nothing.
- Sources: AUDIT.md waves 1-2 (a) 6 (l.16); DECISIONS.md G3b-5 (l.538), G2b-1 (l.433), W7-CARD-3 (l.1173).

**A68. A 1 MiB tail on every image and a 2 MiB gap before games.** ATTENTION
- Decided: images end 1 MiB after the last entry, and games starts 2 MiB after it, enforced by `gpt_check`.
- Why: writing the image again over a used card then leaves the old library's start intact, so D60 keeps it (OA-7).
- You would notice: nothing; hard to change once cards exist.
- Sources: AUDIT.md wave 4 (a) 6 (l.81); DECISIONS.md GF2-1 (l.972); W7-CARD-1 (l.1171).

**A69. The README on a fresh card's info drive.** ATTENTION
- Decided: `README.TXT` says what the card is, that the games drive appears after the first start and this drive then hides, not to format or Android-"set up" the card, and how to start again; per device (model, release, id), ASCII with CRLF.
- Why: it is the only thing a PC or phone user sees on a fresh card.
- You would notice: the text itself.
- Sources: DECISIONS.md W7-CARD-4 (l.1174).

**A70. Pinned GUIDs are replaced by random ones in the shell init.** ATTENTION
- Decided: D60firstboot step R does it, on every boot until no pinned GUID is left, on the boot card only, before any other D60 write, never touching games or an eMMC.
- Why: D60 already owns boot-card GPT writes and power-cut safety; no C++ needed.
- You would notice: nothing; it writes the partition table again on a card's first boot.
- Sources: DECISIONS.md W7-CARD-8 (l.1178).

**A71. The info drive is a FAT12 stub written by Thimsy's own tool.** DEFAULT
- Decided: FAT12, label THIMSY-INFO, only README.TXT, written byte by byte by `tools/card_image.py`.
- Why: every OS mounts FAT12 with no prompt; no host dosfstools; byte-identical rebuilds.
- You would notice: nothing visible.
- Sources: DECISIONS.md W7-CARD-2 (l.1172).

**A72. How pinned GUIDs are made.** DEFAULT
- Decided: uuid5 from `thimsy:gpt` and `<release>:<device>:...` (W7-CARD-5); added at build time into `cards/<id>/genimage.cfg`, never in board files (W7-CARD-6); the release comes from `THIMSY_VERSION`, else build.props, else `0.0.0-dev`, and strings with spaces or colons are refused (W7-CARD-7).
- Why: deterministic per release and device; version 5 lets D60 tell pinned from random.
- You would notice: nothing visible.
- Sources: DECISIONS.md l.1175-1177.

**A73. No boot-argument change for the GUID swap.** DEFAULT
- Decided: boot.cmd reads entry 3's PARTUUID each boot; the test fake models BLKPG not refreshing PARTUUIDs.
- Why: nothing else depends on the old values.
- You would notice: nothing visible.
- Sources: DECISIONS.md W7-CARD-9 (l.1179).

**A74. Partition names and the games drive.** DEFAULT
- Decided: GPT names `uboot`, `boot`, `root`, `data`, `games` (plus `info`); data typed Linux home; games made at first boot (reserved, formatted exFAT with label `THIMSY`, then retyped basic data).
- Why: clear names; Android never sees a half-made drive.
- You would notice: the games drive's label on a PC.
- Sources: DECISIONS.md I7, I39 (l.298, l.335).

## 7. Feature scope and devices (6 ATTENTION)

**A75. What the first Linux release leaves out (D10, with I44).** ATTENTION
- Decided: the alpha runs RetroArch only, with its library on the card's games drive; v1 has no Nano Quick Menu over a game, no Quick Resume, no DS player and no media apps. (OA-16 and OA-24 since added archives, manuals, video and music to the alpha.)
- Why: each is large and none is on the path to a booting, interoperable v1.
- You would notice: those features are missing on Linux.
- Sources: DECISIONS.md D10 (l.70-76), I44 (l.340).

**A76. Network shares and RGB light follow are Android-only for Linux v1.** ATTENTION
- Decided: Shares and RGB follow stay firmware-only for v1.
- Why: scope.
- You would notice: no network shares or RGB lighting on Linux v1.
- Sources: DECISIONS.md I32 (l.328).

**A77. Package profiles on Linux (D12).** ATTENTION
- Decided: Small, and Medium on 2 GB devices; no Large or Ultra on RK3566 and H700; one superset image per device; Small does not gain Flycast; the installer writes the profile to `thimsy/install.json` and the first-boot wizard preselects it.
- Why: Dreamcast needs 2 GB; Small is the 1 GB floor.
- You would notice: which systems a device offers.
- Sources: DECISIONS.md D12 (l.92-97).

**A78. No real ES-DE app on Linux for v1 (D9).** ATTENTION
- Decided: Nano's ES-DE theme only; a real ES-DE stays a Phase 8 option.
- Why: a second frontend and a second gamelist writer for no v1 feature.
- You would notice: ES-DE's own app is not available on Linux.
- Sources: DECISIONS.md D9 (l.63-68).

**A79. Coverage order and a per-product status instead of a support claim (D26).** ATTENTION
- Decided: waves 0 to 4, wave 3 (bootloader writing) deferred, AMD64 QEMU only later (aarch64 `virt` first, I8), and a per-product status page.
- Why: SD-boot devices first, and an honest status per product.
- You would notice: what the project says it supports.
- Sources: DECISIONS.md D26 (l.179-185).

**A80. Panel variants chosen by a typed installer question (D14, Q32).** ATTENTION
- Decided: on H700 and on RK3326 EE clones, a variant per panel (and DDR type), picked by installer questions with pictures, with a wrong-panel recovery; automatic only where a panel id can be read.
- Why: no known way to detect the panel.
- You would notice: an extra installer question on those devices.
- Sources: DECISIONS.md D14 (l.107-112), Q32 (l.239-244).

## 8. Bluetooth, kernel and hardware (5 ATTENTION, 10 DEFAULT)

**A81. The ARC-D is marked as having Bluetooth, the ARC-S as not.** ATTENTION
- Decided: every board device JSON must state `bluetooth` (qemu-virt false); ARC-D true and ARC-S false, from a guess at Anbernic's specification. If Phase 0 finds no controller, D35bluetooth exits 3 and Nano turns the switch off.
- Why: the value decides what goes into the root.
- You would notice: whether the Bluetooth switch is offered.
- Sources: DECISIONS.md W7-BT-3, W7-BT-4 (l.1201-1202).

**A82. Bluetooth is off by default.** ATTENTION
- Decided: D-Bus and bluetoothd start only when the device has Bluetooth and the user turns it on (`persist.thimsy.bluetooth.enabled=1`); the root size growth is not measured.
- Why: no D-Bus at boot, for the boot time.
- You would notice: Bluetooth must be turned on in Settings.
- Sources: AUDIT.md wave 5 (a) 3 (l.98); DECISIONS.md linux-ux-10, linux-ux-11 (l.1053-1054).

**A83. The ARC's hotkey is a guess.** ATTENTION
- Decided: the ARC's home key maps to BTN_MODE and is the hotkey, where ROCKNIX maps it to KEY_F1; face layout "saturn".
- Why: no hardware to check yet.
- You would notice: which button opens the hotkey menu.
- Sources: AUDIT.md waves 1-2 (a) 12 (l.22) and (b) hardware list; DECISIONS.md G2c-22 (l.467).

**A84. Bluetooth is a pack unpacked per device.** DEFAULT
- Decided: the tier builds BlueZ and D-Bus, a post-build step moves them into `bluetooth.erofs`, and card assembly unpacks it only for devices with Bluetooth (W7-BT-1); a tier lists `bluetooth.fragment` exactly when some device needs it (W7-BT-2); `bt_pack.py` fails on a program needing a pack-only library (W7-BT-5); the `dbus` user stays in every passwd (W7-BT-6); the recipes' boot scripts are deleted (W7-BT-10); pack directories are 0755 (W7-BT-11).
- Why: OA-15 says per device; one tier image serves both kinds.
- You would notice: nothing visible.
- Sources: DECISIONS.md l.1199-1209.

**A85. The QEMU kernel fragment sets every critical option itself.** DEFAULT
- Decided: including `CONFIG_SUSPEND=y` to turn on PM_SLEEP; checked at boot only.
- Why: PM_SLEEP is derived in Kconfig.
- You would notice: nothing visible.
- Sources: DECISIONS.md W7-BT-8 (l.1206).

**A86. "Bluetooth unsupported" comes from `ro.thimsy.device.bluetooth`.** DEFAULT
- Decided: no Nano change; the property comes from the same device JSON that decides the pack.
- Why: one source of truth.
- You would notice: nothing visible.
- Sources: DECISIONS.md W7-BT-12 (l.1210).

**A87. GPU driver tie-break and test protocol (D11, Q12).** DEFAULT
- Decided: on a tie Panfrost wins; Vulkan off on RK3566 and H700 (amended 2026-12-21, CU-GPU-LINUX: PanVK is in the image, off unless a program opts in); the A/B: 30 minutes per system per driver, 20 suspend cycles, 10 cold boots, fewest failures wins.
- Why: Panfrost drops the blob and the EULA, and reached the frontend sooner on FlipBase.
- You would notice: nothing visible.
- Sources: DECISIONS.md D11 (l.78-83), Q12 (l.85-90).

**A88. BL31 on the other families follows ROCKNIX (D18).** DEFAULT
- Decided: upstream TF-A on RK3576, RK3399 and H700; rkbin's on RK3326 and RK3588; Amlogic's FIP on S922X; revisited only if sleep fails.
- Why: the choice known to boot each family.
- You would notice: nothing visible.
- Sources: DECISIONS.md D18 (l.129-134).

**A89. Kernel rules (D22, Q30, Q33, Q34).** DEFAULT
- Decided: a kernel per family as ROCKNIX uses; RK3566 starts from the newest ROCKNIX tag; after six months with no tag, a `next` commit ROCKNIX nightlies built; a family on an unpatched .0 takes the series' last stable point release.
- Why: ROCKNIX's patches stay importable; stable releases carry security fixes.
- You would notice: nothing visible.
- Sources: DECISIONS.md D22 (l.151-156), Q30, Q33, Q34 (l.232-258).

**A90. Input through `thimsy-padd` on every family (D23).** DEFAULT
- Decided: padd everywhere; kernel normalisation only where hiding fails; InputPlumber never ships. Pad identity `Thimsy Gamepad`, vendor 0x5448 (I13).
- Why: one pad identity without D-Bus, udev or GPL-3.0 on the boot path.
- You would notice: nothing visible.
- Sources: DECISIONS.md D23 (l.158-163), I13 (l.304).

**A91. No compositor in front of the home screen (D4).** DEFAULT
- Decided: KMS/GBM with DRM-master hand-off and RetroArch's own menu by hotkey for alpha and v1; an in-process libretro host in Phase 5; a DRM-lease spike; a compositor only if that fails.
- Why: any compositor before the first frame works against the 3 s boot target.
- You would notice: nothing visible.
- Sources: DECISIONS.md D4 (l.33-38).

**A92. Rotation and SDL (Q27, Q28, Q29, I43).** DEFAULT
- Decided: SDL3 with `sdl2-compat` as the only libSDL2; Weston kiosk-shell moves to Phase 5; for the alpha, RetroArch's own rotation settings if the patch fails; SDL standalones built against SDL3 directly, else left out until Phase 5.
- Why: Thimsy builds every standalone itself.
- You would notice: nothing visible.
- Sources: DECISIONS.md Q28 (l.217-223), Q29 (l.225-230), Q27 (l.263), I43 (l.339).

**A127. Pass rules for the deferred hardware questions Q4, Q24, Q25, Q27 and Q31.** ATTENTION
- Decided: each was "Deferred 2026-11-25 by Claude (autonomous; for owner audit)" with a pass rule. Q4 (padd): RetroArch, SDL and `evtest` each see exactly one built-in pad over 20 launches and a suspend and resume; a held button is released within one frame; if an external pad leaks through `hidraw`, emulators launch with `SDL_JOYSTICK_HIDAPI=0`; if hiding fails, the libudev-zero patch, then D23's (b) for that family. Q24 (sleep): at most about 15 mA *(guess)* over 10 minutes, 50 suspend and resume cycles with no hang, power-key wake; if the vendor BL31 fails, rkbin's BL31 is tried before D18 reopens. Q25 (ARC checklist): Wi-Fi joins WPA2 and survives a suspend; Bluetooth pairs a pad, or, if the node is missing, Bluetooth is left out of the ARC's v1 with a note; speaker and headphone switching; panel init waits checked; touch in each corner; sleep per Q24. Q27 (rotation): picture, menus and touch the right way up per v1 emulator, frame time within 5% *(guess)*. Q31 (Odin 2 boot): 10 cold boots, figures stated in the release notes, no target.
- Why: these need the hardware; the rules say in advance what counts as a pass.
- You would notice: the ARC may ship v1 without Bluetooth; sleep drain up to about 15 mA counts as good.
- Sources: linux_handheld_plan.md open questions 4, 24, 25, 27, 31 (l.1548, l.1572, l.1575, l.1591), §17.6 (l.1873+); DECISIONS.md Deferred table (l.265-286). (Q12's protocol is A87.)

**A128. Vulkan rotation on the Qualcomm families: a compositor per game first (Q35).** DEFAULT
- **Replaced by your decision of 2026-12-22** ("panels mounted sideways is a common issue. Let's fix that in the OS rather than accept it"; DECISIONS.md CU-TURN). The plane hook turns Vulkan on every family, Qualcomm included (there by its copy, unless a plane's test commit passes); there is no compositor per game. No device has shown it yet. One case is still open: RetroArch's own menu and messages on H700, RK3326 and S922X (CU-TURN-5). Wave 3 measures it there. The rest of this entry is the old plan.
- Decided: "Deferred 2026-11-25 by Claude (autonomous; for owner audit)", wave 3. Default for each Qualcomm family: a compositor per game, gamescope evaluated first, Weston's kiosk-shell second; a Mesa `wsi_display` rotation patch or a present-time Vulkan layer only if both cost too much. Test on the Odin 2 Portal with a Vulkan and a GLES standalone; pass is the right orientation, touch included, at most 5% frame-time cost *(guess at the threshold)*; the cheapest passing option becomes the family's display setting.
- Why: ROCKNIX maintains gamescope with DPU-rotation patches; no compositor sits in front of games today (D4).
- You would notice: nothing visible until wave 3.
- Sources: linux_handheld_plan.md open question 35 (l.1603); DECISIONS.md Deferred table, Q35 (l.278).

**A129. RK3566 uses rkbin's BL31 for now, not the FlipBase TF-A you chose (G2a-17).** ATTENTION
- Decided: until Phase 0, RK3566's BL31 is rkbin's, with rkbin's DDR blob as TPL. This is a temporary departure from your D18 answer ("use the FlipBase TF-A": the unit's own vendor BL31 with FlipBase's pm-config patch, never redistributed).
- Why: the build needs a BL31 before Phase 0 can test the vendor one on the device.
- You would notice: nothing yet; it bears on deep sleep (Q24) and on what binary blobs the image carries.
- Sources: DECISIONS.md D18 (l.17), G2a-17 (l.429), open item (l.672); AUDIT.md waves 1-2 (b) Hardware (l.36).

## 9. Theme (3 ATTENTION, 3 DEFAULT)

**A93. The theme's aspect ratio stays on each device.** ATTENTION
- Decided: the theme travels on the card, but its aspect ratio (and other screen-dependent keys) stays local; Nano never writes ES-DE's `ThemeAspectRatio`.
- Why: it depends on the screen.
- You would notice: two devices on one card can show the same theme at different aspect ratios.
- Sources: DECISIONS.md OA-51 coordinator note (l.1304), W7-INTEROP-9 (l.1234); LIBRARY-FORMAT.md 4.26 (l.524), §10 (l.695).

**A94. Thimsy's own `quake.webp` is allowed by exact bytes.** ATTENTION
- Decided: a keep-sha256 line allows this project's free picture, while the deny on the theme's `quake.webp` (an id Software render) stays.
- Why: same file name, so a name rule cannot tell them apart.
- You would notice: the Quake system picture shows.
- Sources: DECISIONS.md W7-THEME-4 (l.1217).

**A95. Two ASSETS.md rows changed from ASK to KEEP.** ATTENTION
- Decided: the Colorful per-system art row and the artist-credited console pictures row are KEEP, citing OA-1, because Android ships them; the files are fetched at build time.
- Why: ASSETS.md drives the allowlist.
- You would notice: the system art ships on Linux.
- Sources: DECISIONS.md W7-THEME-5 (l.1218), W7-C-2 (l.1246).

**A96. One theme script for both builds.** DEFAULT
- Decided: `scripts/colorful_theme.sh` beside modlib.sh (Android sources it, Linux runs it); Linux prepares the theme on the host in `linux/build.sh` from `git archive` of HEAD, before the assets filter; theme settings live once in `mods/nano-theme.props`.
- Why: the two themes cannot drift; nothing untracked reaches an image.
- You would notice: nothing visible.
- Sources: DECISIONS.md W7-THEME-1, -2, -3, -6 (l.1214-1219).

**A97. `check_system_art.py` runs only in the Android build.** DEFAULT
- Decided: Linux does not run it.
- Why: it needs `nano_systems.json`, which only Android makes, and the trees are the same.
- You would notice: nothing visible.
- Sources: DECISIONS.md W7-THEME-8 (l.1221).

**A98. Slate is removed twice on Linux.** DEFAULT
- Decided: build.sh deletes `slate-es-de.zip` and the assets deny line stays.
- Why: a second guard.
- You would notice: nothing visible.
- Sources: DECISIONS.md W7-THEME-9 (l.1222).

## 10. MTP (3 ATTENTION, 3 DEFAULT)

**A99. The sixteen MTP storage slots and their names.** ATTENTION
- Decided: "Game card", "SD card", "SD card 2" to "SD card 4", "USB drive 1" to "USB drive 11"; a drive takes the lowest free slot of its kind and keeps it while mounted.
- Why: uMTP allows sixteen; OA-60 Q4 offers every attached drive.
- You would notice: the names on the PC; a twelfth USB drive or a fifth slot-2 partition waits for a free slot.
- Sources: mtp_plan.md §4.4 (l.230), §5 (l.283), §6 Q4 (l.296); TODO.md l.373, l.386.

**A100. Network shares are never offered over MTP (proposed).** ATTENTION
- Decided (proposal): a network share is not a storage device attached to the handheld, so the PC does not see it.
- Why: scope; the share is already reachable from the PC.
- You would notice: shares do not appear on the PC.
- Sources: mtp_plan.md §4.4 (l.244).

**A101. uMTP-Responder is the MTP responder.** ATTENTION
- Decided: uMTP-Responder 1.8.1 from Buildroot's own `umtprd` package, GPL-3.0+, as a separate program.
- Why: what ROCKNIX uses; a separate program leaves the MIT tree unaffected.
- You would notice: nothing visible; a GPL-3.0 program in the image.
- Sources: mtp_plan.md §1 and §4; TODO.md l.386.

**A102. A Nano or session restart never cuts an MTP connection.** DEFAULT
- Decided: `usb:transfer:on` is idempotent; the session keeps the switch value in `/run` and adopts a live connection after a restart.
- Why: as on Android, where the applied flag outlives a Nano restart.
- You would notice: copies keep going across a restart.
- Sources: mtp_plan.md §4.2 (l.177), §6 Q2 (l.294); TODO.md l.373.

**A103. The MTP switch's key name (proposed).** DEFAULT
- Decided: `persist.gammaos.nano.usb_transfer`, 1 or 0, unset means on, device only, on both builds.
- Why: replaces the retired `usb_mode`.
- You would notice: nothing visible.
- Sources: mtp_plan.md §4.3 (l.198), §6 Q2 (l.294).

**A104. Who owns the USB gadget.** DEFAULT
- Decided: thimsy-session (root) owns the gadget and the responder; Nano asks through a new `nanoplat::UsbTransfer`; Android's MTP code moves to `platform/firmware`; the Type-C role handling stays behind the W6 guard; the gadget binds only when the PHY reports a computer, never touching debugfs; one fresh `umtprd` per connection.
- Why: OA-4's platform layer; uMTP can hang a responder kept across an unplug.
- You would notice: nothing visible.
- Sources: DECISIONS.md OA-57 coordinator note (l.1348); mtp_plan.md §1, §4; TODO.md l.386.

## 11. Non-root (1 ATTENTION)

**A105. One Android release may keep `DAC_OVERRIDE` for the `system`-uid Nano.** ATTENTION
- Decided: if the root helper `thimsy-nanod` slips, one release keeps `DAC_OVERRIDE` so the uid switch is not blocked; the helper must land before Nano's SELinux domain goes enforcing.
- Why: the uid switch and the helper can ship separately.
- You would notice: nothing visible; one release with a broader Nano.
- Sources: DECISIONS.md "Decided autonomously within OA-31" (l.1155); nonroot_nano_plan.md §9 Q7; TODO.md l.345.

## 12. Settings inventory (2 DEFAULT)

Under OA-47 Thimsy's settings are local only, so these classes now matter mainly for the theme on the card and for the device store.

**A106. How settings are classed in `prefs.json`.** DEFAULT
- Decided: hotkey on/off, Start+Select and hold-to-quit are portable, the buttons device-only (W7-PREFS-1); `[device.<model>]` holds only screen-dependent keys (-2); Nano's font scale and 12-hour clock are the prefs and Android's settings copies are mirrors (-3); `esde.gotosys` is device-only, a debug aid (-4); bool rows carry their store encoding (-6); Syncthing and the Wi-Fi/Bluetooth radio states are device-only (-8); IPTV and radio disclaimers device-only, wallpaper paths portable paths (-9); long package lists' continuation keys are part of one row (-12); `nano.overlay` device-only, `dexopt_done` R (-13); no stored "home" field (-14).
- Why: one inventory both builds share.
- You would notice: nothing visible.
- Sources: DECISIONS.md W7-PREFS-1 to -14 (l.1252-1265).

**A107. How the settings scanner works.** DEFAULT
- Decided: a key's Linux name is the key itself (W7-PREFS-5); whole families are covered by glob rows with a list of known keys (-7); run-time keys come from a declared table (-10); the scan reads `linux/src` and the overlays' scripts and reports forms it cannot read (-R1); an enum default must be one of its values (-R2); a script naming keys through a variable says `# prefs: keys from FILE` (-R3).
- Why: a new key fails the test until someone classes it.
- You would notice: nothing visible.
- Sources: DECISIONS.md W7-PREFS-5, -7, -10, -R1 to -R3 (l.1256-1268).

## 13. Wave 1-5 implementation choices and design (19 DEFAULT)

**A108. `drmAllocAhbTarget` moved to `NanoMenuDrmBuffers.cpp`.** DEFAULT
- Decided: an Android source change, added to `Android.bp`, never compiled; flagged for the nano-144 cherry-pick after the AOSP build.
- Why: Linux replaces only the DRM buffer back end.
- You would notice: nothing visible.
- Sources: AUDIT.md waves 1-2 (a) 1 (l.11); DECISIONS.md G9a-1, G9a-2 (l.579-580), I26 (l.322).

**A109. The patch merge driver stops for a manual finish.** DEFAULT
- Decided: the driver that regenerates `0001-thimsy.patch` on every merge exits 1 and leaves the merge to be finished by hand; `regen` once mis-hashed `git add -N` files (caught).
- Why: the Android patch's integrity depends on these tools.
- You would notice: nothing visible.
- Sources: AUDIT.md waves 1-2 (a) 2 (l.12); DECISIONS.md G0-5, G0-7 (l.355-357).

**A110. Fork-to-fork merges finish by themselves.** DEFAULT
- Decided: the nanopatch and nanoblock drivers do a three-way merge of `nano/` from git's objects and exit 0; `regen --check` and `test_nano_patch_consistent` are the backstops; git's rename detection can disagree.
- Why: fewer manual steps.
- You would notice: nothing visible; a wrong merge could change the Android patch unseen.
- Sources: AUDIT.md wave 3 (a) 2 (l.51); DECISIONS.md gfix-2, gfix-3 (l.792-793).

**A111. `NanoPlatform.h/.cpp` reach the patch with no `android-surface:` line.** DEFAULT
- Decided: the FrozenApi ratchet (wider than I24) keeps every Android module off `nanoplat::`.
- Why: no `Android.bp` module lists those files.
- You would notice: nothing visible.
- Sources: AUDIT.md wave 3 (a) 1 (l.50); DECISIONS.md G5-4 (l.734), I24 (l.320).

**A112. The build fails if the root has `/dev/block`, `/vendor` or `/mnt/shares`.** DEFAULT
- Decided: plus two ratchets holding the shared files that name raw block devices to `NanoScreenCal.cpp`.
- Why: the eMMC rule and the gate's `/vendor` rule depend on it.
- You would notice: nothing visible.
- Sources: AUDIT.md wave 3 (a) 3 (l.52); DECISIONS.md G9-19, G9-20 (l.785-786), G4-9 (l.726).

**A113. Nano's splash sets `sys.boot_completed=1`.** DEFAULT
- Decided: `drm_active=1` sets it, which gates dosleep, the background scan and idle work; the session must not also set it; unchecked whether Nano really writes 1 at the splash.
- Why: matches Android's boot signal.
- You would notice: nothing visible.
- Sources: AUDIT.md wave 3 (a) 7 (l.56); DECISIONS.md G9-11 (l.777).

**A114. The eight G7 Android-surface moves.** DEFAULT
- Decided: verbatim moves of Android code into `platform/firmware/*` behind `nanoplat::get()`, one commit per area, verified, never compiled for Android, cherry-picked in a fixed order; G7-main depends on G5's `004f1a1`, which had no H.3 listing.
- Why: OA-4's platform layer.
- You would notice: nothing visible.
- Sources: AUDIT.md wave 4 (a) 1 (l.76); DECISIONS.md "Wave 4" (l.900-984).

**A115. The launch handshake goes through `commitLaunch`.** DEFAULT
- Decided: 69 call sites; every write stays in place, but all use `property_set` where some used `android::base::SetProperty` (equivalent on Bionic).
- Why: one helper the seam can swap.
- You would notice: nothing visible.
- Sources: AUDIT.md wave 4 (a) 2 (l.77); DECISIONS.md G7-launch-a (l.925).

**A116. Linux Nano exits after every launch.** DEFAULT
- Decided: like Android's home, Nano exits and leaves the game to the session; its exit status says whether a launch happened; the resident path stays in the code, unused.
- Why: fixes the watchdog and workers reading a freed menu during the game.
- You would notice: Nano starts again after each game (it should look the same).
- Sources: AUDIT.md wave 4 (a) 4 (l.79); DECISIONS.md REV4-1, REV4-2 (l.988-989).

**A117. Reboot, power-off, Wi-Fi and Bluetooth on Linux.** DEFAULT
- Decided: reboot and power-off are session requests; Wi-Fi uses a new MIT wpa_supplicant client and D30net; Bluetooth uses bluetoothctl.
- Why: no Android commands on Linux (OA-4).
- You would notice: nothing visible.
- Sources: AUDIT.md wave 4 (a) 7 (l.82); DECISIONS.md G7-power-9 to -11 (l.956-958).

**A118. The Wi-Fi and Bluetooth screens' Android commands moved behind `nanoplat::Network`.** DEFAULT
- Decided: 715 lines moved verbatim into `platform/firmware/Network.cpp` behind 25 methods; not compiled for Android; cherry-pick after G7-power.
- Why: OA-4.
- You would notice: nothing visible.
- Sources: AUDIT.md wave 5 (a) 1 (l.96); DECISIONS.md G7-net (l.1031-1042).

**A119. Linux sets `app_launched` itself, and the launch-loop guard.** DEFAULT
- Decided: the Linux launcher sets `app_launched=1` for every launch (no 10 s wait) and the session clears it; a launch loop is held back only when a cycle is under 10 s and Nano's first frame was on screen under 2 s.
- Why: no "Loading..." wait; trying several broken games is not blocked.
- You would notice: games start without the 10 s delay.
- Sources: AUDIT.md wave 5 (a) 4 (l.99); DECISIONS.md linux-ux-1/2 (l.1046), REV5-f (l.1072).

**A120. step/w6-ab waits for the C++ suites.** DEFAULT
- Decided: it passed a no-compile check (one clean merge; Android's boot path is the old `readyToRun` path moved verbatim; Linux never exits at boot) and is held until the C++ tests run.
- Why: OA-36, build later.
- You would notice: nothing visible.
- Sources: DECISIONS.md W7-C-4 (l.1248).

**A121. Order of the shared foundations and the patch flow (D7 and the patch I-decisions).** DEFAULT
- Decided: the seam first, then the Thimsy Base and the alpha, then the card contract and installer (D7); on the `linux` branch `nano/` is the source and the patch's Nano block is generated from it (I1, I19, I21), with fork-only files kept out of the patch (I22), base moves by `nano_tree.py import-base` (I33), and pinned plumbing for regeneration (I34).
- Why: keeps the Cube image byte-identical and upstream merges one-sided.
- You would notice: nothing visible.
- Sources: DECISIONS.md D7 (l.48-54), I1, I19, I21, I22, I33, I34 (l.292-334).

**A122. Code layout and interfaces (I2, I3, I4, I23, I24, I27, I28, I47).** DEFAULT
- Decided: what stays fetched (I2); `platform/firmware` is Android's firmware code, `platform/android` reserved (I3); `Android.bp` stays Android's build, CMake the rest, from `sources.txt` (I4, I47); fork-only tests outside `tests/` (I23); binaries without `install()` never call `nanoplat::` (I24); interface rules (I27); launch and control-key rules (I28).
- Why: keep the Android build unchanged.
- You would notice: nothing visible.
- Sources: DECISIONS.md l.293-324, l.343.

**A123. Tools and languages (I5, I10, I11, I12, I25).** DEFAULT
- Decided: `libthimsy/` with its own JSON reader (I5); a `retroarch-cores.src.lock` for core sources (I10); the importer waits for ROCKNIX's real files (I11); session and padd in C++17 (I12); a `thimsy-nano-scrape` binary the session starts (I25).
- Why: single-licence MIT tools; pinned sources; Android's scrape-service shape.
- You would notice: nothing visible.
- Sources: DECISIONS.md l.296, l.301-303, l.321.

**A124. Linux shims and stubs (I14, I16, I29, I30, I31).** DEFAULT
- Decided: Android paths on Linux through links in the read-only root, with a ratcheted inventory (I14, now shrinking under OA-4); inert binder, SurfaceFlinger, sensor and AHardwareBuffer stubs under a shrinking budget (I16); no hand-written NanoMenu stubs (I29); a real `AImageDecoder` shim on libpng, libjpeg-turbo, libwebp and giflib (I30); a force-included `nanocompat/bionic.h` (I31).
- Why: compile shared code unchanged while the seam moves land.
- You would notice: nothing visible.
- Sources: DECISIONS.md l.305-331.

**A125. Tests and QEMU (I8, I17, I20).** DEFAULT
- Decided: aarch64 `virt` with software GPU first (I8); a headless E2E with Nano on its real thread in a user-namespace jail (I17); new tools run on Python 3.8 and 3.12 (I20).
- Why: boots the devices' own tier root; catches real timing.
- You would notice: nothing visible.
- Sources: DECISIONS.md l.299, l.308, l.311.

**A126. Build guard and parallel work (I18, I35, I36).** DEFAULT
- Decided: builds refuse while the build lock is held, memory is under 9 GB, an Android build runs or load is high; heavy C++ deferred to a queued G10 ("written, not compiled"); one git worktree per agent with serial merges.
- Why: never slow the AOSP build.
- You would notice: nothing visible.
- Sources: DECISIONS.md l.309, l.331-332.

---

## Appendix: open questions with a recommendation, not decided (not counted)

These wait for you but nobody decided them.

- **P1. User emulators (user_emulators_plan.md "Decisions for the user", l.472-484):** D1 grow the hotkey profile into the definition (recommended); D2 a community definition index or shipped and imported only; D3 a registry-owned `mestorage_reg` property (recommended); D4 fall back to the seeded emulator on uninstall (recommended); D5 no generic "keep files on the card" in v1 (recommended); D6 DuckStation load key F4 or F1; D7 DuckStation quit with or without a resume state; D8 user emulators on 1.4.4 only or a port to 1.2; D9 strict signer check (recommended); D10 imported definitions get no grants (recommended); D11 import folder on both internal and the storage in use (recommended).
- **P2. Network storage (network_storage_plan.md §6):** keep or hide NFS, WebDAV and FTP; allow settings on a share or only ROMs and media; cache location; do Phase 0 (libsmb2 security update, password fix) in the next build.
- **P3. PortMaster (portmaster.md §9, l.320-323):** Q3, download at first use, pinned by version and SHA-256 (recommended; the first start then needs a network or an offline zip), or ship the zip in the image with a source offer for its GPL parts; and separately, allow PortMaster's self-update or hold it at Thimsy's tested pin (formerly A57); Q4, the GUI as a Nano app entry (recommended) or a hidden item in the ports list as on ROCKNIX (formerly A58); Q5, whether to offer `PlatformThimsy` upstream (needs your yes before any contact); Q6, whether Nano hides ports whose requirements exceed the device.
- **P4. MTP (mtp_plan.md §6, "Open after the OA-60 review"):** `applyNow()` has no UI caller; name one or drop it. Also TODO.md: check on the Cube whether Android's MtpService lists a USB drive.
- **P5. Per-device design, open review findings 3 to 6 (per_device_config_plan.md §10):** move-back step order; "never write over an unsaved change" against §5.6 step 2; picks from a store on another card; the first "Yes" after migration while emulators still point at the card.
- **P6. Custom emulators across devices (TODO.md, OA-55 Q21):** what a device without that emulator does with its definition, set and games.
- **P7. Assets:** ASSETS.md still says KEEP for Akrobat where its change log says REPLACE (DECISIONS.md l.684).
- **P8. Build:** add `check-stubs` to `build_guard.sh`'s SMALL_TARGETS (minor; AUDIT.md wave 3 (b)).
- **P9. Procedures you run:** cherry-pick `6d6314c` and the other Android-surface commits to nano-144 after the AOSP build; at a nano-144 merge that only changed the patch, `import-patch --old`; edit `sources.txt` and run `include_census.py write` when a merge adds tests or includes (AUDIT.md waves 1-2 and 3 (b)).
- **P10. Later:** a UI to fetch excluded proprietary firmware (installer, Phase 4); splitting `NanoMenu` into models and views (OA-11, not decided).
- **P11. Archives and manuals (archive-and-manuals.md §11, l.227-229):** Q1, keep RAR refused in the Linux File Explorer for the alpha, as Android does (recommended; `.cbr` manuals still open on Linux, per OA-42) (formerly A60); Q3, PDFium for Linux later: a time-boxed spike after the alpha, no prebuilt (recommended), a Chromium-toolchain recipe, or never (formerly part of A63).

## Left out because an OA answer or a later change settles them

- Waves 1-5: G3b-20 (OA-14, then OA-27), G3b-8 (OA-13), G2e-11 and G2a-6 (OA-3), G2e-13 and gfix-6's card home (GF2-6), the shell gate's limits G9-3/-4/-6 (OA-4, OA-6), G6-5 and G4-1 (OA-16, OA-24), G7-audio (OA-12), REV4-4 (OA-7), linux-ux-15 (OA-5, OA-30), linux-ux-10's packaging (OA-15), G3b-11's immediate power-off (OA-17), the dead SSH options (GF2-7).
- Design: D17's fsck rule (OA-13; the rest of D17 is A54), D2 and D15 (OA-18), D20 (OA-19), I6 (withdrawn), I15 (OA-4), I45 (OA-59), Q10's MAME `cfg/` (OA-55 Q24), the Deferred table's struck rows.
- OA sub-decisions: interop Q4 (OA-46, OA-55 Q15), OA-32's coordinator part (OA-47), OA-46's device identity (OA-55 Q8), OA-51's "where on the card" (OA-55 Q1-Q4), OA-53's coordinator part (OA-55), OA-55 Q11 and Q20 coordinator parts (OA-56), OA-56's device-only system note (OA-60), OA-57's default and storages (OA-60).
- Wave 7: W7-CARD-1, -3, -10 (OA-33), W7-BT-7 and W7-C-1 (OA-34), W7-THEME-7 (OA-35), W7-INTEROP-2 and -3 (OA-38, then OA-46), -11 and -12 (OA-46), -13 (OA-40, OA-48), -15 (OA-55), W7-PREFS-11 (OA-41), W7-RES-1's uinput (OA-45).
- Plans: portable_settings_plan.md §8 (OA-32, then OA-47); nonroot_nano_plan.md §9 Q1-Q6 (OA-27 to OA-31); usb_storage_plan.md questions 1-3 (OA-56, OA-60); mtp_plan.md §6 Q1-Q7 (OA-60); archive Q2 and Q4 (OA-42, OA-43); FFmpeg licence (OA-44).
