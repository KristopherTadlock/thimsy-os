# Owner decisions for build 44

Where a fix, a request or a plan left a decision open, build 44 uses the option below. Each entry says what was chosen and how to change it. Please review them.

## scrape44: no lookup for art already there; not-found games wait 24 hours (TODO.md, "Boxart scraper: no lookup for art already there (build 44)")

### scrape44-1: where the art on the card is checked
- Bug: owner report from test 43. With Overwrite off, a home left a game out only when Nano's own index listed a cover or fan art. Art in the ES-DE folder that the index did not list (common since test 43 adopts the card's ES-DE folder as it is) was only found after the ScreenScraper lookup, so each such game cost one request of the daily quota on every run.
- Chosen: the scrape service checks the cover and fan art at their ES-DE names before the lookup, the same way the lookup did after it (`existingArt`: Overwrite off, any of .png, .jpg, .jpeg, .webp). It asks only for the parts still missing. A game with every part the scrape wants, every extra medium it wants and its metadata (scrape44-9) makes no request and counts as skipped. The homes still read only the index (and the gamelists they already read, scrape44-9) when they build the list: checking the card's pictures for every game there would slow the start of a large scrape.
- To change: the `identify` lambda in NanoScrapeWorker.cpp and `planScrape` in NanoScrapePlan.h.

### scrape44-2: the art found without a lookup goes into the index
- Owner decision (2026-12-01): "If the game metadata is missing look it up." So a game goes without a lookup only when its art and its metadata are both there (scrape44-9). A game whose metadata is missing is looked up, keeps the art it has, and gets its title and metadata as any lookup does.
- Chosen: the service writes a results line for a game it did not look up with only the kept cover and fan art (`"artonly": true`, `kept` set). Every home adds them to the game's index entry and changes nothing else in it: no title, no metadata, nothing in the gamelist. Such a game already has its metadata in the index or the ES-DE gamelist, so nothing is lost. The next scrape then leaves the game out when it builds the list. The pictures count as kept, so Clear Boxart never deletes them. A lookup that fails reports no kept art when a cover or fan art was still to fetch: the index would then list the game, the next scrape would leave it out, and the part still missing would never be fetched. When nothing but the metadata (or extra media) was asked, a failed lookup reports the kept art as a skip would (`keptArtAfterFailure`), so the XMB and the other themes that draw covers from the index show it. A "not found" goes into the entry the same way (`nf`).
- Note: as before, a game the index lists with a cover or fan art is left out of the next scrape when its metadata is there. A game that had only its cover with Fan Art off gets no fan art when Fan Art is turned on later, unless Overwrite is on (a lookup for missing metadata fetches no art either).
- To change: `artOnly` in `scraperDrainResults` (NanoMenuScraper.cpp), the two `artOnly` results in NanoScrapeWorker.cpp, and `keptArtAfterFailure` in NanoScrapePlan.h.

### scrape44-3: which answers count as "not found"
- Chosen: only the service's own answer that it does not know the game: ScreenScraper's "non trouvé" reply, or a reply whose `response` holds no game; TheGamesDB's empty game list with code 200. A network, quota, login or server error, a request this one game could not make, and a lookup a cancel cut short are not remembered (`rememberNotFound`). A TheGamesDB reply with any other code (a rate limit, a server error, maintenance) and a ScreenScraper JSON reply without `response` now count as a failed request, not as "not found". Before, they only marked the extra media as missing; with the wait (30 days when this was written, 24 hours since scrapewait-1), one bad minute would have made every game left in the run wait.
- To change: `rememberNotFound` in NanoScrapePlan.h, or where `notFound` is set in NanoScraper.cpp.

### scrape44-4: how long a not-found game waits, and what asks again
- Chosen: 24 hours, the same as extra media the service did not have (owner, 2026-12-01: scrapewait-1; it was 30 days). Overwrite on, and Scrape This Game, ask again at once. So does any change in how the game would be asked: another service (TheGamesDB after ScreenScraper, or back), another search name (a title typed with Rename / Edit Title, or one taken back), another platform for the system (the scraper `platform` in systems.json, or a new id in Nano's own table; a wrong platform is a common cause of "not found"), or another file at the game's name (a new size or change time, such as a good dump in place of a bad one). A match clears the note, also one without a title. A clock set back before the answer asks again too. The index keeps the time and how the game was asked (`nfwhen`, `nfby`, `nfq`, `nfplat`, `nffile`), as it keeps `xmiss` and `xwhen`.
- To change: `kScrapeRecheckSecs`, `LookupAsk`, `sameAsk` and `notFoundWaits` in NanoScrapePlan.h, and its call in `scrapeSystemsAsync` (NanoMenuScraper.cpp).

### scrape44-5: a waiting game is left out completely
- Chosen: a not-found game that waits is left out of the scrape, also when extra media are turned on. The service did not know the game, so it has no extra media for it either.
- To change: in `scrapeSystemsAsync`, check `notFoundWaits` only for games without art in the index.

### scrape44-6: no new message for a scrape with only waiting games
- Chosen: when every game is left out (art in the index, or waiting after "not found"), the home shows the message it showed before: "All games already have art (enable Overwrite to refresh)." Overwrite is also what asks again. A new message would need a new string in all 21 translations.
- To change: count the waiting games in `scrapeSystemsAsync` and add a message and its translations (ps3xmb/i18n).

### scrape44-7: an Android Games icon is not a kept cover
- Chosen: the Android Games helper's marked icon in the covers folder does not count as the game's own cover with Overwrite off (`existingArt` skips it, as `extraMediaPresent` does). The game is looked up, and a cover found replaces the icon. The helper never replaces art it did not write, so the cover stays. Before, the icon was kept as the cover. With the no-lookup check, a `.app` game would otherwise never have got a cover or metadata.
- To change: `existingArt` in NanoScraper.cpp.

### scrape44-8: an SD move writes no empty gamelist entries
- Chosen: an index entry with no title and no metadata (only kept art, or only a "not found") adds nothing to the card's gamelists on a move to the microSD card. Before this change such entries were rare; now every game with art already there gets one.
- To change: the scrape index loop in `NanoSdMove.cpp`.

### scrape44-9: what counts as missing metadata, and where it is read
- Owner decision (2026-12-01): "If the game metadata is missing look it up."
- Chosen: a game's metadata is there when any one of these holds:
  - Nano's index entry was written by a lookup (its `scraper` is `screenscraper` or `thegamesdb`). The service described the game as far as it could, even with no text, so it is not asked again each run.
  - Nano's index entry has a description, genre, players, rating, release date, developer or publisher.
  - The game's ES-DE gamelist entry has one of those. This is the gamelist in the folder Nano uses: the card's ES-DE folder in store mode (adopted as it is since test 43, one gamelist per ROM folder), else the internal ES-DE folder.
- Missing: none of those. The title alone does not count: a Rename, and the play counts Nano and ES-DE keep, write a gamelist entry with a name and nothing a lookup gives. ES-DE's values for "not set" (`unknown`, a rating of `0`) count as empty. An index entry with only kept art or only a "not found", and a cover picked by hand (`manual`), have no lookup behind them.
- Where: the home decides when it builds the list (`scrapeSystemsAsync`), from the index and the gamelist metadata it already keeps (`mEsdeGamelistMeta`). With Overwrite off it first queues every scraped system's gamelist on the gamelist worker (`kGlNow`), then waits for each one in turn (`kGlWait`). That is one parse per gamelist, again only after it changes; it is the same read the ES-DE theme and the Information screen use. The screen waits for these reads when a scrape starts, before the progress shows. That can take a moment on the first scrape of a large library in a theme that has not read the gamelists yet. Nano's 8-second freeze watchdog is told between systems, so only a single gamelist taking 8 seconds could trip it. The answer goes in the job (`QueueJob::needMeta`, `"needMeta": true` in the queue file). The service reads no gamelist.
- What the service does: with `needMeta` it looks the game up even when every picture and extra medium the scrape wants is there (`planScrape`, `ScrapePlan::meta`). Nothing is downloaded for the art already there: a picture at its ES-DE name stays and counts as kept, and a game whose art the index lists asks for no cover or fan art. TheGamesDB then skips its images request. The game counts as a hit, and its title and metadata go into the index and, in store mode, into the gamelist fields that are still empty. A cover picked by hand (Set Boxart) stays one: the entry keeps `scraper` `manual` (`resultScraper`), so the cover still wins in the ES-DE theme and over a PICO-8 cart. A "not found" waits 24 hours as any other (scrape44-4). A failed lookup ("not found" or an error) still adds the kept art to the index (scrape44-2); an error waits for nothing, so the next scrape tries again. Overwrite behaves as before, and Scrape This Game always looks the game up.
- Not done: Boxart and Fan Art both off with no extra medium asks for nothing, as before; no lookup for metadata alone then. A game whose index lists only its cover gets no missing fan art from the metadata lookup: asking for it would make the lookup fail, and lose the metadata, when the service has no fan art. A hand-picked cover's game that the service knows but has no text for keeps no sign of the lookup (its scraper stays `manual`), so it is asked again on each scrape.
- To change: `metaValue`, `hasMetadata`, `lookedUp` and `metadataMissing` in NanoScrapePlan.h (which fields count, and whether a lookup's entry counts), and the `j.needMeta` line in `scrapeSystemsAsync` (NanoMenuScraper.cpp) for where it is read. To count the title too, add it to `hasMetadata`. To skip the gamelist read, drop the `esdeEnsureGamelistLoaded` call (games ES-DE described would then be looked up until the gamelist is read for the ES-DE theme).

### scrape44-10 (review44 round 3, rr3-14): Linux parity
- The Linux v1 scraper is the same code (linux_handheld_plan.md, "Scraper | v1"), and the Linux Nano rebuilds index.json from its structs on every save, so no field may be Android-only. To carry at the next sync of the Linux branch with nano-144: NanoScrapePlan.h with its test, the queue's `needMeta`, and the index fields scrape44 adds (`nfwhen`, `nfby`, `nfq`, `nfplat`, `nffile`, `kept`, `artonly`), so a Linux save keeps them. TODO.md has the item ("Boxart scraper: 24-hour waits", Linux parity).

### scrape44-checks: what was checked here
- Host tests: `NanoScrapePlan_test.cpp` (19 tests, 6 of them for scrape44-9) through test_scrape_plan, and the wiring check `test_the_scraper_uses_the_scrape_plan`, in tests/unit/test_nano_units.py. The quick suite passes (623 tests, 60 skipped). The results line (resultLine, parseResultLine) and the queue file's `needMeta` have no host test: NanoScrapeQueue.cpp needs Android's property headers and the developer-credentials header.
- NanoMenuScraper.cpp, NanoScraper.cpp, NanoScrapeQueue.cpp, NanoScrapeWorker.cpp and NanoSdMove.cpp pass Nano's AOSP clang command (`-fsyntax-only`) with the scrape service's `-Wall -Werror -Wunused -Wunreachable-code` added. NanoScrapePlan_test.cpp passes it with `-Wall -Wextra -Werror` and the gtest headers. NanoMenu.cpp, NanoThemeEngine.cpp and NanoMenuXmb.cpp, which include NanoMenu.h and the scrape headers, have no errors with Nano's own command.
- Not run: the AOSP unit test module (needs a build), and nothing on a Cube. TODO.md has the device steps.

## edid1440: one 1440p mode, its timing from the EDID (display_modes_plan.md section 10; TODO.md, "1440p from the EDID (build 44 test)")

### edid1440-1: which 2560x1440 the connector keeps
- Request (2026-12-01): "Only a single 1440p option should be shown. We need to read the right one from the EDID."
- Chosen: exactly one 2560x1440 mode. When the EDID lists a 2560x1440 at 59 to 61 Hz that the Cube can drive, that mode is kept, with the monitor's own timing. "Can drive": at most 297 MHz, only sync polarity flags (no interlace or double scan), and even horizontal sync and total values. The link check still applies. Else the table's 2560x1440 at 59.93 Hz (297 MHz), as before. The first such mode on the EDID's list wins (the detailed timings come first, the preferred one first). The rest of the table (720p60, 1080p60, 1080p120, 4K30, 4K60 4:2:0) is unchanged.
- The Dell AW3423DW and the KTC H27S17 both get their 2560x1440 at 59.95 Hz (241.5 MHz). The Hisense TV and 1080p monitors get no 2560x1440, as before.
- To change: `EDID1440_PICK` in scripts/sprd_drm.py (the checks), or `EDID1440 = False` for the table's timing. Each change needs a new pin.

### edid1440-2: no 3440x1440
- Request: decide and document.
- Chosen: not added. The Dell's 3440x1440 at 59.97 Hz needs 319.75 MHz. That is above 299 MHz, where the driver sends a bypass mode as YCbCr 4:2:0 (the 4K60 video path), so it can't run as RGB; no mode wider than 2560 but 3840x2160 has run in bypass; and its pixel PLL rate (1438.9 MHz) is not 2673 MHz, the only rate that has given a picture. Its 49.99 Hz timing (265.25 MHz) is under 297 MHz, but 3440 is a width bypass has never run, its clock needs a pixel PLL rate other than 2673 MHz too, and it is not 60 Hz. Auto already runs a 3440x1440 panel at 2560x1440 (autores).
- To change: a 3440-wide record or pick would need a working pixel PLL rate other than 2673 MHz first, then its own device test.

### edid1440-3: on by default in build 44
- Request: "this becomes the default behaviour for the release driver only if it is safe; for this TEST build it may be the default."
- Chosen: `EDID1440 = True` in build 44, so the test build has it without a switch. vendor_dlkm's module is `a26a8f82...` (`RELEASE_SHA256`). It has not run on a Cube, so it is not known to be safe yet.
- Owner (2026-12-01, build 44 approval): EDID1440 is on by default in build 44, and the build is not named `_EDID1440`. So build.sh adds no `_EDID1440` to the .pac's name and version and no "EDID1440" after the release name. An `EDID_1440=0` build: merge-1.
- To change: build with `EDID_1440=0` (build.sh, passed through by build_144.sh) for build 43's module (`47ad1bd2...`, `TABLE1440_SHA256`), or set `EDID1440 = False` in scripts/sprd_drm.py to make that the default. Decide before the release, after TODO.md "1440p from the EDID (build 44 test)".

### edid1440-4: the H27S17 changes too
- Chosen: the rule is the same for every monitor, so the H27S17, which shows a picture at the table's timing today, gets its own 241.5 MHz timing. That timing runs the pixel PLL at 2173.5 MHz, a rate that has never given a picture on a Cube. The driver can't tell from an EDID whether a monitor would take the table's timing.
- Risk: the H27S17 may lose its 1440p. The device test runs it first; `EDID_1440=0` brings it back.
- To change: if the H27S17 fails and the Dell works, or both fail, choose between `EDID1440 = False` (the H27S17 works, the Dell has no 1440p) and a pixel PLL retune (dp_modes_feasibility.md E3) before another try.

### edid1440-5: how the driver marks the EDID's mode
- Chosen (corrected 2026-12-08): get_modes sets bit 5 of the mode's type (`DRM_MODE_TYPE_USERDEF`, 0x20), and mode_valid keeps a mode with that bit when it is 2560x1440 at 297 MHz or less, as type 0x60 (driver and user-defined, never preferred). DRM's merge of equal modes keeps the bit. No new driver state, and no field outside the mode.
- Correction: the first version marked with bit 0 (`DRM_MODE_TYPE_BUILTIN`) on the belief that nothing in kernel 5.4 sets it, and so that nothing else would carry it. That missed the core's own check: `drm_helper_probe_single_connector_modes` calls `drm_mode_validate_driver`, whose `drm_mode_validate_basic` returns MODE_BAD for any mode with a type bit outside `DRM_MODE_TYPE_ALL` (PREFERRED, USERDEF, DRIVER = 0x68). The marked mode was pruned before mode_valid, so the Dell listed no 2560x1440 at all (its dmesg shows mode_valid only for 1080p and 720p). The marker is a bit inside TYPE_ALL now. Caveat: modes inferred from the EDID's range descriptor can carry USERDEF without the driver bit (dp_dock_findings.md M-03), so a second 2560x1440 at 297 MHz or less and 59 to 61 Hz that is not in the table could pass the mark too; judged tolerable. A field the core does not check (`private_flags`) would avoid it, but its offset is not verified. Not run on a device. Also: a listed mode is not a picture; 241.5 MHz (pixel PLL 2173.5 MHz) has never given one, and the 15 s trial reverts if it does not.
- To change: `EDID1440_PICK` and `EDID1440_MARK` in scripts/sprd_drm.py.

### edid1440-6: nothing changes in Android, the composer or Nano
- Chosen: no change. The driver gives the mode vrefresh 60 and the composer reports that integer, so Android sees 2560x1440 at 60 Hz either way. Auto, the kept mode per monitor (`2560x1440@60`), Output Resolution's one 2560 x 1440 entry and the single-layer rule for modes wider than 1920 behave as before.
- Please check: the driver already gave the Dell only one 2560x1440 mode; this change picks its timing. Output Resolution still shows two rows that name 1440p on a 1440p monitor: "Auto (2560 x 1440)" and "2560 x 1440 (native)". If those two rows were what "a single 1440p option" meant, that needs a Nano change too (for example, no size in Auto's row when it is the native entry's). Not made here. Answered: the owner wants one row; done as item res1440row (res1440row-1 to 4).
- To change: nothing to change unless the composer's exact-rate patch (refresh_matching_plan.md phase 7) is applied; then Android would see 59.95 Hz, which still counts as 60 within 1 Hz.

## dualswitch: switching to Dual Screen over a game (TODO.md, "Dual Screen switch over a game (build 44)")

Owner report from test 43 (2026-12-01): Docked to Dual Screen while hakuX ran on the monitor (1080p 120 Hz) locked up the system.

### dualswitch-1: which home starts go to Nano's target screen
- What the log shows: the Cube's screen was added as display 3 at 13:02:52.937. WindowManager then logged "redirecting startHomeOnDisplay from 3 to nano target 0" and "pending_exit set, immediate cleanup", and ActivityManager force-stopped hakuX (no saved state). The game was not exiting.
- Cause: adding a display asks for a home start on it ("displayAdded"). In Nano mode `startHomeOnDisplay` moved every start to Nano's target display (display 0), so this one ran display 0's exit path. That path treats `pending_exit` as "the game is exiting" and force-stops it. Any Back press in a game arms `pending_exit` (PhoneWindowManager) until the next home start. Here it was the B press that closed the Quick Menu at 13:02:13, so the switch 40 s later closed the game. Without that press, the same start ran the app-exited checks, which happened to find the game alive.
- Chosen: only a start for display 0 (callers pass it whatever Nano's target is), a start for no display in particular, and a Home press go to Nano's target. A start for another display stays there and is skipped, as before for that display: the second screen gets no secondary home (dual_screen_plan.md, framework item 3). Nano draws its panel UI itself. This covers a switch to Dual Screen from Docked, Mirror or the Cube's screen alone, a swap of the main screen, a plug-in in Dual Screen and the second screen at boot (`startHomeOnAllDisplays`). Second, `pending_exit` no longer counts as an exit while the launched game is still in the top running task on Nano's target and no new game is asked for. The task counts, not only its top activity: a file picker or permission prompt the game opened in its own task can be above it (review). An app in its own task on top is no game, as before. A Home press still exits, and the flag stays armed for the real exit.
- To change: `gammaosRedirectsHomeStart` and `gammaosNanoAppStillOnTop` in RootWindowContainer.java.

### dualswitch-2: Back over a game that closed under the Quick Menu
- What the log shows: after the force-stop the framework raised Nano's overlay as the home, but it was already up over the game. At 13:02:57 Back at the top level logged "overlay: resume -> dismissed, app resumed": Nano hid its menu over a dead game. The monitor kept the game's last frame and nothing took input until the monitor was unplugged at 13:03:42. This was the lockup the owner saw.
- Chosen: Back (or Resume) over the game checks `app_launched`. When the framework has cleared it, the app is gone, and Nano switches to the home (the wave), as Quit does, instead of hiding. A PSP clock summon is left as it was.
- To change: the first block after the launcher-mode check in `overlayResume` (NanoMenuOverlay.cpp).

### dualswitch-3: frames with no present fence
- What the log shows: "E/Scheduler: trackPendingFrame: Invalid present fence" about 1700 times a minute, from 13:02:53.848 until the unplug, and 13 times at 12:57:47 while hakuX started. Each one follows "SPRDHWComposer: present_display: No job to commit, return ERR_NO_JOB", one for one (13/13, 247/246, 1693/1694 per minute).
- Cause: the vendor composer presents a display with no layers without a present fence. It was the monitor, the pacesetter in Dual Screen: hakuX was gone and Nano's monitor layer is hidden while its menu is on the Cube's screen. Only the pacesetter's fence goes to the latency tracker, so the empty display was the monitor, and the Cube's screen (with Nano's menu) presented normally. The panel's power-on is not the cause: its first error came 0.9 s after it was on, once the game was gone.
- No frame stall from it: the tracker only logs, and a missing fence counts as no pending frame. Nano's menu on the Cube's screen kept answering Back at 13:02:54 and 13:02:57. The frozen picture was dualswitch-2.
- Chosen: SurfaceFlinger gives the tracker only valid fences. One line says when the pacesetter has had nothing to present for 60 frames, and one when it presents again. The count starts again when the pacesetter changes (a plug-in or an unplug), so the line names the right display. Such a frame gives no present latency; SurfaceFlinger's timing then uses its ideal latency, as for a composer whose fences aren't reliable. The composer is a vendor binary and is not changed.
- Also: the stock warning "Trying to change power mode on inactive display without powering off active display" is not logged for the Cube's screen beside an active monitor. Docked and Dual Screen do that by design; the warning is for a foldable's two panels.
- To change: `onCompositionPresented` and `setPowerModeInternal` in SurfaceFlinger.cpp.

### dualswitch-4: not fixed: the monitor's picture holds while the Cube's screen switches
- The Cube's screen takes about 0.7 s to come on ("Setting power mode 2" to "Finished" took 670 ms at 13:02:52 and 662 ms at 13:20:00). It takes about 0.4 s to go off when switching back to Docked (396 ms at 13:02:10 and 13:22:27). SurfaceFlinger waits for the composer on its main thread, as stock Android does, so the monitor's picture holds for that time once per switch. Moving the call off the main thread would need the vendor composer to take calls for two displays at once, which isn't known. Left as it is; the README says so.

### dualswitch-5: what was checked here
- RootWindowContainer.java compiles against the build 43 services jar. SurfaceFlinger.cpp and NanoMenuOverlay.cpp pass the AOSP build's own clang command (`-fsyntax-only`), with no new warning. The patch applies to the base with `git apply --cached` and gives the intended tree; only the four changed sections differ.
- tests/unit/test_dual_switch.py runs the two home-start decisions on the host (compiled from the patch) and checks the guards in the patch. test_surfaceflinger_yuv420.py has the new SurfaceFlinger blobs. The dual screen, screen arrangement, SurfaceFlinger, Nano unit and patch sync tests pass, and the quick suite ran 628 tests: all passed (60 skipped). Not run: nothing on a Cube (TODO.md).
- Review (same build): the `pending_exit` guard now looks at the game's whole top task, and the unfenced-frame count starts again for a new pacesetter. RootWindowContainer.java compiles again (0 errors). SurfaceFlinger.cpp passes the clang check with the same 10 old warnings. The patch gives the intended tree; only RootWindowContainer.java, SurfaceFlinger.cpp and SurfaceFlinger.h changed in this pass. test_dual_switch.py has 4 more harness cases (a picker in the game's task, a picker over a finishing game, another app's own task, a picker with a new game asked for). Targeted tests pass: test_dual_switch 7, test_dual_screen 24, test_screen_arrangement 10, test_surfaceflinger_* 15, test_nano_units 19, test_sync_patch 4. The quick suite ran 628 tests: all passed (60 skipped).

### dualswitch-6: the monitor at 120 Hz in Dual Screen (open)
- What was measured: the monitor paces both screens, as the README says (the Cube's screen is 60 Hz). At 1080p 120 Hz, with only Nano's menu changing, SurfaceFlinger composed exactly every 25 ms (1920 of 1951 gaps): every third vsync, 40 fps. At 1080p 60 Hz (the later capture, 13:19 to 13:39) it composed every vsync (3222 of 3460 gaps were 16 to 17 ms).
- So 120 Hz may be the worse choice in Dual Screen. One SurfaceFlinger frame composes both screens, so a game on the monitor might also be held to 40 fps, not only Nano's menu. The cause of the 25 ms rhythm is not known: it could be the Cube's 60 Hz screen presenting inside a 120 Hz frame, or Nano drawing its menu unthrottled over a game.
- Chosen for now: nothing changes; 120 Hz stays allowed in Dual Screen. TODO step 10 measures the game's and the menu's frame rates at 120 and 60 Hz on the Cube.
- Possible decision after that test: cap the monitor at 60 Hz while in Dual Screen.

## imeloop: one keyboard owner in Dual Screen (TODO.md, "Dual Screen keyboard owner (build 44)")

Owner report from test 43: in Dual Screen, touch on the Cube's screen did nothing in Brave, and the controller on the monitor's RetroArch game lagged or acted wrongly. The cause was checked twice from the logs (scratchpad focus\ANALYSIS-ime-pingpong.json). Thimsy let the focused windows of both screens be the IME client. InputMethodManagerService (IMMS) serves one client, so when Brave took the keyboard, RetroArch was deactivated, restarted its input at once, passed the check and took it back. They switched about a thousand times a second. Both main threads starved: RetroArch's stick input ran up to 71 s late and Brave froze. Dual Screen with RetroArch alone was fine.

### imeloop-1: one owner screen, and what moves it
- Chosen: exactly one screen owns the IME (`GammaosImeOwner`). Only its focused window passes `hasInputMethodClientFocus`. An app on the other screen gets INVALID_DISPLAY_ID, which it does not retry, so no loop can start. The owner moves only when the user does something:
  - a touch, or a mouse button, on a screen with a focused window;
  - a window that newly gains focus on a screen (an app or game comes to the front, a dialog opens);
  - a Controller Focus change (`sys.gammaos.display.controller`): the screen that gets the controller.
- A restart that IMMS itself caused (the deactivated app trying again) never moves it.
- When both screens gain a focused window in one pass, the main screen wins. A new second screen (Dual Screen on or off, a swap of the main screen, a plug-in) starts again from the main screen.
- An owner screen with nothing focused (its app closed) leaves the IME to the main screen until a new owner is chosen.
- Outside Dual Screen nothing changes: the top focused display has the IME, as in stock Android.
- To change: `GammaosImeOwner.java`, and its callers in WindowManagerService.java, RootWindowContainer.java (`gammaosImeGain`) and DisplayContent.java (`mGammaosImeTouchListener`).

### imeloop-2: a tap restarts the new owner's input
- A text field that already has focus in the Cube's app would not open the keyboard after the app lost the IME: its window kept focus, so the app had no reason to start input again. So a touch that moves the owner asks that screen's focused app to start input again, through the stock path IMMS uses after a user switch (`scheduleStartInputIfNecessary`: deactivate, then activate). The verifier noted that an activation alone restarts no client that was never deactivated.
- The restart runs when the finger goes down, and a text field opens the keyboard when it comes up, so the restart is normally done first. If the Cube's app is very busy, the first tap may not open the keyboard; a second tap does.
- Controller Focus changes send the same restart. A window gaining focus does not: its app starts input by itself.
- To change: `gammaosImeUserAction` in WindowManagerService.java and `gammaosStartInputAgain` in InputMethodManagerService.java.

### imeloop-3: the main screen takes the keyboard when an app comes to the front there
- Chosen: a game or app that comes to the front on the monitor (or a dialog that opens there) takes the IME, as the verifier advised, so an app on the main screen can always type. That includes Nano's Quick Menu closing over a game, which brings the game's window back. A keyboard open on the Cube's screen then closes; tap the field again.
- Also: with Controller Focus holding the controller on the Cube's screen, a window gaining focus on the monitor still takes the owner. A text field reached with the controller in the Cube's app then gets no keyboard until a tap there or a new Controller Focus choice.
- Other choice: let only touch and Controller Focus move the owner. Then a monitor app could get no keyboard after the Cube's screen was touched, until the monitor was clicked or Controller Focus moved.
- To change: drop the `gammaosImeGains` bits in RootWindowContainer.java (`afterFocusPass` keeps the owner when no gain is passed).

### imeloop-4: not chosen: the smaller fixes
- The verifier's smaller fix, an IMMS guard that refuses restarts IMMS caused (deactivated, activated, unbound) while another screen's client holds the IME, was not used alone. It leaves two possible owners, so the last app to ask wins, and an app that asks again for its own reasons (a page that restarts input) could still take the keyboard back and forth. The owner rule refuses every request from the other screen, whatever its reason.
- Reverting Thimsy's hunk (display 0 only) would stop the loop but leave the Cube's app with no keyboard while a game runs on the monitor (the 4.2.5 gap in dual_screen_43_plan.md).
- No InputDispatcher change: the touch comes from WindowManager's own pointer listener on each display, which sees every touch. Thimsy's InputDispatcher skips the focus path for a tap on the Cube's focused app, so its policy call would miss those taps.

### imeloop-5: not changed here
- The IME rebind churn on the Cube's screen (NanoImeService starting input thousands of times, "Service connected without a token") followed the client switches. It should stop with one owner; TODO step 4 checks it.
- The frozen picture with the Cube's screen as main and an app on the monitor is very likely the same loop (the monitor is then the own-focus second screen). TODO step 6 checks it.
- Log noise seen in the capture is left here: "No service published for: virtualdevice" stack traces in Nano mode, and the USB gadget UDC retries while the dock is in host mode. The UDC retries are fixed later in build 44 by usbhostloop.

### imeloop-6: what was checked here
- WindowManagerService.java, RootWindowContainer.java, DisplayContent.java, GammaosImeOwner.java, InputMethodManagerInternal.java and InputMethodManagerService.java compile together against the build 43 services jar (javac, 0 errors). The patch applies to the base with `git apply --cached` and gives the intended tree; only those six sections differ (three new).
- tests/unit/test_ime_owner.py runs the owner decisions on the host, compiled from the patch, with a model of IMMS and two clients. With the old rule the model never settles (over a thousand switches); with the owner rule every case settles at once: Brave gaining focus, a tap on each screen, a Controller Focus change, and 100 stale restarts that switch nothing. It also checks the wiring in the patch.
- Targeted tests pass: test_ime_owner 5, with test_dual_screen, test_dual_switch, test_screen_arrangement and test_sync_patch (50 in all). The quick suite ran 644 tests: all passed (61 skipped).
- Not run: nothing on a Cube (TODO.md), and no Android framework test (atest) in the AOSP tree.

## dualscreens: a monitor that keeps a frozen frame or stays black (TODO.md, "Dual Screen display fixes (build 44)")

Owner report from test 43: (1) in Dual Screen with Main Screen = Built-in Screen, the monitor (then the second screen) kept showing a frozen last image until Main Screen went back to the monitor. (2) Once, Dual Screen to Docked left the monitor black until the dock was plugged in again.

### dualscreens-1: why the monitor froze (bug 1)
- Cause: the vendor composer commits nothing for a display with no layers. It returns "No job to commit" (ERR_NO_JOB) and gives no present fence, so the display controller keeps scanning out the last frame. With the Cube's screen main, Nano draws nothing on the monitor by design (fix-dualscreen2-5: "the monitor shows only the Android app there, black without one"), and no secondary home starts there (dualswitch-1). With no app on the monitor it had no layer at all, so it kept the main screen's last frame from before the swap.
- Checked in the composer's code (`SprdExternalDisplayDevice::commit` in `hwcomposer.unisoc.so`, from out/.dock/work/dpmodes-composer/hwc.dis): it refuses a frame when its layer count is 0 ("No Job to commit, totalLayerCount") or when the display is blanked (its power mode OFF). The count is the frame's layers, not the client target, so a client target alone would not help.
- The same happens elsewhere: a game that closed while Nano's monitor layer was hidden (test 43, dualswitch-2), and the first second of a game's start (test 43: 64 frames at 60 Hz).

### dualscreens-2: an empty monitor gets one black layer after 2 s
- Chosen: SurfaceFlinger gives a monitor that has had no layer for 2 s one opaque black colour layer, under all other layers of its layer stack. It goes as soon as anything else shows there. An opaque app over the whole monitor hides it, so the composer never gets it beside an app (no extra layer on the display controller). This is the "black without one" of fix-dualscreen2-5.
- Why 2 s: a game's start leaves the monitor empty for about 1 s. Its last frame stays for that time, as before, so a game start shows no black flash.
- Only a monitor that is switched on, enabled and not mirroring the panel. The panel is unchanged: Nano owns it, and while its layer is hidden over a game the panel keeps Nano's last frame, as in test 43.
- Not chosen: a Nano surface on the monitor as the second screen (fix-dualscreen2-5 left it out because of multi-layer composition on DPU1, and Nano's second-screen surfaces are made for a 720x720 panel); a black layer from WindowManager (it would sit in the same layer stack as Nano's root layers on the panel, and miss the moments between a swap and WindowManager's own update).
- To change: `kEmptyHold` in GammaMonitorWatch.h; `gammaPrepareBackdrops`, `gammaAddBackdrops` and `gammaAfterBackdrops` in SurfaceFlinger.cpp.

### dualscreens-3: what the captures show about Dual Screen to Docked (bug 2)
- The captures (lockup cap-*-131930, logcat-130413) do not contain the black monitor. They contain four switches between Dual Screen and Docked (13:02:10, 13:02:52, 13:22:27, 13:22:32). At each one the panel is switched off or on ("Setting power mode 0/2 on display 0", 400 to 670 ms in the composer). The bursts of "No job to commit" around 13:20:00, 13:22:26 and 13:22:32 came from the panel, which had no layer while Nano moved its menu: no "Invalid present fence" came with them, so the pacesetter (the monitor) presented normally. The run after 13:02:53 came from the monitor, empty once hakuX was gone (dualswitch-3). The DisplayPort driver logged nothing at the switches, and the monitor kept its mode (no setDesiredMode).
- "Trying to change power mode on inactive display" is the stock foldable warning for the panel beside the active monitor. It is harmless and no longer logged since dualswitch-3.
- Three ways a switch can leave the monitor with no new frame, from the code: (a) the composer refuses every frame because it thinks the monitor is blanked (its blank flag), (b) the display controller takes frames but never shows them (no vblank, so the present fences never signal; the panel's power-off also turns PIXELPLL off, which every DP mode runs from: dp_modes_feasibility.md, though tests A1 and B4 saw no effect), (c) its vsync stops (gammaCheckMonitorVsync then paced it from predicted vsync until it was unplugged). Only a replug cleared each of them, as in the report.
- Not found: which of them happened in test 43.

### dualscreens-4: a monitor that shows nothing is switched off and on
- Chosen: SurfaceFlinger switches a monitor off and on at the composer, as a sleep and a wake do, when (a) the composer gave no present fence for 120 frames in a row that had a layer, (b) a present fence is still unsignalled 2 s after its frame, with 30 more frames presented after it, or (c) its vsync watchdog would give its vsync up while its frames don't reach the screen either (a present fence pending 2 s, with no later frames needed, since SurfaceFlinger may hold them back behind it, or the run of refused frames). A monitor whose vsync stops but whose frames reach the screen is paced from predicted vsync, as before. With the composer fix's SLEEP, off and on stops and restarts DPU1 with its clocks set up, as at a plug-in; off and on clears the composer's blank flag either way. Android's power state is not touched. A new vsync grace starts, vsync is asked for again, and the monitor gets a full frame.
- At most 2 tries, 10 s apart. 5 s of frames that reach the screen give the tries back. Not during a vsync grace (the first seconds after a mode change, a plug-in or a power-on), when a monitor retrains and shows nothing for a moment. A composer that signals a fence only when the next frame replaces it is not taken for (b) while nothing changes (the 30 frames).
- The panel's power-off (Dual Screen to Docked) now also asks for a frame at once, so a monitor that shows nothing is noticed on the next frame, not at the next input.
- The composer refuses a power mode for a monitor it has seen unplugged (`mInit` false), so a try during an unplug does nothing there.
- Other choice: only log it. Then a black monitor still needs a replug.
- To change: the constants in GammaMonitorWatch.h (`kMaxTries` 0 turns the recovery off); `gammaWatchPresent`, `gammaCheckMonitorFrames`, `gammaRecoverMonitor` and the `recover` list in `gammaCheckMonitorVsync` (SurfaceFlinger.cpp).

### dualscreens-5: not changed
- The panel showing Nano's last frame while its layer is hidden over a game (dualscreens-2).
- The kernel: whether the panel's VPU power domain turning PIXELPLL off can stop DPU1 is still open (dp_dock_findings.md R-04, Q-04). A driver change (DPU1 holding the PLL) needs a device test first.
- Moving the composer's power calls off SurfaceFlinger's main thread (dualswitch-4).

### dualscreens-6: what was checked here
- SurfaceFlinger.cpp passes the AOSP build's own clang command (`-fsyntax-only`, with `-Wthread-safety -Wconversion -Werror`), with the same 10 old warnings and no new one. The patch applies to the base with `git apply --cached` and gives the intended tree; only SurfaceFlinger.cpp, SurfaceFlinger.h and the new GammaMonitorWatch.h differ.
- tests/unit/test_surfaceflinger_monitor.py runs GammaMonitorWatch.h on the host (13 cases: the 2 s hold through a game start, black for an empty monitor, the backdrop going, no backdrop off or mirroring, refused frames, the pending fence needing time and later frames, a stopped vsync alone being no stall, the tries and their reset) and checks the wiring in the patch. test_surfaceflinger_yuv420.py has the new blobs; test_surfaceflinger_vsync.py and test_surfaceflinger_bypass.py follow the new call and include.
- Targeted tests pass: test_surfaceflinger_monitor 10, test_surfaceflinger_vsync 4, test_surfaceflinger_yuv420 5, test_surfaceflinger_bypass 6, test_dual_switch 7, test_dual_screen 24, test_screen_arrangement 10, test_sync_patch 4, test_ime_owner 5. The quick suite ran 654 tests: all passed (61 skipped).
- Not run: nothing on a Cube (TODO.md), and no SurfaceFlinger build or atest in the AOSP tree.

## res1440row: each mode once in Output Resolution (TODO.md, "Output Resolution: each mode once (build 44)")

Owner request (2026-12-01): "Only a single 1440p option should be shown." On a 1440p monitor Output Resolution listed "Auto (2560 x 1440)" and "2560 x 1440 (native)" (edid1440-6).

### res1440row-1: the entry Auto runs at goes into Auto's row
- Chosen: Auto stays the first row and still names what Auto runs ("Auto (2560 x 1440)"). The entry at that mode (the same size, within 0.5 Hz) is left out below it. So a 1440p monitor lists "Auto (2560 x 1440)", 1920 x 1080 and 1280 x 720, and a 4K TV lists "Auto (1920 x 1080)" with no separate 1920 x 1080. This holds for every mode, not only 1440p. When Auto's mode is not offered (an older framework without the `auto` line, or a rate Dual Screen hides), nothing is left out, as before.
- Other choice: keep both rows, with Auto's row reading just "Auto" when its mode is listed. Then two rows still lead to 1440p, and Auto's row no longer says what it runs.
- To change: `monmode::withoutAuto` (NanoMonitorMode.cpp) and its call in `monitorModeChooser` (NanoMenuMonitorMode.cpp).

### res1440row-2: the "(native)" mark
- Chosen: the mark is still worked out on the whole list (autores-5), then follows its entry. When that entry is Auto's, no row says "(native)": Auto's description already says it uses the monitor's own resolution. The mark never moves to another rate at the native size, so a 1080p 120 Hz monitor does not get "1080p 120Hz (native)". A 4K TV keeps "4K60 (4:2:0) (native)".
- Other choice: "Auto (2560 x 1440) (native)". It is longer and would need a new fit check in 21 languages.
- To change: the `native` argument of `monmode::withoutAuto`.

### res1440row-3: a kept mode that is Auto's
- Chosen: a mode kept per monitor that is the same as Auto's (a `2560x1440@60` kept in tests 42 or 43) is listed only as Auto, and the cursor starts on Auto. X on Auto then sends `auto` as before: system_server drops the kept mode, and the monitor stays at the same mode. So a mode the same as Auto's can no longer be kept from Nano; it only matters if Auto's pick changes later (for example after a crash turns the native step off, autores guard). The External Display row still shows a kept mode without "Auto", as before, until Auto is chosen.
- The mode store, the 15 s trial, Keep and Revert, Auto and Forget Monitor Resolutions in system_server are unchanged. `cmd display gammaos-monitor-mode try` can still keep any offered mode.
- Other choice: X on Auto with a kept mode that is Auto's does nothing. Then the kept mode could only be cleared with Forget Monitor Resolutions.
- To change: the `sel == 0` branch of `monitorModeChosen`.

### res1440row-4: no new text
- The rows use the strings they had ("Auto (%s)", "%s (native)", the entry labels), so no translation changed and the fit checks in tests/unit/test_text_fit.py still cover them.
- Checked here: NanoMenuMonitorMode.cpp and NanoMonitorMode.cpp pass Nano's AOSP clang `-fsyntax-only` with no error or warning. The new gtest `MonitorMode.ListsAutosModeOnce` (NanoMonitorMode_test.cpp) runs on the host through tests/unit/test_nano_units.py, which also checks the chooser's wiring. Not run on a Cube (TODO.md).

## scrapewait: the scraper waits 24 hours, and a scrape keeps the Cube awake (TODO.md, "Boxart scraper: 24-hour waits, awake while it runs (build 44)")

### scrapewait-1: every scraper wait is 24 hours
- Owner (2026-12-01): change every scraper wait from 30 days to 24 hours.
- Chosen: `kScrapeRecheckSecs` in NanoScrapePlan.h is 24 hours. It is the scraper's only wait: a game the service did not know (`notFoundWaits`, scrape44-4) and extra media it did not have (`extrasMissingWaits`). Both now go through `recheckWaits`. Overwrite and Scrape This Game still ask again at once, and so does any change in how the game is asked (scrape44-4).
- The index keeps the time of each answer (`nfwhen`, `xwhen`), so answers saved by build 43 follow the new wait at once: one older than 24 hours is asked again at the next scrape.
- Not changed: the ES-DE store's 30-day rule for a game in no folder (NanoEsdeStore.cpp) is not a scraper wait.
- To change: `kScrapeRecheckSecs` in NanoScrapePlan.h.

### scrapewait-2: extra media with a clock set back
- Chosen: missing extra media whose answer is dated in the future (a clock set back) is asked again, as a not-found game already was. Before, it waited until the clock passed the answer.
- To change: `recheckWaits` and `extrasMissingWaits` in NanoScrapePlan.h.

### scrapewait-3: the scrape service holds a timed wakelock
- Bug: the scrape service held no wakelock. A scrape stopped when the Cube slept by the power button or the lid, or by Android's screen timeout over an app that does not pin the screen (a game Nano started is pinned on, menusleep fix-sto-3, so it is the lid or Power there; review44 round 3, rr3-11).
- Chosen: the service holds the kernel wakelock `nano_scrape` from its start to its end. It is armed with a 60 s timeout and armed again every 15 s by the progress reporter, so a crashed or killed service lets the Cube sleep within 60 s. It is let go after the last progress is written, and on the early error exit. init gives the service `BLOCK_SUSPEND` for it (gammaos-nano.rc); its domain needs no new SELinux rule. This is the same pattern as Nano's `nano_mtp`.
- The screen still goes off as before; only the system sleep waits. The CPU runs at the screen-off clocks Nano sets.
- Not changed: Nano's own screen timeout on the menu. It still does not start while a scrape runs (`idleSleepTick`, `mScrapeRunning`), as before. Since menusleep, the home that follows a scrape also holds the screen on at the menu (`screen_hold`, fix-sto-4 and fix-sto-8).
- Note: a scrape that hangs on the network keeps the Cube awake until the request times out or the scrape is cancelled.
- Linux (review44 round 3, rr3-14): the 24-hour waits (scrapewait-1, -2) are NanoScrapePlan.h's and carry with scrape44-10, with `xmiss` and `xwhen` kept in index.json. The wakelock is Android's (`/sys/power/wake_lock`, `BLOCK_SUSPEND` from init): on Linux `stayAwake` and `sleepAllowed` go behind a nanoplat seam that takes a logind sleep inhibitor (`Inhibit("sleep", ...)`, as `systemd-inhibit` does) or writes `/sys/power/wake_lock` where the kernel has it.
- To change: `kScrapeWakeLockMs` and `kScrapeWakeRearmMs` in NanoScrapePlan.h, `stayAwake` and `sleepAllowed` in NanoScrapeWorker.cpp. To drop it, remove those calls and `BLOCK_SUSPEND`.

### scrapewait-checks: what was checked here
- Host tests: `NanoScrapePlan_test.cpp` has 21 tests now (`ANotFoundGameWaits24Hours`, `MissingExtraMediaWaits24Hours`, `TheScrapeServiceStaysAwake`), run by test_scrape_plan. The wiring check `test_the_scrape_service_stays_awake` (tests/unit/test_nano_units.py) checks the calls and the rc line.
- NanoScrapeWorker.cpp and NanoMenuScraper.cpp pass Nano's AOSP clang command (`-fsyntax-only`) with `-Wall -Werror -Wunused -Wunreachable-code`, and NanoScrapePlan_test.cpp with `-Wall -Wextra -Werror`.
- Not run: the AOSP unit test module and anything on a Cube (TODO.md).

## mtpproc: Nano watches the process that runs MTP (TODO.md, "MTP host process (build 44)")

### mtpproc-1: how Nano finds the MTP host
- Test 43 finding: Nano looked for MTP's threads in `com.android.providers.media.module`. On the Cube MTP runs in `android.process.media` (logcat's MtpServer and MtpDatabase lines come from that pid). So `sys.gammaos.nano.mtp_active` never turned on and `nano_mtp` was never held. In Thimsy, com.android.mtp runs in `android.process.media` with the Downloads provider.
- Chosen: the host is the process that has the MTP function's data endpoints open: `/dev/usb-ffs/mtp/ep1` and up (FunctionFS, as on the Cube), or `/dev/mtp_usb` (the kernel MTP function). `ep0` does not count: system_server opens it itself (`openControl` in com_android_server_UsbDeviceManager.cpp) and hands MtpService a copy. Before MtpServer opens the endpoints, `android.process.media` stands in by its name, then the module. A process of another name counts only with the endpoints open, so another device's MTP app is found too (`usbguard::pickMtpHost`).
- Cost: each look reads `/proc/*/cmdline` (as before) and the open files of the two named processes. Every process's open files are read only when neither has the endpoints, and at most every 30 s (`kHostScanMs`). A host found by its endpoints is kept while the same process runs; one found by name is looked for again every 5 s (`kHostFindMs`, `usbguard::HostSearch`).
- The log names the host: "usb: mtp host is pid N (android.process.media, its MTP endpoints open)".
- To change: `pickMtpHost`, `isMtpEndpoint` and the constants in NanoUsbGuard.h; `mtpFindHost` in NanoMenuMtp.cpp.

### mtpproc-2: the thread filter stays MtpServer and "AsyncIO work"
- Checked in the sources: MtpServer.java names its thread "MtpServer"; MtpFfsHandle's event threads keep that name; PosixAsyncIO.cpp names its worker "AsyncIO work". These are the same in `android.process.media`. The Downloads provider's threads there are left out, as the FUSE daemon's were in the module (new gtest `TheMtpAppsProcessIsMeasured`).
- Not covered: a device with the kernel MTP function (`/dev/mtp_usb`) writes received files from a kernel thread, which no thread of the host counts. The host is still found there, but a copy to the device may not count as activity. The Cube uses FunctionFS (`vendor.usb.use_ffs_mtp=1`).
- To change: `isMtpThread` in NanoUsbGuard.cpp.

### mtpproc-3: the stall's file checks look below FUSE
- Found while checking the stall logic against `android.process.media`: in that process `/storage` is the FUSE mount, not the storage below it as in the module. A stat through the fd link would go through FUSE, and could wait for good on a stuck FUSE daemon, which would stop Nano's USB-C thread.
- Chosen: a `/storage/emulated/<user>/...` link is looked at as `/data/media/<user>/...`, and `/storage/<volume>/...` as `/mnt/media_rw/<volume>/...` (`usbguard::storageLookPath`, the same mapping as FakeJNI.cpp). It is the same file in both processes, so the module case is unchanged. Links already below FUSE are still looked at through the fd link. Nano runs as root in the permissive bootanim domain, so it can stat those paths.
- The rest of the stall and writing logic works on the host's pid and MTP's thread counts, so it needed no change. An MTP thread waiting on FUSE shows state D, which already counts as progress.
- To change: `storageLookPath` in NanoUsbGuard.cpp, `mtpHostWriteFiles` in NanoMenuMtp.cpp.

### mtpproc-4: the watchdog keeps its by-name check
- Chosen: the USB watchdog counts the host as alive when `mtpFindHost` finds one, by endpoints or by name, as before (the module is always running). It does not require the endpoints. Otherwise a charger typed as a computer's port (MtpService is not started without a configured link) would make it set File Transfer up again every few seconds.
- Effect: if `android.process.media` dies while the module runs, the watchdog does not notice, as in build 43. While a computer has MTP set up, the mtpfreeze binding (`BIND_AUTO_CREATE`) has Android start MtpService again; otherwise the next plug-in starts it (its USB_STATE broadcast).
- To change: pass `mtpHost.byEndpoints` instead of `pid > 0` to `mUsbWatch.check` in `usbModeTick`, only while the gadget is configured.

### mtpproc-5: the OOM pin goes to the host, and the old value comes back
- Chosen: the apply worker and the watchdog pin the host found (`mtpPinHost`) at oom_score_adj -1000. A host pinned before that is no longer the host gets the value it had before the pin, if it is still at -1000. Before, it always got -700, which is right for the module (persistent) but not for `android.process.media`. When the value before the pin is unknown (a Nano that ended pinned it), -700 is used, as before.
- Note (corrected in review44 round 1, rr1-17): ActivityManager writes oom_score_adj again only when the adj it computes changes (OomAdjuster: `curAdj != setAdj`), so a -1000 written after the binding settled normally stays. The pin keeps only the kernel's OOM killer off the host: lmkd picks its victims from the adj ActivityManager registered with it (LMK_PROCPRIO, 100 while mtpfreeze's binding holds the host), not from `/proc/<pid>/oom_score_adj`. The binding is what keeps the host from the freezer and from lmkd (mtpfreeze-5).
- To change: `mtpPinHost` in NanoMenuMtp.cpp.

### mtpproc-6: a frozen MTP host is logged, not fixed here
- Found in the test 43 capture (scratchpad mtptest2/stall/freezer.txt): `android.process.media` (pid 2172) was frozen by Android's app freezer, its MtpServer thread in `do_freezer_trap`, about 3 hours after MTP was set up. A frozen host answers nothing, so the computer sees the Cube hang.
- Cause: com.android.mtp is `android:persistent="true"`, but in Nano mode `startPersistentApps` skips every persistent app but the network stack (`sys.gammaos.minimal_boot`). The process is then started for the Downloads provider or for MtpReceiver, as a plain app process. MtpService is a plain started service, so after about 30 minutes the process counts as cached and is frozen.
- What this item does: a copy that a freeze stops is still reset by the stall watchdog (setting the functions again sends USB_STATE; Android should thaw the process to deliver it, not checked on a Cube). A freeze while no copy runs is not reset. The log now says "frozen by Android" in the host and stall lines (`mtpHostFrozen`, read-only).
- Not done here: the fix for the freeze itself. mtpfreeze does it: UsbDeviceManager keeps MtpService bound while a computer has MTP or PTP set up (mtpfreeze-1), rather than com.android.mtp started as persistent in Nano mode (that keeps `android.process.media`, about 120 MB RSS here, running from boot).

### mtpproc-checks: what was checked here
- Host tests: NanoUsbGuard_test.cpp has 30 tests now, 4 new (`TheMtpHostHasTheEndpointsOpen`, `TheMtpHostIsLookedForSparingly`, `TheMtpAppsProcessIsMeasured`, `StallFilesAreLookedAtBelowFuse`), run by test_usbguard. The wiring check `test_nano_finds_the_mtp_host` (tests/unit/test_nano_units.py) checks the calls.
- NanoMenuMtp.cpp, NanoUsbGuard.cpp and NanoMenuOverlay.cpp (NanoMenu.h) pass Nano's AOSP clang command (`-fsyntax-only`) with no error or warning.
- No user-visible text changed: only log lines.
- Not run: the AOSP unit test module and anything on a Cube (TODO.md).

## mtpfreeze: the MTP host stays bound while a computer uses MTP (TODO.md, "MTP stopping about an hour in, USB adb going with it (build 44)")

Test 43 finding (2026-12-01): about 74 minutes after MTP came up, Windows could no longer browse the Cube and adb over USB went "(no serial number) offline". Android's app freezer had frozen `android.process.media`, the process that runs com.android.mtp's MtpServer (mtpproc-6). MtpReceiver starts MtpService with a plain startService(), which keeps its process important for only 30 minutes (OomAdjuster `MAX_SERVICE_INACTIVITY`), and Nano's minimal boot skips the persistent apps GammaOS counted on. UsbDeviceManager now keeps MtpService bound from system_server while a computer has MTP or PTP configured (`MtpHostKeep` in services/usb).

### mtpfreeze-1: a binding from system_server
- Chosen: UsbDeviceManager's UsbHandler binds MtpService as the current user, from the first statement of `updateUsbStateBroadcastIfNeeded`, while configured with MTP or PTP, and unbinds when unplugged or the mode changes.
- Other choices: the persistent gate in ActivityManagerService (that would keep `android.process.media`, about 120 MB, resident from boot), or a foreground service in MtpService (that needs a notification and runs into Android 14's rules on starting one from the background).
- To change: `updateMtpHostKeep`, `keepMtpHost` and `releaseMtpHost` in UsbDeviceManager.java.

### mtpfreeze-2: the binding's flags
- Chosen: `BIND_AUTO_CREATE | BIND_FOREGROUND_SERVICE` only, so the process sits at adj 100 (foreground bound service), well below the freezer's cutoff (900) and the low memory killer's. A bind also unfreezes a process that was frozen.
- Never: `BIND_IMPORTANT` (a persistent adj), `BIND_WAIVE_PRIORITY`, `BIND_ALLOW_OOM_MANAGEMENT` or `BIND_NOT_VISIBLE`.
- To change: `bindMtpHost` in UsbDeviceManager.java.

### mtpfreeze-3: the binding follows MtpReceiver's own start and stop rule
- Chosen: kept when configured with MTP or PTP, released when unplugged or neither is set, left alone in between (as while the computer is suspended), so MtpService runs exactly while it is bound (`MtpHostKeep.decide`). A bind that fails (an image without com.android.mtp, other GammaOS devices) is logged once per session and not retried in it. A binding that dies (the package replaced or force-stopped) is made again while MTP is up.
- The session is MtpReceiver's, so it can outlast the user's file transfer: with USB debugging off, charging only (Nano's `usb none`) is still MTP to Android (UsbDeviceManager passes `getAppliedFunctions(FUNCTION_NONE)`, which is `getChargingFunctions()`, MTP with the data locked), and MtpReceiver still starts MtpService there, a server with no storage that the computer still talks to. So the binding stays until the cable comes out. That costs the process's memory and nothing else (no wakelock, sleep unchanged).
- Kept on purpose: releasing on `USB_DATA_UNLOCKED` instead would let the freezer take an MtpServer that still answers the gadget.
- To change: `MtpHostKeep.decide` and `MtpHostKeep.step` in services/usb.

### mtpfreeze-4: nothing else changes
- Chosen: no change to the freezer, to MTP's FunctionFS code or to Nano. No wakelock is taken, so a cable left in still lets the Cube sleep (fix-mtp-2). The EP0 question (TODO.md) waits for a USB trace.

### mtpfreeze-5: Nano's MTP host and the binding are the same process (the merge with mtpproc)
- Checked at the merge: the binding keeps com.android.mtp's MtpService, which runs in `android.process.media` (its manifest's `android:process`). Nano's host is the process with the MTP endpoints open, else `android.process.media` by name (mtpproc-1). So Nano's watchdog, its stall and writing checks and the binding all mean the same process, and Nano needed no change.
- Nano's -1000 oom_score_adj pin (mtpproc-5) stays. It is written only when the apply worker runs or the host changes, not on a timer. Corrected in review44 round 1 (rr1-17): ActivityManager rewrites the file only when its computed adj changes, so the -1000 normally stays while the binding holds; it guards against the kernel's OOM killer only, since lmkd uses the adj ActivityManager registered (100 while bound). On Android the binding is what keeps the host from lmkd and the freezer. The TODO step that reads oom_score_adj expects -1000 and accepts 100 after an adj change.
- Nano's comments and log lines already name com.android.mtp in `android.process.media` (mtpproc), so the notes mtpfreeze made about them were done there.
- To change: drop the pin on Android (`mtpPinHost` in NanoMenuMtp.cpp) once a Cube test shows the binding alone holds.

### mtpfreeze-checks: what was checked here
- MtpHostKeepCheck (host check, the command in Nano's test/README.md) and tests/unit/test_mtp_host_keep.py: the check, the added UsbHandler code run against stand-ins (order, failed bind, binding died, user switch, ten cycles), the hook's place, the flags, no wakelock.
- At the merge: MtpHostKeep.java and UsbDeviceManager.java compile with javac against the built framework jars; NanoMenuMtp.cpp passes Nano's AOSP clang command (`-fsyntax-only`).
- Not run: AOSP's `UsbTests:UsbHandlerTest` and anything on a Cube (TODO.md).

## mtpdata: MTP on the card's own mount, and exact sizes over 4 GiB (TODO.md, "MTP direct access to the card, and exact sizes over 4 GiB (build 44)"; mtp_transfer_findings.md)

The design is in mtp_transfer_findings.md. These are the points the build 44 merge settled.

### mtpdata-1: merged before sdcard-speed; MTP stays on FUSE until the card is mounted sdcard_rw
- mtpdata assumes the card mounted with group sdcard_rw (1015) and mask 0007, which sdcard-speed's vold change makes. test44 takes mtpdata after mtpfreeze and before sdcard-speed, so for one merge the stock mount (root:media_rw 0770, group 1023) is in.
- Checked: `MtpStorage.chooseFilePath` uses `/mnt/media_rw/<card>` only when `persist.gammaos.mtp.direct` is not false and `Os.stat` and `Os.access(R_OK | W_OK | X_OK)` on it succeed. `android.process.media` holds 1015 and 1077, not 1023, so on the stock mount `access` fails with EACCES and MTP keeps `/storage/<card>`. `toMediaStorePath` is then the identity, `renameInMediaStore` does nothing and the extra scans after a failed send or delete are skipped (`isDirectPath` false), which is build 43's behaviour. Internal storage is never direct.
- So nothing depends on the order: without sdcard-speed MTP works as in build 43, with it MTP goes direct. sdcard-speed's merge must keep the visible card's group at sdcard_rw (not media_rw) for MTP to go direct.
- Settled at the sdcard-speed merge: test44 now mounts the visible card with group sdcard_rw and mask 0007 (sdcardspeed-1), so MTP goes direct.
- To change: `chooseFilePath` in MtpStorage.java; the kill switch `persist.gammaos.mtp.direct`.

### mtpdata-2: Nano's MTP host checks see the card's own mount (the merge with mtpproc and mtpfreeze)
- Checked at the merge: mtpdata changes only MtpStorage, MtpStorageManager, MtpDatabase, MtpPropertyGroup, MtpFfsCompatHandle and MediaProvider, none of which test44 had changed since nano-144. It runs in the same process as before (`android.process.media`), which mtpfreeze's binding keeps and Nano's host search finds (mtpproc-1, mtpfreeze-5).
- Nano's stall and writing checks list the host's storage fds with `usbguard::isStoragePath`, which takes `/mnt/media_rw/...` as well as `/storage/...`, and look at a link already below FUSE through the fd link itself (mtpproc-3). A file MTP writes on the card's own mount still counts, so `mtp_writing`, the card-scan wait and the stall reset work there; Nano needed no change.
- mtp_transfer_findings.md's note that Nano's watchdog read the media module was written before mtpproc; it now says what build 44 does.
- To change: `isStoragePath` and `storageLookPath` in NanoUsbGuard.cpp.

### mtpdata-checks: what was checked here
- At the merge: the 3-way patch merge had no AOSP file changed on both sides, and `git apply --cached` of the merged patch on BASE gives exactly the merged tree. MtpStorage.java, MtpStorageManager.java, MtpDatabase.java, MtpPropertyGroup.java and MediaProvider.java compile with javac against the built jars (no error), and so does MtpStorageManagerTest.java against those classes. MtpFfsCompatHandle.cpp, MtpFfsHandle.cpp and MtpFfsHandle_test.cpp pass clang `-fsyntax-only` with libmtp's defines and includes (Nano's device flags otherwise), with no error or warning. The MTP host tests (test_mtp_host_keep, test_nano_units) and the full quick suite pass; the branch added no host tests of its own.
- Not run: AOSP's MtpTests (MtpStorageManagerTest), mtp_ffs_handle_test and anything on a Cube (TODO.md).

## docknotice2: the dock notice stays on the Cube's own screen (TODO.md, "Dock notice on the Cube's screen (build 44)")

Test 43 finding: "The dock needs its own charger" showed for only about 5 s (300 frames of the launch message). In Docked mode it could also be drawn on the monitor that had no picture, so the owner never saw it.

### docknotice2-1: the notice stays until it is closed or no longer true
- Chosen: a notice stays on screen until one of these: Cross, Circle or Back is pressed, the screen is tapped, the dock is out for 5 s, or the dock powers the Cube (the Cube is the sink). "The dock needs its own charger" also goes when the picture comes (a DisplayPort connector is connected). "Plug the dock in again" also goes when the PD contract it lost is back, the Cube still the source. It does not go when the picture comes, since it is about the lost contract.
- A third line says how to close it: "Press Cross or Circle to close" (already translated in all 21 languages; with letter buttons it reads "Press A or B to close").
- While it shows it takes every key but power and volume, and the touch, so nothing behind it moves. A press or a tap counts only 0.6 s after it shows, so a press already on its way does not close it unseen. Since review44 round 1 (rr1-3) it takes them from the moment it is up at the home, drawn yet or not, and a press counts only 0.6 s after its first frame with the screen on: a screen turned off (Power, the screen timeout) makes it unseen again, so the press that wakes the Cube never closes it.
- The notice holds no screen (rr1-15, owner 2026-12-02: "No, normal timeout"): the screen timeout and Power turn the screen off as usual (in Docked mode the panel lit for it too), and the notice is still up after the wake.
- Why 5 s: it is the unplug that ends a plug-in (fix-docknotice-1, `kNoticeUnplugMs`). A dock that drops out and comes back sooner (a hard reset, a slow re-attach) keeps its notice. With a shorter time it went, and it could not show again in that plug-in. So a pulled dock's notice goes 5 s later. A replug with the charger in clears it once the Cube is the sink, the picture comes or the contract is back. The previous draft of this item had 1.5 s; the review changed it.
- Each notice still shows once per plug-in (`sys.gammaos.nano.docknotice` keeps that it was shown). A closed notice does not come back until an unplug of 5 s.
- To change: `kNoticeGoneMs` (now `kNoticeUnplugMs`) and `noticeHolds` in NanoTypec.h/.cpp; `kDockNoticeArmMs`, `dockNoticeKey` and `dockNoticeTouchFrame` in NanoMenuMtp.cpp.

### docknotice2-2: where it is kept, and who draws it
- Chosen: the notice on screen is in its own property, `sys.gammaos.nano.docknotice_up` ("1" the charger notice, "2" plug in again, "" none). The USB-C thread (whichever Nano process holds the typec lock) sets it and clears it when it is no longer true. The home clears it when it is closed.
- It is drawn only while Nano's home is in front: no game or app (`sys.gammaos.nano.app_launched`), no DS session, no launch waiting, not the setup wizard or the boot screen. The overlay draws it only while it is raised as the home. Behind a game it waits, and shows when the home comes back.
- Before: an atomic in the process that held the typec lock, shown by that process only, which could be the overlay parked behind a game. Then the 5 s ran out unseen.
- Not chosen: raising the overlay over a game for it. The game keeps the monitor, and a notice over a game is easy to close by mistake.
- To change: `dockNoticeHome` in NanoMenuMtp.cpp.

### docknotice2-3: the Cube's screen is turned on for it in Docked mode
- Chosen: in Docked mode with Nano's home on a monitor (the panel off), Nano sets `sys.gammaos.display.panel_notice` to 1 while the notice shows. system_server then arranges the screens as Mirror mode does (`GammaosScreenArrangement.arrangedMode`): the panel is on and is display 0, so Nano's home and the notice move to it, and the monitor shows the same picture if it can. SurfaceFlinger reads the ask the same way (`gammaMirrorArranged`): the panel takes the active display back, as in Mirror mode, and the monitor shows the panel's frame. Without that, SurfaceFlinger would still treat the screens as Docked and keep the monitor as the pacesetter beside a lit panel, a state no mode has. When the notice goes, Nano clears the property and the screens go back to Docked within about 1 s (LogicalDisplayMapper's mode watch). `persist.gammaos.display.mode` is not changed, so Settings and the Quick Settings tile still say Docked.
- Dual Screen: the notice counts as a menu, so Nano's UI moves to the Cube's screen for it (`uiOnPanel`). Mirror mode and Docked with no monitor: the panel is Nano's screen already.
- Any Nano process gives the same answer, as each reads the ask back from the property (`nanodisplay::panelForNotice`). A property left by a Nano that stopped is cleared by the next one.
- Why mirror's layout: it is the existing switch from Docked to Mirror in Settings, the one way the panel is lit with the home on it. DisplayManager and SurfaceFlinger take the steps of a switch to Mirror; only what starts it is new.
- The risk: the switch resizes display 0, as a mode switch in Settings does. It only happens at the home, never over a game or an app. With the dock's picture still up (the plug-in-again case can have one), the monitor shows the Cube's screen until the notice is closed.
- Other choice: never light the panel, and draw on the monitor only. That is what failed in test 43.
- To change: `panelForNotice` in NanoDisplayTarget.cpp, `dockNoticeTick` in NanoMenuMtp.cpp, `PANEL_NOTICE_PROP` and `arrangedMode` in GammaosScreenArrangement.java, `gammaosModeValue` in LogicalDisplayMapper.java, `gammaMirrorArranged` in SurfaceFlinger.cpp.

### docknotice2-checks: what was checked here
- Compile checks: clang `-fsyntax-only` with the AOSP build's flags on NanoMenuMtp, NanoMenuInput, NanoMenuRender, NanoMenuOverlay, NanoMenu, NanoDisplayTarget, NanoTypec and SurfaceFlinger.cpp (no new warnings); javac on LogicalDisplayMapper.java and GammaosScreenArrangement.java against the built jars, and GammaosScreenArrangementCheck run.
- Host tests: Nano's unit tests (Typec.NoticeStaysWhileTrue, Typec.NoticeLastsUntilTheDockChanges, DisplayTarget.PanelForADockNotice and the rest), test_text_fit (the close line in all 21 languages at 640x480, 720x720, 1280x720 and 480x640), test_dual_switch (the ask read the same way in SurfaceFlinger, LogicalDisplayMapper and Nano), test_screen_arrangement, test_dual_screen, test_surfaceflinger_monitor, then the full quick suite: 668 tests passed, 61 skipped. test_surfaceflinger_yuv420 pins SurfaceFlinger.cpp's new blob.
- Not run: anything on a Cube (TODO.md), and no AOSP build. Not covered: the Linux (Thimsy Base) side; it has no dock notice yet.

## usbhostloop: no USB gadget loop while docked (TODO.md, "USB host loop while docked (build 44)")

### usbhostloop-1: adbd's USB side waits; the USB mode is not set to none
- Test 43 finding: docked, adbd logged "timed out while waiting for FUNCTIONFS_BIND, trying again" every second, and init set the whole gadget up again each time (`sys.usb.config` mtp,adb), 120 times in 2 minutes. Cause: adbd opens its USB function and waits 1 s for the gadget to bind it, then opens it again. Each open sets `sys.usb.ffs.ready` to 1, which runs init's mtp,adb actions (init.usb.configfs.rc and the vendor's init.ums9620_2h10.usb.rc). With the Cube the USB host there is no gadget controller, so the UDC write fails ("No such device") and the bind never comes.
- Chosen: while the port has no gadget, Nano sets `sys.gammaos.nano.adb_usb_pause` to 1, and gammaos-nano.rc copies it to `sys.usb.adb.disabled`. That is AOSP's own switch for a device that acts as USB host. adbd checks it each time it opens its USB function and waits until it is 0 (packages/modules/adb/daemon/usb.cpp logs "pausing USB due to sys.usb.adb.disabled"). adbd keeps running, so adb over Wi-Fi keeps its connection.
- Not chosen: setting the USB functions to none. The `sys.usb.config=none` action in init.usb.configfs.rc runs `stop adbd`. That ends adb over Wi-Fi, and nothing starts adbd again until the functions include adb again. The AOSP switch is the equivalent that keeps adbd up.
- The user's USB mode (`sys.usb.config`, `persist.sys.usb.config`) is never changed, so there is nothing to put back. When the port is a device again, adbd goes on within about 1 s: one more wait times out, and its next open makes init bind the gadget. Nano sets File Transfer up again 3 s later, as before (`usbguard::DeviceRole`).
- Why through init: Nano runs in the bootanim domain, which may set `sys.gammaos.*` but has no rule for `sys.usb.*`. The Cube boots permissive, so a direct set would work there, but not on an enforcing build.
- To change: `AdbUsbPause` and `kAdbPauseMs` in NanoUsbGuard.h/.cpp, `adbUsbTick` in NanoMenuMtp.cpp, and the two `sys.gammaos.nano.adb_usb_pause` actions at the end of gammaos-nano.rc. Without those two actions it is off.

### usbhostloop-2: when it waits and when it goes on
- Chosen: "no gadget" is the test DeviceRole already uses: a USB PD port with a partner in the host data role, or no gadget controller in /sys/class/udc. It waits once that has held for 2 s (`kAdbPauseMs`), because a dock attaches as a device and swaps roles a moment later. It goes on at once when the port has its gadget again, so a computer plugged in next finds adb.
- Covered: a dock or hub on the PD port, and a plain OTG adapter (the gadget controller goes away). Waiting costs nothing there: adbd could not bind with no gadget anyway.

### usbhostloop-3: who sets it, and when
- Chosen: Nano's USB-C thread sets it, in the process that holds that thread's lock (as for the dock wakelock and MTP's activity), twice a second. Only that process writes, and only on a change. Its first look always writes, so a Nano that ended with 1 set is put right by the next one.
- Cost: the lock is taken only once the boot completes. A Cube that boots docked still loops until then.
- Cost: if Nano stops with 1 set and no Nano runs after it, adbd's USB side keeps waiting until Nano starts again or the Cube restarts. adb over Wi-Fi keeps working. File Transfer should keep working too (only adbd reads the switch), not tried.
- To change: the `adbUsbTick()` call in the loop in `typecStart`.

### usbhostloop-4: not changed here
- adbd still restarts at some USB role changes (dp_dock_findings.md S-29). This item adds no restart and does not remove one.
- With USB debugging off and Wi-Fi debugging on, the same switch applies: docked, adbd's USB side waits there too. Undocked, nothing changes.
- Nano's usbguard logic is unchanged: the cable debounce, the MTP watchdog and DeviceRole still read the same files and decide as before.
- Linux (Thimsy Base) has no adbd or Android init, so there is nothing to share there.

### usbhostloop-checks: what was checked here
- Host tests: NanoUsbGuard_test.cpp has 31 tests now, 1 new (`AdbsUsbSideWaitsWhileDocked`), run by test_usbguard. The wiring check `test_adbds_usb_side_waits_while_docked` (tests/unit/test_nano_units.py) checks the call, the property, the two init actions, and adbd's property name in the AOSP tree.
- Checked in the AOSP tree: adbd's `kPropertyUsbDisabled` check (usb.cpp), init.usb.rc's copy of `vendor.sys.usb.adb.disabled` (a vendor value would win over Nano's; not looked for on the Cube), and `stop adbd` in init.usb.configfs.rc's none action.
- NanoMenuMtp.cpp, NanoUsbGuard.cpp, NanoMenuOverlay.cpp (NanoMenu.h) and NanoUsbGuard_test.cpp pass Nano's AOSP clang command (`-fsyntax-only`, `-Wall -Werror`) with no error or warning.
- No user-visible text changed: only log lines.
- Not run: the AOSP unit test module and anything on a Cube (TODO.md).

## sdmovegate: launches while emulator files move to the card (TODO.md, "Card-move launch block (build 44)")

### sdmovegate-1: only what the move touches waits, in the menu over a game
- Test 43 finding: after hakuX was closed, the overlay's look after a game moved 726 MB of hakuX's `files/native` to the card for 51 s. Nothing showed it, and every launch from the overlay was refused with "Emulator files are moving to the microSD card. Try again when it finishes.", Android Settings too.
- Chosen: the overlay's launch primitive (`overlayLaunchCommand`) asks `nanomovegate::launchWaits` (NanoMoveGate.h). This Nano's move: only the packages whose files it moves wait. That is its stop list, kept as `mEmuMovingPkgs` until the move ends, and the DS host when the built-in DS emulator's folder moves. The other Nano's move, or a card's settings sync: every emulator waits, because Nano cannot tell which ones the other moves. Android Settings, browsers and plain apps start.
- A game waits for any move, as before (`overlayLaunchGame`, game=true).
- An emulator this move leaves alone starts as an app. Its card sync at the start is skipped while the move holds the lock. It was kept in step every 10 s before, so the risk is small.
- The home (not the overlay) is unchanged. A launch there ends the Nano process, which would stop the move part way. `isLaunchReady` keeps its conditions 5 and 6.
- To change: `launchWaits` and `emulatorPkgs` in NanoMoveGate.h, `overlayLaunchWaits` in NanoSdMove.cpp.

### sdmovegate-2: the wait shows the move, and the launch starts after it
- Chosen: a launch that waits on the look after a game's move opens the copy modal with the move's progress. A line under it says what comes next: "<app> starts once the move ends." or "Your game starts once the move ends.". In the home, and for the DS DRM hand-off, it says "Try again once the move ends.". Those are not queued: the home's re-fire could land on another item.
- The overlay launch is kept as its package and `am start` command (`mLaunchQueued`). `emuMoveWaitTick` starts it once nothing holds it. A newer launch replaces it, and one that starts at once drops it.
- Circle in the modal stops the move, as for any copy. The card gets back what it had, and the look does not try again this boot (`sys.gammaos.nano.emu_sd_failed` "all"). The queued launch then starts. Chosen over "Circle cancels the launch" so a slow card has a quick way out.
- The d-pad does not drop a queued launch while that modal is up. Back with the card toast (sdmovegate-5) does.
- Only the look after a game's move queues. A card's adoption, a move from the menu and the other Nano's move are said as before.
- The copy modal's bar now goes by bytes for every folder copy and move, so a big file moves it too (NanoFileJob counts the bytes it writes).

### sdmovegate-3: a slow card
- Chosen: the card counts as slow when a launch has waited 30 s with no bytes moved, or when the look after a game's move has run 2 minutes. Then the modal (opened if it was not up) says "The microSD card is slow: X of Y moved.". Its Circle hint stops the move.
- The bytes come from NanoFileJob: `Counters::bytesTotal` and `bytesDone`. `copyFd` adds what it writes as it writes. Files not copied (already there, merged, failed) count whole once counted, so the count ends at the total.
- To change: `kStallMs` and `kQuietSlowMs` in NanoMoveGate.h.

### sdmovegate-4: no silent big move after a game
- Chosen: the look after a game moves an emulator's new files silently only while the total stays at or under 64 MB (`kQuietMoveMaxBytes`), the emulators in the move's order. The others are offered once a boot (`sys.gammaos.nano.emu_sd_offered`). An 8 s message says "hakuX: 726.3 MB of new files" and "Move them with Game Settings > Move Emulator Files to microSD.".
- Cost: those files stay on internal storage until the owner moves them, or the next boot offers again.
- The size is counted on the render thread, as the look's other checks are, and stops past 64 MB. An offered emulator is counted in full once a boot, for the number in the message.
- Each folder the look checks is logged: its path, whether it is a link or a folder, its bytes and its group. This is to find why hakuX's `native` was a folder again.
- To change: `kQuietMoveMaxBytes`, `quietGroupsKept`, and the quiet block of `emuMoveStart`.

### sdmovegate-5: launches wait for the card to mount
- Chosen: with emulator files kept on a card (`persist.gammaos.nano.emu_sd` 1 and an adopted card id), a launch waits until `/storage/<card>/emulator_config` is there, or the card is mounted without that folder. It waits 15 s at most, once per Nano process.
- It waits only while a removable volume is there (`/dev/block/vold/public:*`). With no card in there is no wait. If that folder cannot be read (an enforcing build), there is no wait either.
- The overlay: emulators and games only, queued, with "Waiting for the microSD card..." and "Your game will launch shortly". The home: `isLaunchReady` condition 7. It has no package there, so it holds every home launch, but only during that wait.
- After 15 s launches go on as before, and the log says so. A card taken out later is the owner's choice and is not waited for.
- This is hardening. Test 43's boot set `ext_storage_ready` 7.7 s before the card mounted, but hakuX did not start before the mount.

### sdmovegate-6: not changed here
- Why hakuX's `native` was a folder again is still open. sdmovegate-4's log lines and TODO step 8 say what to look for. If hakuX replaces the link, the fix belongs in hakuX, or in a relink before its launch.
- Linux: the rules are in NanoMoveGate.h with no Android code, so the Linux build uses the same header when it gets the card move.

### sdmovegate-checks: what was checked here
- Host tests: NanoMoveGate_test.cpp (12 tests, new) runs as test_move_gate. NanoFileJob_e2e_test.cpp has 2 new tests (`MoveCountsItsBytes`, `ABigFilesBytesCountAsTheyAreWritten`) in test_filejob. MoveGateWiring (5 tests) checks the calls. MoveGateText (2 tests) checks the 7 new strings in 21 languages and that they fit at 640x480, 720x720, 1280x720 and 480x640.
- NanoFileJob.cpp, NanoMenuOverlay.cpp, NanoMenuPS3Folder.cpp, NanoMenuScraper.cpp, NanoMenuSystem.cpp and NanoSdMove.cpp pass Nano's AOSP clang command (`-fsyntax-only`) with no error or warning. NanoMenu.cpp has only its 3 old warnings. NanoMoveGate_test.cpp passes with `-Wall -Wextra -Werror`, the e2e test with `-Wall -Werror`.
- i18n_check.py: only its old failure ("panel" in NanoMenuMonitorMode.cpp), not from this item.
- Not run: the AOSP unit test module and anything on a Cube (TODO.md).

## sdcardspeed: emulators write the card's own mount, not FUSE (owner decision "B: card only"; TODO.md, "Emulators on the card's own mount (build 44)"; sdcard_speed_findings.md)

With hakuX's hard disk on the card, Fable hung on its first boot. While the card wrote, a file create through MediaProvider's FUSE waited up to 6.5 s, and hakuX makes its file calls on the emulated CPU's thread. On the card's own mount (`/mnt/media_rw/<id>`) the same create took about 6 ms. The measurements and the device steps are in sdcard_speed_findings.md.

### sdcardspeed-1: the card's files get group sdcard_rw, not media_rw
- Chosen (owner, "B: card only"): vold mounts a visible exFAT, NTFS or FAT card with group sdcard_rw (1015), mode 0770, instead of media_rw (1023). ext4, f2fs and iso9660 are unchanged. A card apps cannot see keeps external_storage.
- Not chosen: giving the emulators media_rw, which also opens internal storage below FUSE (`/data/media/0`), every other app's `Android/data` included. Nor a card mounted for group everybody (every app on the raw card).
- To change: `visibleGid` in system/vold/model/PublicVolume.cpp.

### sdcardspeed-2: only the shipped, signature-matched emulators get sdcard_rw and external_storage from ProcessList
- Chosen (since rr1-16): `ProcessList.startProcessLocked` adds both groups only for an emulator Thimsy ships and installs, signed like the APK it ships (`NanoPermGrantBridge.getsCardGroups`, `NanoCardGroups`). external_storage opens `/mnt/media_rw` (`root:external_storage` 0750). Never media_rw. Nano links a package's folders to the card's own mount only when that package gets the groups (rr2-2).
- Before (the sdcard-speed branch): both groups for any package on `PACK_IN_EMULATORS` (`NanoPermGrantBridge.isPackInEmulator`, now gone).
- Corrected in review44 round 1 (rr1-16): the list is by package name and includes `com.dsemu.drastic`, which Thimsy does not ship, so DraStic gets the groups when the user installs it (and so would any app installed under a listed name). Other processes hold sdcard_rw too, as sdcard_speed_findings.md ("Checks: who else uses the card") lists: the MTP process, MediaProvider, com.android.externalstorage, apps in the Android-folder-writable mount mode, Syncthing (sdcardspeed-4), and Nano and its scrape service. The README said "only the shipped emulators" and now lists them. Settled by rr1-16 (owner, "Only installed shipped apps"): only an emulator Thimsy ships and installs, signed like the APK it ships, gets the groups; DraStic does not.
- Known: nothing filters paths on the card's own mount. These emulators can reach the whole card there, including other apps' `Android/data` on the card and a "Nano Backup" folder on the card, which MediaProvider's storage denylist (ThimsyStorageDenylist) refuses them through FUSE. Internal storage keeps the denylist. sdcard_speed_findings.md ("Checks: who else uses the card") weighs this against the All files access they already have.
- To change: `NanoCardGroups.CARD_EMULATORS` and `getsCardGroups` in NanoPermGrantBridge.java (the block in ProcessList.java calls it).

### sdcardspeed-3: Nano's links name the card's own mount when the card allows it
- Chosen: Dolphin's moved folders and hakuX's `native` folder link to `/mnt/media_rw/<id>/emulator_config/...` when the card root has group 1015 with group rwx and SELinux is not enforcing (`sdDirectOk` in NanoSdMove.cpp), and (since review44 round 2, rr2-2) the installed app gets the card groups (`sys.gammaos.card_groups.<package>` is 1). Otherwise they link to `/storage/<id>/...` as before. Move Emulator Files makes new links that way (`addLinked`, the look after a game included). Every settings sync for the card puts existing links in the form the card allows before an emulator starts (`emuCardLinksForm`), except while a move of emulator files holds the move lock: the start-of-launch sync is then skipped (sdmovegate-1), so an emulator the move leaves alone starts with its links as they were, normally in the slower `/storage` form; a link in the direct form after `sdDirectOk` turned false would fail until the next sync (review44 round 1, rr1-21). The link readers (`cardEmulatorFolder`, `isCardEmulatorFolder`) take both forms. The other emulators keep `/storage/<id>/emulator_config` in their settings.
- To change: `sdDirectOk` and `sdLinkTarget` in NanoSdMove.cpp.

### sdcardspeed-4 (the build 44 merge): Syncthing keeps the card
- Found at the merge: the Syncthing service runs as system with the groups system, media_rw, external_storage and inet, and syncs a card folder on the card's raw mount (`/mnt/media_rw/<id>`, `canonicalFolderPath`). With the card's files in group sdcard_rw it would have lost every folder on the card.
- Fixed at the merge: `external/gammaos-syncthing/syncthing.rc` adds sdcard_rw to the service's groups, and its README says so. sdcard_rw opens nothing else on the device (sdcard_speed_findings.md).
- Checked at the merge: the other services that hold media_rw (gammaos-sharefs, gammaos-ota, gsid, update_engine, the nano_cache services, Nano and its scrape service) run as root, so the card's group does not matter to them. Nano also holds sdcard_rw. surfaceflinger does not use the card.
- To change: the `group` line of syncthing.rc.

### sdcardspeed-5 (the build 44 merge): the other card branches
- mtpdata: the visible card is now group sdcard_rw with mask 0007, which `android.process.media` holds, so MTP's access check passes and MTP uses `/mnt/media_rw/<card>` (mtpdata-1 settled).
- sdmovegate: NanoSdMove.cpp was the only AOSP file both sides changed, and it merged with no conflict. The quiet move after a game goes through `addLinked`, so its links take the direct form too. The card wait before a launch (sdmovegate-5) waits for `/storage/<card>/emulator_config`, which comes after the raw mount the direct links need. Corrected in review44 round 1 (rr1-5): its second branch, "mounted with no emulator_config", took vold's empty mount point during the card's check for the mount, so the direct links could dangle; it now requires `/mnt/media_rw/<card>` to be a mount (its own device) for either branch.
- biosfix (merged after this one): its `throughMoveLinks` and `isCardMoveFolder` already take both `/storage/<card>/emulator_config` and `/mnt/media_rw/<card>/emulator_config`, so it needs no change for the direct links (biosfix-4).

### sdcardspeed-checks: what was checked here
- The branch's host tests: `EmuSync.CardPathForms` and `EmuSync.ALinkToACardThatIsOutInEitherForm` (NanoEmuSync_test.cpp), and `MoveLinksLeadOnlyToTheCardsEmulatorFolders` in NanoButtonMapReaders_test.cpp, which now follows a link to the card's own mount.
- At the merge: `git apply --cached` of the merged patch on BASE gives exactly the merged tree. ProcessList.java and NanoPermGrantBridge.java compile with javac against the built jars (with libcore's core-oj in java.base for `FileDescriptor.getInt$`, which the tree before the merge needs too). NanoSdMove.cpp, NanoEmuSync.cpp, NanoHotkeys.cpp and NanoButtonMapReaders.cpp pass Nano's AOSP clang command (`-fsyntax-only`) with no error or warning. PublicVolume.cpp passes clang `-fsyntax-only` with Nano's device flags and vold's include dirs (not vold's exact flags), with no error or warning.
- Since review44 round 1 (rr1-20) tests/unit/test_nano_units.py `test_button_map_readers` builds and runs NanoButtonMapReaders_test on the host, its catalogue and fixtures taken from the patch with git apply.
- Not run: an AOSP build and anything on a Cube (TODO.md).

## biosfix: the BIOS installer's GameCube IPL, Dolphin's moved GC folder and Sys note, hakuX's dashboard (owner report from test 43; TODO.md, "BIOS installer: GameCube IPL and fonts, Dolphin's moved GC folder, hakuX's dashboard")

The branch's own open questions stay in TODO.md as "(decide)" items: biosfix-1 (installing IPLs Redump never verified), biosfix-2 (an xemu hard disk image as the dashboard) and biosfix-3 (font files reported, not installed). The entries below are what its merge into build 44 settled.

### biosfix-4 (the build 44 merge): Dolphin's and hakuX's moved folders in either link form
- Found at the merge: since sdcard-speed (sdcardspeed-3), Dolphin's `files/GC` and hakuX's `files/native` link to `/mnt/media_rw/<card>/emulator_config/...` when the card allows it, else to `/storage/<card>/...`. The BIOS installer resolves such a link with `nanobios::throughMoveLinks` before its safety check. `isCardMoveFolder` takes both forms, and `rawView` leaves a `/mnt/media_rw` path as it is, so both forms give the same raw card folder. The IPL, the DSP ROMs and hakuX's C: drive files go there. With the card out, either form gives "Dolphin has no folder set up yet". The installer works on the raw folder, so when `emuCardLinksForm` rewrites a link from one form to the other, the installer's targets and `installed.json` stay the same.
- Changed at the merge: no code. The comments in NanoBiosUtil.h and NanoBiosWorker.cpp now name both forms. New tests: `BiosUtil.ThroughMoveLinks` also checks the direct form of Dolphin's GC link, and `GcXboxE2e.DolphinsDirectGcLinkGetsItsFilesOnTheCard` and `GcXboxE2e.ADirectGcLinkWithTheCardOutInstallsNothing` run the worker with it.
- To change: `is_card_move_folder` and `through_move_links` in `rust/crates/nano-core/src/bios_util.rs`.

### biosfix-5 (the build 44 merge): Dolphin's Sys note and the card's settings sync
- NanoSdMove.cpp (sdmovegate and sdcard-speed on one side, biosfix on the other) and NanoEmuSync.cpp/.h (sdcard-speed, biosfix) merged with no conflict. biosfix's code is in the per-app settings sync: the stale `sysDirectoryVersion` is dropped before the files are compared, a never-synced pair is compared without local keys, and `keepLocalKeys` runs on a card copy going into the app. It works on the text after `emusync::repoint`. sdcard-speed's `cardVolume`, `storageForm` and `linkForm` are used only for links (`sdLinkTarget`, `emuCardLinks`), never for settings text, so the two changes do not meet.
- The 21 translation files conflicted only because both sides added strings at the end: sdmovegate's and sdcard-speed's on one side, biosfix's on the other. Both sets are kept, ours first. Every key of both sides is there once.
- To change: nothing to choose here.

### biosfix-checks: what was checked here
- The branch's host tests pass: `test_nano_units.test_bios_installer` (the worker e2e, catalogue and BiosUtil programs), `test_emusync`, `EmuSyncLocalKeys` and `test_gtest_stand_in_reports_failures`. So do the new tests above. With the gtest stand-in's new `SCOPED_TRACE`, NanoButtonMapReaders_test (sdcard-speed's) builds by hand with no stub and passes 46 of 46; since review44 round 1 (rr1-20) `test_nano_units.test_button_map_readers` runs it.
- At the merge: `git apply --cached` of the merged patch on BASE gives exactly the merged tree. NanoSdMove.cpp, NanoEmuSync.cpp, NanoBiosWorker.cpp, NanoBiosUtil.cpp, NanoBiosCatalog.cpp and NanoBiosInstall.cpp pass Nano's AOSP clang command (`-fsyntax-only`) with no error or warning. No Java file changed.
- Not run: an AOSP build and anything on a Cube (TODO.md).

### biosfix-6 (review44 round 1): Linux parity
- The Linux build has the BIOS manager in v1 (linux_handheld_plan.md, "BIOS manager (by SHA-1)"), built from the same Nano sources. To carry at the next sync of the Linux branch with nano-144, as shared catalogue and report code: the GameCube IPL recognised by its content (not only a Redump hash), MPAL IPLs filed under GC/USA and GC/JAP, unknown contents named in the report, and the font report (NanoBiosCatalog.cpp/.h, NanoBiosUtil.cpp/.h, NanoBiosWorker.cpp and their tests, unchanged).
- Android only, not carried: Dolphin's moved GC folder in either link form (biosfix-4: the links in `Android/data` that Move Emulator Files makes), Dolphin's Sys note in the card's settings sync (biosfix-5), and hakuX's dashboard (an Android emulator).
- To check at that sync: that the Linux emulators' BIOS folders the catalogue names still match (Dolphin's on Linux keeps its own GC folder).

## menusleep: the screen timeout on Nano's menu (owner decision 2026-12-01; TODO.md, "The menu's screen timeout (build 44)")

Test 43 found that the Cube's menu never slept: `dumpsys power` showed a screen off timeout of 9223372036854775807 ms with the setting at 240000. GammaOS's `isNanoDisplayForcedOn` in PowerManagerService pinned the panel on while the resident overlay was the home (`show_overlay=1`, `app_launched=0`), and Nano's own timer skips the overlay. The owner chose "Yes, fix it": the menu follows Settings > Display > Screen timeout. The pins existed because Android never saw the pad on the menu. The cause was InputDispatcher dropping the input while Nano reads it (`drop_input`), not a missing focused window. The dropped input is now reported as user activity, and the menu's pins are gone. tests/unit/test_screen_timeout.py checks all of it on the host.

### fix-sto-1: the menu dims and sleeps on the normal timeout
- Chosen: the overlay home and the cold-boot home drawn through SurfaceFlinger follow Screen timeout (Dual Screen's Control Center keeps its own timer for the bottom panel), with Android's dim (7 s, at most a fifth of the timeout). A press while the screen is dimmed brightens it, and the press also acts in the menu, as it does in Android. InputDispatcher reports a press it drops for Nano at most once a second per kind (button, touch, other), to every display group (`GammaosDroppedActivity.h`). A key's release, a stick resting off centre (under half its travel), a trigger under half, SLEEP and WAKEUP, and the keys that pass the drop (Back, Mode, F10, Home, Power, the volume keys, the slide key) are not reported, the last because they reach the policy anyway. A slide close and a short Power press still sleep at once. Neither ever depended on the pin.
- To change: put a `"sys.gammaos.nano.menu_active"` or a `show_overlay && !app_launched` pin back in `GammaosNanoScreenPin.reason`. To report fewer presses, raise `DroppedActivityThrottle::kIntervalNs` or `kStickDeflection` in GammaosDroppedActivity.h.
- Corrected in review44 round 1 (rr1-1): the cold-boot home drawn through SurfaceFlinger does not follow Android's timeout any more. It draws on a bare layer with drop_input 0, so the dispatcher drops and reports nothing and its d-pad (a hat on the Cube), stick and touch never reached PowerManagerService: the menu dimmed and slept in use. Every home now runs Nano's own timer (with the same dim) and pins the panel through `sys.gammaos.nano.own_timeout`; only the resident overlay follows Android's timeout as above. A stick or trigger now counts when it moves from where it rests (rr1-11).

### fix-sto-2 (owner question): docked, a monitor and Dual Screen use the handheld's timeout
- Chosen for now: one timeout for every screen. The dispatcher reports activity to every display group (`ADISPLAY_ID_NONE`), so the panel and the monitor sleep together. Only the panel dims first: the dim is its backlight (`idleDim` writes the backlight nodes and the lights HAL; on the overlay home PowerManagerService's brightness), which a DisplayPort monitor does not follow, so a monitor goes from its full picture straight to black at the timeout (review44 round 3, rr3-4; a known gap). A controller (gammapad DockWake, fix-review3-1) or Power wakes them, as before. Charging on a dock does not hold the screen on (`def_stay_on_while_plugged_in=false`).
- Question: should a docked Cube, used like a TV console, get a longer timeout or none? The alternative would be a pin while a monitor is the main screen. To keep a docked screen on, add a docked prop, for example `sys.gammaos.nano.docked`, to `GammaosNanoScreenPin.PINS`, set by Nano's dock detection (fix-nanousb-5).
- Linux: Linux docking is not specified yet. `enterDrmSleep` blanks a monitor through `drmFrameEnd`, and a monitor has no backlight to dim, so the dim stage there is the panel's only. This needs the same answer when Linux docking is built.

### fix-sto-3 (owner question): games, DS games, Nano's video and the setup wizard still never idle off
- Chosen: unchanged, these stay pinned: `app_launched`, `drastic_nano.session`, `media_playing` (video only, so music lets the screen sleep) and `setup_active`. Some games hold no FLAG_KEEP_SCREEN_ON of their own (the comment names AM2R), and a game is often watched with nobody touching it. The pin now looks again every 10 s instead of never, and when it ends (a game exits, a video stops) the timeout counts in full from that moment, its dim included, instead of sleeping at once on the last press before the game.
- Question: should a game nobody touches sleep after the timeout, as on a phone? Removing the `app_launched` pin needs no new code: a game's own input reaches Android, and the overlay over a game is covered by fix-sto-1. A DS game in drastic-nano reads the pads from evdev itself, so its pin would need drastic-nano to report activity first. Linux has the same rule (no idle sleep while `app_launched=1`), so the two builds agree.
- To change: remove `APP_LAUNCHED` (or `DRASTIC_SESSION`) from `GammaosNanoScreenPin.PINS`.

### fix-sto-4: what Nano busy holds
- Chosen: a file copy over MTP (`mtp_active`), a scrape or folder copy, a system update being checked, downloaded, prepared or copied, and a video in Nano's player keep the screen on (`sys.gammaos.nano.screen_hold` for the home, `sys.gammaos.nano.overlay.screen_hold` for the overlay; `NanoIdlePolicy.h` `holdScreen`). The timeout counts again from their end, consistent with fix-mtp-2. A launch in flight and a Power press being timed do not hold it, because the press that started them is activity already. They still pause Nano's own timer where Nano runs it. A hold cannot outlive its instance: each instance clears its own at start, when it parks behind an app and when the overlay hides, and init clears it when the service stops.
- To change: `holdScreen` and `pauseTimer` in NanoIdlePolicy.h.

### fix-sto-5: a DRM home, a grab-input home and Linux keep Nano's own timer, now with the dim (every home since review44 round 1, rr1-1)
- Chosen: where Android does not drive the panel or does not see the pad (a home that draws through DRM, such as the RG DS: `drm_active`; a home that grabs every input device: `grab_input`), PowerManagerService pins the panel and Nano runs the timeout itself, as before. That case replaces `menu_active` for the RG DS. Nano now dims first, using the same rule as Android (`dimLevel`: at least 10 lower, at most 26 of 255, never off), and any input brightens it before the sleep. The sleep is the power button's (`enterDrmSleep`). Nano's own timer no longer asks a home drawn through SurfaceFlinger to sleep (`dosleep`), because Android runs that one, so two timers no longer race there. Superseded in review44 round 1 (rr1-1, rr1-14): every home runs Nano's timer and asks a SurfaceFlinger home's sleep through `dosleep` again; the pin is `sys.gammaos.nano.own_timeout` (set by the home while in front, cleared parked, at start and by init), which replaces the `grab_input` pin, so two timers still do not race.
- To change: `ownsTimeout`, `dimLeadMs` and `dimLevel` in NanoIdlePolicy.h.

### fix-sto-6: Linux parity (to carry at the next sync of the Linux branch with nano-144)
- Chosen: the same behaviour on Linux. Linux is always the non-overlay DRM-direct Nano, so `ownsTimeout` is true and Nano's shared timer, now with the dim, stays the authority. Linux has no PowerManager and no dispatcher, and Nano already counts every evdev event as input there. To carry over:
  - copy NanoIdlePolicy.h, its test and the new `idleSleepTick`/`idleDim`/`idleUndim` unchanged;
  - bring the `mtp_active` hold that the Linux tree lacks (OA-57/Q7);
  - route `publishScreenHold` through a new `nanoplat::Power::setScreenHold(bool)` (firmware: the prop; Linux: nothing; host fake: recorded), so shared code sets no Android prop on Linux;
  - route `publishOwnTimeout` (rr1-1: `sys.gammaos.nano.own_timeout`, set from `idleSleepTick` on every home, Linux's included) through a `nanoplat::Power::setOwnTimeout(bool)` next to it (firmware: the prop; Linux: nothing; host fake: recorded; review44 round 2, rr2-10);
  - mark `sys.gammaos.nano.screen_hold` and `sys.gammaos.nano.own_timeout` in tools/nano-tree/control-keys.json if its check asks.
- Open on Linux, not changed here: the Screen Timeout row reads a fixed 60000 ms, because ShellGate refuses `settings` (FEATURE-GAPS S-19). Owner choice: a ConfigStore key (portable-settings phase 6), or hide the row until then.

### fix-sto-7 (review): a direction held to scroll holds the screen
- Found in review: on the overlay home Android hears of a held direction once. A held d-pad key brings no repeats there, because EventHub turns the kernel's autorepeat off and the dispatcher repeats only a key it queues, and a dropped key is never queued. A held hat or a stick held still sends no more events. Nano scrolls on with its own repeat, so holding Down through a long list for longer than the timeout minus the dim (12 s at 15 s) dimmed the screen mid-scroll and then slept it. A DRM home (each of Nano's repeats is input to its timer) was not affected. Corrected in review44 round 1 (rr1-1): the cold-boot SurfaceFlinger home was affected too, worse (its hat, stick and touch reached Android not at all); every home now runs Nano's timer, where each repeat is input.
- Chosen: Nano counts a held direction as a hold (`MenuState::navHeld` in NanoIdlePolicy.h `holdScreen`, set in `idleSleepTick` once `tickNavRepeat` steps it: `mNavHeldDir` set, at least one repeat (`mNavRepeatCount > 0`, since review44 round 1, rr1-12: a tap set the prop on and off for nothing), no launch release awaited, no `mNavRepeatHold`). It goes out through the same `screen_hold` prop as the busy states, so PowerManagerService keeps the screen bright while it is held and counts the full timeout from the hold's end, seen within its 10 s recheck (`GammaosNanoScreenPin.fell`). A press after the release reports at once, as before. Where Nano runs the timer, the hold pauses it and the timer counts from the release, the same as before. The dispatcher was left alone: tracking held keys there needs a timer on its looper, and Nano already knows which hold is a scroll. GammaosDroppedActivity.h no longer says repeats reach it.
- Linux (fix-sto-6): NanoIdlePolicy.h is copied unchanged, so set `st.navHeld` in Linux's `idleSleepTick` too. Linux's timer already counted each repeat, so nothing changes there.
- To change: drop `s.navHeld` from `holdScreen`. A direction stuck down (a broken d-pad, a stick resting past Nano's nav threshold) holds the screen as long as it scrolls, as it already did on a DRM home and on Linux.

### fix-sto-8 (the build 44 merge): the busy states that hold the screen, and a dock notice
- Checked at the merge with test44: the busy states that came after nano-144 6e8b2f3 still reach `screen_hold`. MTP: `idleSleepTick` reads `sys.gammaos.nano.mtp_active`, which `mtpActivityTick` sets from the host mtpproc finds (the process with the MTP endpoints open, mtpproc-1), so a copy holds the screen as fix-sto-4 says. A scrape: the scrape service runs in its own process (scrapewait-3) and the home that follows it sets `mScrapeRunning` (`scraperBgPoll`), which holds the screen at the menu; the service's `nano_scrape` wakelock keeps the system awake once the screen is off by Power or over an app. A card move: Move Emulator Files and the look after a game (sdmovegate) run through `fileCopyStart`, which sets `mScrapeRunning`, so a move holds the screen too, the quiet move after a game included. A launch queued behind a move (sdmovegate-2) waits on that move's hold; a launch waiting for the card to mount (sdmovegate-5) has no hold of its own (15 s at most).
- Fixed at the merge: a dock notice (docknotice2) takes a stick's return to centre, so a direction held as the notice came up stayed held. The menu behind scrolled on, and with fix-sto-7 the held direction would have kept the screen on until the next push. `dockNoticeTick` now ends a held direction when the notice comes up at the home (`navRelease`), as a Nano pop-up does (`promptOpen`).
- To change: the `navRelease(NavDir::None)` call in `dockNoticeTick` (NanoMenuMtp.cpp).

### menusleep-checks: what was checked here
- tests/unit/test_screen_timeout.py: GammaosNanoScreenPinCheck (the Java check), the GammaosDroppedActivity and NanoIdlePolicy gtests built with g++, and the wiring of PowerManagerService, InputDispatcher, PhoneWindowManager and Nano, the dock notice's `navRelease` included. tests/unit/test_plug_wake.py allows the screen timeout's two PowerManagerService hunks.
- At the merge: PowerManagerService.java, GammaosNanoScreenPin.java and PhoneWindowManager.java compile with javac against the built framework jars. NanoMenuInput.cpp, NanoMenuOverlay.cpp and NanoMenuMtp.cpp pass Nano's AOSP clang command (`-fsyntax-only`) with no error or warning, NanoMenu.cpp with only its 3 old warnings, and InputDispatcher.cpp passes libinputdispatcher's clang command.
- Not run: `inputflinger_tests`, `gammaos_nano_unit_tests` as AOSP modules, and anything on a Cube (TODO.md).

## merge: the build 44 merge (scrape-skip, edid1440, dualswitch on nano-144 6e8b2f3)

### merge-1: an EDID_1440=0 build has no marker either
- Owner (2026-12-01): EDID1440 is on by default in build 44, and the build is not named `_EDID1440` (edid1440-3).
- Chosen: build.sh no longer changes the name for EDID_1440 at all. A build with `EDID_1440=0` (build 43's 2560x1440 timing) also keeps the release's name. The build log line names the module either way ("DisplayPort driver in vendor_dlkm: 47ad1bd2 ...").
- To change: add a `VARIANT+="_TABLE1440"` block for `EDID_1440=0` in build.sh, after the REFRESH block.

## docs44: Dolphin's custom GPU drivers on the Cube (TODO.md, "Dolphin with MaliSX2 and PanVK (build 44)")

### docs44-1: Dolphin is not set to a custom driver
- Found: the README said Dolphin loads custom drivers only on Adreno GPUs. Dolphin 2609-197 has upstream a8fc326a6 (2026-10-28), which also allows them when `/dev/mali0` exists. So Dolphin can import MaliSX2 and PanVK from `/sdcard/GPU Drivers/` on the Cube. The stable 2609a and 2609b releases cannot.
- Chosen: the docs say so, and nothing in the build changes. Dolphin starts on the system Mali driver, as before. ARMSX2 keeps MaliSX2 pre-selected (45-armsx2-malisx2.sh). Neither driver has run in Dolphin on a Cube, so a default would be a guess.
- Other choice: pre-install MaliSX2 in Dolphin and select it, as for ARMSX2. That needs Dolphin's driver folder and setting written at first boot, and a device test first (TODO.md steps 2 and 3).
- To change: a mod like 45-armsx2-malisx2.sh for Dolphin, after the device test.
- Corrected in review44 round 1 (rr1-6): the shipped PanVK package is the unmodified 26.3.1 release build, which shows no picture on the Cube, imported in Dolphin or hakuX or as the Game Driver: the Android swapchain needs a gralloc mapper (the Cube has only a HIDL one, so every `VkNativeBufferANDROID` is refused) and a sync_file export JM kbase lacks (`vkAcquireImageANDROID` crashes); games play sound over a black screen. Only the patched thimsy3 build works (separate PanVK work). The README, added-apps.txt and the TODO step now say so, and the TODO's PanVK step expects the failure. "It runs on the RG Cube's own kernel driver" (from build 43) is gone. Shipping the patched build, or no PanVK, is decided with that work.
- Superseded at the PanVK merge (panvk8-1): build 44 ships Thimsy's build 8 (`Mesa-PanVK-26.3.1-thimsy8.zip`), which shows a picture on the Cube in hakuX and loads in Dolphin. The README, added-apps.txt and TODO step 3 now name it; the stock 26.3.1 is no longer shipped.
- Checked here: Dolphin's commit 41799046 (2609-197) is 69 commits after a8fc326a6 on GitHub. tests/unit/test_data_lint.py `test_dolphin_loads_custom_drivers_on_mali` fails when the Dolphin pin changes to a build not checked for it, or when a doc says Dolphin loads custom drivers on Adreno only.
- Superseded by the owner, 2026-12-06 (OWNER_DECISIONS_45.md, gpudef-dolphin-1 to 3): MaliSX2 is Dolphin's default driver with the Vulkan video backend, set by mods/45-dolphin-malisx2.sh, without the device test first.

### docs44-2: the merged docs were read again
- OWNER_DECISIONS_44.md: edid1440-3 no longer repeats merge-1, and imeloop-5 says usbhostloop fixed the UDC retries.
- TODO.md: the Dual Screen known gaps and dual_screen_43_plan.md's step 5 point at the build 44 keyboard and black-monitor fixes. The three build 44 USB, MTP and card-move sections moved from "Build 43 owner bug fixes" to a new "Build 44 owner bug fixes" section. Their text did not change.

## review44 round 1: fixes of build 44's first review (TODO.md, "Review round 1 fixes (build 44, 2026-12-02)" and the steps it names)

Twenty-one confirmed findings on test44 (HEAD 30d26e9). The patch was edited with a temporary git index, so it still applies to BASE 0bc531e2 byte for byte. Two findings needed the owner (rr1-15 and rr1-16); both were settled on 2026-12-02. Nothing here ran on a Cube.

### rr1-1: every home runs Nano's own timer again (high)
- Found: build 44 left a SurfaceFlinger home that grabs nothing to PowerManagerService, but the RG Cube's cold-boot home (`nanoForceSfPath`, every boot until the first launch) draws on a bare SurfaceFlinger layer with drop_input 0. With no window, its d-pad (a hat: Vendor_484b_Product_1101.kl), stick and touch motion reached neither the dispatcher's dropped-input report nor PhoneWindowManager's key poke. Only face, shoulder and Start/Select key-downs counted, so the menu dimmed and slept in use.
- Chosen: the reviewer's third option, build 43's arrangement with a clearer pin. `nanoidle::ownsTimeout(overlayMode)` is true for every home, which reads every input device itself. The home publishes `sys.gammaos.nano.own_timeout` (`publishOwnTimeout`, `nanoidle::pinsForOwnTimer`: not while an app is on the panel in Dual Screen, where Android's timeout counts that app's input), and `GammaosNanoScreenPin` pins the panel for it. The home clears it at start and when it parks behind an app, and init clears it when the service stops (gammaos-nano.rc). A SurfaceFlinger home asks for the sleep through `dosleep` again. The resident overlay still follows Android's timeout (fix-sto-1).
- Not chosen: drop_input=1 on the cold-boot home (Android's own dialogs over the home would get no input, and the first launch's hand-off waits on a FOCUS entry), or Nano calling PowerManager's userActivity (no native binder call for it in the tree; a raw transaction would be fragile).
- To change: `ownsTimeout` and `pinsForOwnTimer` in NanoIdlePolicy.h; `OWN_TIMEOUT` in GammaosNanoScreenPin.PINS.
- Linux (added in review44 round 2, rr2-10): `idleSleepTick` calls `publishOwnTimeout` on every home, and Linux's home owns its timeout too, so the shared code would set an Android property there. fix-sto-6's carry-over routes it through a nanoplat seam next to the screen hold.

### rr1-2: a launch waits for the screens after a dock notice
- Found: LogicalDisplayMapper applies `panel_notice` at its next 1 s mode watch, while Nano and SurfaceFlinger acted on it at once. A game started right after a close (or a launch that gave the panel back) could open on the 720x720 panel and then be resized onto the monitor, and SurfaceFlinger composed the monitor for the wrong arrangement in between.
- Chosen: LogicalDisplayMapper publishes what it applied, `sys.gammaos.display.arranged` (`GammaosScreenArrangement.ARRANGED_PROP`, `arrangedName`: docked, dual or mirror while a monitor is in, empty with none), after every layout update and each mode watch that saw a change. SurfaceFlinger's `gammaMirrorArranged` reads it, the asks only until it has published one. Nano holds a launch while the ask and the arrangement disagree (`dockArrangeWaiting`, `nanodisplay::arrangedAsAsked`: isLaunchReady's condition 8, the overlay's `overlayLaunchWaits` for any launch, the drastic-nano path), 3 s at most each time (`kArrangeWaitMs`), with "Please wait..." and the launch queued. A launch the overlay queued now also gives the panel back (`dockNoticeHome`). Mode switches are waited for the same way.
- Not done: poking the mode watch at once (it still polls each second).
- To change: `kArrangeWaitMs` and `arrangedAsAsked` in NanoDisplayTarget.h/.cpp; `dockArrangeWaiting` in NanoMenuMtp.cpp.

### rr1-3: the press that wakes the Cube never closes a dock notice
- Chosen: the notice takes the keys and the touch from the moment it is up at the home, drawn yet or not (`dockNoticeShowing`). A press closes it only once `dockNoticeArmed`: its first frame drawn with the screen on, at least `kDockNoticeArmMs` (0.6 s) before. With the screen off (`sys.screen.state` off or Nano's `screenoff`) it is unseen again (`mDockNoticeShownMs` back to 0, in `dockNoticeTick` and at a press), and `renderDockNotice` stamps the first frame after the wake.
- To change: `dockNoticeArmed` in NanoMenuMtp.cpp.

### rr1-4: MediaProvider does not cache a card's emulator_config
- Chosen: in FuseDaemon.cpp (a new section of the patch), `fuse::ShouldNotCache` is true first of all for a path on a non-primary volume whose first component is `emulator_config`, case-insensitive (`IsThimsyCardEmulatorPath`): entry timeout 0 and direct I/O (no page cache) there. Changed in review44 round 2 (rr2-5): opens there are cached with their old pages dropped at each open; direct I/O only for `dolphin/` and `hakux/`. Its attributes time out at once too (`AttrTimeout`: `make_node_entry`, `pf_getattr`, `pf_setattr`). Other paths keep AOSP's caching.
- Known: the writeback cache keeps the kernel's own i_size for an inode it already has; with the attribute timeout at 0 `stat` gets the card's size and direct reads are not cut at the old one, and a replaced file gets a new inode (rr1-8). With FUSE passthrough on, reads already went to the card.
- Not done: scanning `dolphin/ScreenShots` after a game.
- To change: `IsThimsyCardEmulatorPath` in FuseDaemon.cpp.

### rr1-5: the card wait needs the card's own mount
- Chosen: `emuCardWaiting` counts the card as mounted only when `/mnt/media_rw/<card>` is on a device of its own (`sdRawMounted`: its st_dev differs from `/mnt/media_rw`'s), for both branches. vold prepares that directory, and `/storage/<card>`, before its check, so a root Nano saw them during fsck and the launch went ahead with the direct links dangling. sdcardspeed-5 corrected.
- To change: `sdRawMounted` in NanoSdMove.cpp.

### rr1-6: the docs no longer send owners to the shipped PanVK in Dolphin
- See docs44-1. README, mods/added-apps.txt and TODO step 3 of "Dolphin with MaliSX2 and PanVK (build 44)" say the shipped 26.3.1 shows no picture on the Cube and mark PanVK experimental. Superseded by panvk8-1: they now name thimsy8, still experimental.

### rr1-7: a tap on a standard IME's keys keeps the IME owner
- Chosen: `WindowManagerService.gammaosImeTouch(displayId, x, y)` (DisplayContent's listener passes the ACTION_DOWN's position) ignores a touch inside the touchable region of that display's visible IME window (`mInputMethodWindow.getTouchableRegion`). With Main Screen = Built-in Screen a monitor app's keyboard is on display 0 (FALLBACK_DISPLAY), and each key tapped moved the owner to the game there. Nano's own keyboard was not affected (drop_input).
- To change: the hit test in `gammaosImeTouch`.

### rr1-8: a card file replaced past FUSE gets a new node
- Chosen: the reviewer's "better" fix. In `make_node_entry`, on a non-primary volume, a regular file whose node's lower inode (`node::GetBackingIno`, a new getter in node-inl.h) differs from the one just looked up is marked deleted and a new node is made. Whoever has the old file open keeps it; the next lookup gets a new kernel inode, so the old size and pages are not handed back. This covers MTP's direct writes and the emulators'. MediaProvider's MTP-only dentry invalidation stays. README's MTP paragraph says so; commit 4ca697c's message stays as it was (history is not rewritten).
- Known: on FAT, a lower inode number can change when the lower inode is evicted and read again; the node is then replaced for nothing, at the cost of a lookup.
- To change: the block after `LookupChildByName` in `make_node_entry`.

### rr1-9: a failed folder delete answers the host first
- Chosen: `MtpDatabase.endDeleteObject` runs the scan of what is left on one background thread that ends when idle (`mThimsyScanExecutor`), in order, instead of on the MtpServer thread before PARTIAL_DELETION.
- To change: `endDeleteObject` in MtpDatabase.java.

### rr1-10: only a microSD card is waited for
- Chosen: `expected` needs a vold `public:<major>,<minor>` volume whose disk sits under an MMC host (`sdSlotVolumeThere`, the sysfs check `sdIsSlot` uses). A USB drive with the card out no longer holds every launch 15 s.
- To change: `sdSlotVolumeThere` in NanoSdMove.cpp.

### rr1-11: a stick or trigger counts when it moves, not where it rests
- Chosen: `gammaos::StickBaseline` (GammaosDroppedActivity.h) keeps each pad's rest, per device id: the sticks and the named triggers at 0, Z and RZ where they were first seen, then wherever they last counted. The dispatcher classifies a joystick's axes as moved from there, so a pad with analog triggers on Z/RZ resting at -1.0 (no vendor layout, Generic.kl) no longer reports every event, and drift past the flat does not either. RX/RY are read too. A trigger released, or a stick back at the centre, counts as a move, which only matters within the once-a-second throttle. New gtests: `ATriggerOnZRestingAtMinusOneIsNoPush`, `ARightStickOnRxRyCounts`, `TheBaselineIsPerPad`.
- To change: `StickBaseline::moved` (and `kStickDeflection`).

### rr1-12: navHeld only once the repeat has started
- Chosen: `st.navHeld` needs `mNavRepeatCount > 0`, so a tap no longer sets `screen_hold` on and off. fix-sto-7 updated.

### rr1-13: a scrape and the screen timeout
- Chosen: README and NanoScrapePlan.h's comment say the screen timeout does not turn the screen off during a scrape (Nano holds it), and that the scrape goes on when Power or the lid turns it off.

### rr1-14: grab_input no longer pins the overlay
- Chosen: the `persist.gammaos.nano.grab_input` pin is gone; the home's runtime `own_timeout` (rr1-1) replaces it, so with grab_input set the overlay as home follows Android's timeout. GammaosNanoScreenPin's javadoc is current.

### rr1-15: should a dock notice hold the screen on? (owner: "No, normal timeout")
- Owner decision (2026-12-02): "No, normal timeout". The dock notice does not hold the screen: the screen timeout and Power turn the screen off with a notice up (in Docked mode the panel lit for it too); the notice is there after the wake, and the wake press cannot close it (rr1-3). Unchanged code; docknotice2-1, README and TODO step 1 of "Dock notice on the Cube's screen (build 44)" say so, and the step names the timeout to use (4 minutes).
- Not taken: holding the screen while a notice shows at the home (`dockNoticeShowing()` in `MenuState` and `holdScreen`), so a Cube left docked with a notice up still sleeps.
- To change: a `dockNotice` field in NanoIdlePolicy.h's MenuState, in `holdScreen`.

### rr1-16: who gets sdcard_rw from ProcessList (owner: "Only installed shipped apps")
- Before: any package installed under a name on `PACK_IN_EMULATORS`, DraStic (not shipped) included.
- Owner decision (2026-12-02): "Only installed shipped apps". Chosen: `ProcessList.startProcessLocked` asks `NanoPermGrantBridge.getsCardGroups`, which gives sdcard_rw and external_storage only to a package that is (1) on `NanoCardGroups.CARD_EMULATORS`, the emulators Thimsy ships (RetroArch, PPSSPP, Flycast, M64Plus FZ, Dolphin, ARMSX2, Azahar, WatermelonDS, hakuX, Vita3K, ScummVM; DraStic is gone from it), (2) installed by setup from an APK in the system image (`/system/etc/gammaos/apps.list`, a source under `/system/` ending in `.apk`), and (3) signed with that APK's certificate, or one rotated from it (`SigningDetails.hasAncestorOrSelf` of the installed package against the shipped APK's signers, read with `ApkSignatureVerifier.unsafeGetCertsWithoutVerification` once per boot). An app under one of these names with another key, or one the image does not ship, gets neither group. Corrected in review44 round 2 (rr2-2): such an app goes through FUSE only where Nano made no link to the card's own mount for it. Nano linked a Dolphin's or hakuX's folders there whatever its signer, so one signed with another key got EACCES; now Nano links per package (`sys.gammaos.card_groups.<package>`). A decision is kept per installed version (its APK path and version code), so an update the user installs is checked again; unreadable signers give no groups and are read again at the next start. system_server logs each new decision: `adb logcat -d -s NanoPermGrantBridge | grep "card groups"`.
- Unchanged: `PACK_IN_EMULATORS` (All files access and the storage denylist's exemption) still names DraStic, so a DraStic the user installs keeps All files access through FUSE. The other holders of sdcard_rw (sdcardspeed-2) are unchanged. Emulators the user adds themselves (user_emulators_plan.md) get no card groups.
- Tests: tests/unit/test_card_groups.py runs NanoCardGroupsCheck (host javac), checks that every card emulator is one the build ships (the patched apps.list and added-apps.txt) and on `PACK_IN_EMULATORS` (only DraStic is on that list alone), and reads the ProcessList and bridge wiring. ProcessList, NanoPermGrantBridge and NanoCardGroups compile with javac against the built jars (core-oj patched into java.base). Not run: an AOSP build, and the Cube (TODO.md, "Emulators on the card's own mount" steps 2 and 12).
- To change: `NanoCardGroups.CARD_EMULATORS` (which emulators) and `getsCardGroups` in NanoPermGrantBridge.java (the signer match); the block in ProcessList.java calls it.

### rr1-17: what the -1000 pin does
- mtpfreeze-5, mtpproc-5, NanoMenuMtp.cpp's two comments and TODO's MTP host step 1 corrected: ActivityManager rewrites the value only when its computed adj changes, the -1000 normally stays, and it guards against the kernel's OOM killer only (lmkd uses the registered adj, 100 while bound).

### rr1-18: the build 43 dock notice pointers
- fix-docknotice-4 and fix-review2-4 in OWNER_DECISIONS_43.md say docknotice2 supersedes them, with the new names. TODO.md's "Dock notice on the Cube's screen (build 44)" moved under "Build 44 owner bug fixes", and the build 43 docknotice item says which of its steps it overrides (1 and 8).

### rr1-19: biosfix's Linux note
- biosfix-6 added.

### rr1-20: the direct-form link readers are tested by the repo
- `test_nano_units.test_button_map_readers` builds NanoButtonMapReaders_test with g++ (its catalogue and fixture trees, one binary, taken from the patch with git apply; the ES-DE tables from the AOSP tree) and runs all of it, `MoveLinksLeadOnlyToTheCardsEmulatorFolders` included, with a bare `/mnt/media_rw/<id>` and a `../` escape added. NanoRaConfig_test's `isCardEmulatorFolder` cases gained the `/mnt/media_rw/<id>/emulator_config/...` form (AOSP module only).

### rr1-21: sdcardspeed-3's exception
- sdcardspeed-3 and sdcard_speed_findings.md now say the start-of-launch sync is skipped while a move holds the lock (sdmovegate-1). Code unchanged.

### rr1-checks: what was checked here
- `git apply --cached` of the edited patch on BASE gives exactly the edited tree (942 sections, FuseDaemon.cpp and node-inl.h new).
- javac against the built jars: GammaosScreenArrangement, LogicalDisplayMapper, GammaosNanoScreenPin, DisplayContent and WindowManagerService (with GammaosImeOwner and InputMethodManagerInternal from the edited tree, the built jars being older), and MtpDatabase with MtpStorageManager and MtpStorage (framework-media stubs, an UnsupportedAppUsage stand-in). GammaosScreenArrangementCheck and GammaosNanoScreenPinCheck pass.
- clang `-fsyntax-only` with the AOSP commands: NanoMenu.cpp (its 3 old warnings), NanoMenuInput, NanoMenuMtp, NanoMenuOverlay, NanoMenuSystem, NanoSdMove and NanoDisplayTarget with none; SurfaceFlinger.cpp (its old warnings only), InputDispatcher.cpp with none; FuseDaemon.cpp with libfuse_jni's command, one warning in BASE code.
- Host: the GammaosDroppedActivity, NanoIdlePolicy, NanoDisplayTarget and NanoButtonMapReaders gtests; the targeted tests and the quick suite (THIMSY_TEST_MODE=quick, 806 tests, 63 skipped).
- Not run: an AOSP build, the AOSP test modules, and anything on a Cube.

## arcade44: per-game arcade and MAME controls merged into build 44 (arcade_controls_plan.md; TODO.md, "Arcade and MAME layouts")

The branch's decisions are the plan's §13 D1-D10 (approved 2026-12-01, every one as recommended) and §15 (names: option A, the overlay's names only, with `tools/arcade-inputs/thimsy_names.tsv`; the MAME names wrapper core in `tools/arcade-core-wrap` is a host tool and is not shipped). The entries below are what its merge into build 44 settled.

### arcade44-1 (the build 44 merge): the arcade remap writer and the MAME.opt migration with RetroArch on the card
- Checked at the merge: RetroArch is never moved through a link. Move Emulator Files moves its files to `/storage/<card>/emulator_config/retroarch` and rewrites its configs there; sdcard-speed's direct links (sdcardspeed-3) are only Dolphin's folders and hakuX's `native`, and RetroArch keeps `/storage/<card>/...` in its settings. The remap writer (`nanoarcade::beforeLaunch` through `nanohotkeys::arcadeRemap`) and the D1 migration (`nanora::migrateMameProfiles`, `mameOptFor`) turn every `/storage/<card>` path into the card's own mount with `nanora::raRawPath`, as Nano's other RetroArch config writers already did, so they write `/mnt/media_rw/<card>/...` directly. A path a player gives RetroArch on `/mnt/media_rw` itself (the shipped emulators now hold sdcard_rw and external_storage) is left as it is. Folders are made with the parent's owner and mode (`raMakeDirLike`), which on the card's FAT or exFAT mount are the mount's own (group sdcard_rw, sdcardspeed-1), so nothing is chowned there. RetroArch reads the files through FUSE, which keeps no entries or attributes under a card's `emulator_config`, drops a file's cached pages at each open (`keep_cache` 0; direct I/O only under `dolphin/` and `hakux/`, rr2-5) and gives a replaced card file a new node (rr1-4, rr1-8). So a remap Nano wrote is read afresh at RetroArch's next open of it.
- Checked at the merge: MAME's own cfg files (`mameCfgLayer`) are read through `readAppFile` from RetroArch's save folder by the same raw path. The readers' move-link check (`cardEmulatorFolder`), which arcade44 also uses, takes both link forms since sdcard-speed.
- Known (not changed): a RetroArch folder the player picked elsewhere on the card, outside `emulator_config`, keeps AOSP's FUSE caching, so a remap Nano replaced a few seconds after RetroArch last looked for it may be seen late. Nano's other RetroArch config writers have the same exposure. When the card is not mounted yet the writer finds no folder and writes nothing; the next launch writes it.
- To change: `arcadeRemap` in NanoHotkeys.cpp, `raRawPath` in NanoRaConfig.cpp.

### arcade44-2 (the build 44 merge): the remap at launch, the card waits and the screen timeout
- Checked at the merge: the overlay's launch writes the remap after its move, card and arrangement waits (`emuSdAdopting`, `emuMoveRunning`, `emuCardWaiting`, `dockArrangeWaiting`), so it never writes into a RetroArch folder a move is copying. It takes the RetroArch config lock without waiting (a busy lock leaves the file to the next launch), so a launch is never held up. Game Options > Arcade Layout writes at once on a press, which is user activity for the screen timeout (menusleep); the writer is quick on the card's own mount. NanoIdlePolicy needs no new state: the writer runs inside the launch's own press handling, before the game starts, and the timer already waits for a launch (`launchInFlight`).
- To change: the `arcadelayout` action in NanoMenuPS3Menu.cpp, the `arcadeRemap` calls in NanoMenuOverlay.cpp and NanoMenuInput.cpp.

### arcade44-checks: what was checked at the merge
- The patch: 3-way merge (ancestor nano-144 6e8b2f3, ours test44 8b74db8, theirs arcade44 70a405f) with no conflict. 27 AOSP files changed on both sides (NanoButtonMapReaders.cpp and its test, NanoHotkeys.cpp/.h, NanoMenuInput.cpp, NanoMenuOverlay.cpp and the 21 i18n files) and their sections were regenerated from BASE; the i18n files parse as JSON with no repeated key. `git apply --cached` of the merged patch on BASE 0bc531e2 gives exactly the merged tree.
- Repo: README.md, TODO.md, scripts/build.sh and tests/unit/test_nano_units.py merged by git; tests/unit/test_text_fit.py kept both sides (review44's `shipped_translations` and arcade44's `ArcadeSettings`). The readers' host test (`test_button_map_readers`, review44 round 1) now builds NanoButtonMapArcade.cpp too and checks three of the arcade cases.
- clang `-fsyntax-only` with Nano's AOSP command: NanoButtonMapReaders, NanoHotkeys, NanoMenuInput, NanoMenuOverlay, NanoMenuPS3Menu, NanoArcadeRemap, NanoButtonMapArcade, NanoOwnedFiles, NanoRaConfig, NanoMenuSettingsTree, NanoMenuXmb, NanoButtonMap, NanoButtonMapArt and NanoMenuButtonMap with no error or warning; NanoMenu.cpp with its 3 old warnings.
- Host: the button map goldens (172 frames) with `nano-buttonmap` built from the merged tree with Soong's own compile and link lines (not a Soong build); the arcade tests (test_arcade_inputs, test_arcade_panels, test_arcade_core_wrap, test_check_arcade_tables, test_check_buttonmap_assets, test_mame_opt, test_text_fit, test_nano_units) and the quick suite (THIMSY_TEST_MODE=quick).
- Not run: an AOSP build, the AOSP test modules, and anything on a Cube.

## panvk8: PanVK is Thimsy's RG Cube build 8 (TODO.md, "PanVK: Thimsy's RG Cube build 8 (build 44, branch `panvk-g57`)")

The stock panvk-kbase-android 26.3.1 that builds 43 and 44 shipped shows no picture on the Cube (rr1-6). The PanVK work (branch `panvk-g57`, PANVK.md) made a build that does.

### panvk8-1: build 44 ships thimsy8, from a release of the owner's fork
- Chosen: `mods/added-apps.txt` downloads `Mesa-PanVK-26.3.1-thimsy8.zip` (sha256 `f1a80789b87baf9a5d7cab81eaba5361321d45cc04b0274f25cd6e00e6704aec`), the only asset of release `panvk-kbase-v26.3.1-thimsy8` of `KristopherTadlock/panvk-kbase-android`, to `/sdcard/GPU Drivers/`. `mods/48-panvk.sh` takes `libvulkan_panfrost.so` (sha256 `2139e04f1a0a05403de2aa8b8d98571b1ed9a31f0fff1ba42b8931a91589690f`) out of the same zip for the Game Driver package, versionCode 2632, versionName `26.3.1-thimsy8`. tools/panvk-driver's license README names the fork. test_48_panvk expects the thimsy8 library in the APK.
- Merged into test44 from `panvk-g57` (dc74b7b, 58acef8 and PANVK.md's history): PANVK.md, mods/added-apps.txt, mods/48-panvk.sh, tools/panvk-driver, tests/e2e/test_cache_mods.py, README and TODO. The README's PanVK paragraph, Dolphin's paragraph and TODO's Dolphin step 3 now point at thimsy8 and no longer at the stock 26.3.1 (rr1-6 superseded); docs44-1's correction says so.
- Known: the release may not be published yet. Nothing at the merge downloaded or uploaded it; the build checks the URL and both sha256 sums and stops if either fails (TODO step 1). PanVK stays experimental: the Game Driver slot and longer play are not checked yet (PANVK.md, Status).
- To change: the `file  Mesa-PanVK-...` line in mods/added-apps.txt and `ZIP_URL`, `ZIP_SHA256`, `SHA256` and `DRIVER` in mods/48-panvk.sh (and the versionName in tools/panvk-driver/AndroidManifest.xml).

## review44 round 2: fixes of build 44's second review (TODO.md, the steps each names)

Eleven confirmed findings on test44 (HEAD c3c7fd5). The patch was edited with a temporary git index, so it still applies to BASE 0bc531e2 byte for byte. Two need the owner and are marked (decide): rr2-4 (the names of the MAME 2003-Plus sets whose button order cannot be proven) and rr2-8 (a reset of every Thimsy remap). Nothing here ran on a Cube.

### rr2-1: Thimsy's arcade remap stays Thimsy's after RetroArch saves it again (high)
- Found: RetroArch 1.22.2 saves the remap file in use whenever a game closes (`runloop.c` calls `input_remapping_deinit(remap_save_on_exit)`; `remap_save_on_exit` is on by default and in the shipped retroarch.cfg). `input_remapping_save_file` writes the file afresh: Thimsy's comment goes, and every port's device, analog-to-d-pad mode and remap port and the turbo settings come in. Nano judged ownership by the SHA-256 of the whole file, so after one session the file was the player's for good: never changed, never deleted, the badge "From your remap file".
- Chosen: ownership by meaning (the reviewer's first option). The sidecar's record keeps each key's value (`FileRecord.values`, `"values"` in the JSON). `nanoarcade::ownsRemap` takes a file as Thimsy's when its hash matches, or when it sets exactly the recorded values and every other key in it is one RetroArch's save adds on its own with the value in force (`setsOnly`, `raSaveValue`: `input_libretro_device_pN` 1, `input_playerN_analog_dpad_mode` 0, `input_remap_port_pN` N-1, the seven `input_turbo_*` defaults, each unless retroarch.cfg or the core, folder or game override sets it, which `beforeLaunch` layers as RetroArch does). Every change and deletion passes it (`beforeLaunch`'s checks under the file's lock, `removeOwned`), and so does the badge (`ReaderEnv.ownedRemap` now gets the reader's layered settings). A file that already sets what is wanted is kept, not written again at each launch (`Existing.gameAsWanted`).
- Not chosen: re-recording the hash after each RetroArch exit (nothing in Nano sees RetroArch close at the right moment, and a missed exit would hand the file over); turning `remap_save_on_exit` off (it changes how the player's own remaps are saved).
- Known: a Save Game Remap that changes nothing is still Thimsy's (it sets nothing else). A setting in force that changes after the save (the player sets the d-pad mode in retroarch.cfg later) makes the saved copy differ, so Nano stands down for that game. A later RetroArch that adds keys to its save makes such files the player's until `raSaveValue` knows them: Nano never overwrites them. A record from before values were kept (none shipped) matches by hash only.
- Tests: NanoArcadeRemap_test `RetroArchSaveValues`, `StillThimsysAfterRetroArchSavesItAgain` (a RetroArch-style re-save fed to `beforeLaunch`: kept, removed for Classic, replaced for Fight pad, taken by a reset), `RetroArchSaveWithTheSettingsInForce` (retroarch.cfg's d-pad mode and a core override's turbo period; a change the player saved makes it theirs). TODO's test 44 "Owned remaps" steps check it on the Cube.
- To change: `raSaveValue`, `setsOnly` and `ownsRemap` in NanoArcadeRemap.cpp.

### rr2-2: Nano links a package's folders to the card's own mount only when it has the card groups (high)
- Found: since rr1-16 a Dolphin or hakuX signed with another key (a hakuX kept from an earlier build: README, "This build is signed with a new key") gets neither card group, but `sdDirectOk` looked only at the card, so Nano still linked its folders to `/mnt/media_rw/<card>` (`root:external_storage` 0750): EACCES, and no fallback to FUSE. README, rr1-16 and TODO step 12 said such an app goes through FUSE.
- Chosen: system_server publishes each card emulator's decision as `sys.gammaos.card_groups.<package>` = 1 or 0 (`NanoPermGrantBridge.getsCardGroups` whenever it decides, and `publishCardGroups` in the sweep after boot and on every install or update, before the app first starts). Nano's links follow it per package (`emusync::linkFormFor`, `sdLinkTarget(path, package)`): the card's own mount only when the card allows it and the package has the groups; `/storage/<card>` otherwise. `emuCardLinksForm`, run before every emulator start, rewrites existing links when it changes. Before the decision is published (early after boot) a link keeps its form and a new one names `/storage`. An overlay launch of a frontend waits for the card as an emulator's does (rr2-6).
- Corrected: README's card paragraph, rr1-16, sdcardspeed-2 and -3, and TODO step 12 of "Emulators on the card's own mount" (which now checks the property and the link).
- Tests: NanoEmuSync_test `LinkFormPerPackage`; tests/unit/test_card_groups.py checks that the bridge and Nano name the same property.
- To change: `linkFormFor` in NanoEmuSync.cpp, `sdLinkTarget` in NanoSdMove.cpp, `CARD_GROUPS_PROP` and `publishCardGroups` in NanoPermGrantBridge.java.

### rr2-3: NOTICE names the modified PanVK (medium)
- Chosen: NOTICE's PanVK paragraph follows tools/panvk-driver/licenses/README.txt: Mesa 26.3.0-devel (795ca7ff3e) as packaged by panvk-kbase-android 26.3.1, with Thimsy's RG Cube patch (thimsy8, a modified Mesa) and its source (the fork's `panvk-kbase-v26.3.1-thimsy8`), installed as PanVKDriver and `/system/etc/Mesa-PanVK-26.3.1-thimsy8.zip`. "Unchanged" is gone. tests/unit/test_data_lint.py `test_notice_names_the_shipped_panvk` checks the zip name and source against added-apps.txt.

### rr2-4 (decide): MAME 2003-Plus's Mortal Kombat, and MAME 0.289's names in MAME 2003-Plus's numbering (medium)
- Found: MAME 2003-Plus numbers Mortal Kombat's buttons Low Punch, Low Kick, High Punch, High Kick, Block, Block 2 (`midtunit.c`, `midwunit.c`); MAME 0.289 renumbered them (High Punch, Block, High Kick, Low Punch, Low Kick, Block 2). The table copied MAME 0.289's names by number, and the remap writer applied MAME's profile (`kMk`, MAME's numbering) to MAME 2003-Plus's ids, so Y sent Low Punch and A Block.
- Chosen: no remap for Mortal Kombat under MAME 2003-Plus (`wantedRemap` returns nothing for MAME's `mk` profile there, not even the 6-Button device): its device 1 (B A Y X L R) already puts Low Punch on B, Low Kick on A, High Punch on Y, High Kick on X, Block on L1, as MAME's profile does. merge.py puts MAME 0.289's names on MAME 2003-Plus's button numbers wherever the order is proven by position (`thimsy_order`, as for Thimsy's own names and the FinalBurn Neo marks; `portnames_in_order`). `mk2` and `mk3` have a port without a joystick, coin or start, tied by review (`M2003_REVIEWED_UNITS`). The regenerated mame2003_plus.tsv changes seven rows: `mk`, `mk2`, `mk3` (Low Punch, Low Kick, High Punch, High Kick, Block, Block 2 or Run), `blitz`, `blitz2k`, `blitz99` (Turbo, A, B), `shangkid` (Kick, Punch), `tail2nos` (Accelerate, Brake), `wrally` (Gear Shift on button 1). Their clones follow.
- Owner question: 437 sets with MAME 0.289 names have an order the position check cannot prove (no joystick, coin and start to tie MAME 2003-Plus's ports by: trackball, dial and analog games, button-only ports, a button read from two places). They still take MAME 0.289's names by number, as before this check. (A) keep them by number (no change; most are one- or two-button games where the numbering is the same), or (B) make them generic, as the "nothing is guessed" rule of §15.6 would (those 437 sets lose their names, among them `ace`, `aladmdb`, `badlands`, `biofreak`, `blockout`, `carnevil`; tried with merge.py on 2026-12-02). Recommended: A, with reviewed ties (`M2003_REVIEWED_UNITS`) for any set a player reports.
- Tests: NanoArcadeRemap_test `MortalKombatUnderMame2003PlusIsLeftAsItIs` (`mk2` maps to B, Y, L1 for Low Punch, High Punch, Block; nothing written); the fixture's `mk2` row has the new names; test_arcade_inputs `test_mame2003_names_in_its_own_numbering` (the reviewed tie and the shipped rows) and `test_only_allowed_files_from_allowed_sources` (MAME 2003-Plus's names are MAME 0.289's, renumbered only as a permutation).
- To change: the `mame2003_plus` branch of `wantedRemap`; `portnames_in_order` and `M2003_REVIEWED_UNITS` in tools/arcade-inputs/merge.py.

### rr2-5: a card's emulator_config is cached within an open again (low)
- Found: rr1-4 gave every open under a card's `emulator_config` direct I/O (with FUSE passthrough off, which it is on the Cube as far as the tree shows), so Vita3K's installed games and Azahar's, PPSSPP's and RetroArch's files read through `/storage` lost the page cache and read-ahead. The cost is a FUSE round trip per read (the daemon's reads still hit the lower mount's cache). And it is not only Dolphin and hakuX that write past FUSE: Nano writes RetroArch's remaps, configs and MAME `.opt` files on the card's own mount (arcade44-1), and its moves and syncs write the other folders.
- Chosen: the reviewer's fix. Entry and attribute timeouts stay 0 for the whole folder. An open there is cached with `keep_cache` 0, so the kernel drops the file's old pages at every open and still caches and reads ahead within it (`create_handle_for_node`). Direct I/O only under `emulator_config/dolphin/` and `emulator_config/hakux/` (`ThimsyCardNeedsDirectIo`: written past FUSE while a FUSE reader may hold the file open), or when the volume is uncached.
- Not measured: Vita3K's and Azahar's load times with each variant on the Cube (TODO, "Emulators on the card's own mount" step 13). If the cached variant shows stale data anywhere, or no gain, rr1-4's direct I/O is one line back.
- To change: `ThimsyCardNeedsDirectIo` and the Thimsy lines in `create_handle_for_node` (FuseDaemon.cpp).

### rr2-6: a frontend opened from the overlay waits for a move as a game does (low)
- Found: during the quiet move after a game, an overlay launch of a frontend (a mainline ES-DE the player installed, pointed at Nano's folder) started at once and could start Dolphin or hakuX while their folder was half moved or their link swapped. Thimsy ships no ES-DE on Nano builds (mods/37-esde.sh refuses the 1.4.4 base), so only a player's own.
- Chosen: `nanomovegate::frontendPkgs` (`org.es_de.frontend`, and Daijisho `com.magneticchen.daijishou`, GammaOS's frontend before Thimsy) wait as a game does in `launchWaits`, and for the card to mount in `overlayLaunchWaits`. NanoMoveGate_test `FrontendsWaitLikeAGame`.
- To change: `frontendPkgs` in NanoMoveGate.h.

### rr2-7: an ownership sidecar that cannot be read is never replaced (low)
- Found: `load` read a sidecar over 1 MB (or one that did not parse) as empty, and the next record wrote a sidecar with that record only: the D1 migration's record went (so MAME's profiles were turned on again) with every remap record. A record with its values is 250 to 400 bytes, so 1 MB came before the 4096-record cap.
- Chosen: every writer (`recordFile`, `forgetFile`, `recordMigration`) refuses a sidecar that is there but cannot be read (a link, not a file, over `kMaxSidecar`, not a JSON object), and no write makes it larger than `kMaxSidecar`, so the cap holds whatever the records' size and the migrations are never trimmed. `migrationDone` counts such a sidecar as recording the migration (a one-time change is not repeated on a guess). A remap file whose record could not be written is taken out again (`beforeLaunch`), so no file is left that Nano could never change. NanoOwnedFiles_test `BadOrFullSidecarIsNeverReplaced`, `RecordKeepsValues`; NanoArcadeRemap_test `UnrecordedWriteIsTakenBack`; NanoMameProfiles_test's sidecar case updated.
- To change: `load` and `save` in `rust/crates/nano-core/src/owned_files.rs`.

### rr2-8 (decide): no menu resets every Thimsy remap (low)
- Found: `nanoarcade::removeOwned` (a full reset of Thimsy's remap files, only those still its own) has no caller. arcade_controls_plan.md's device test 5 and §14, and TODO's phase 5 line, said it was the reset.
- Chosen for now: the docs say there is no global reset; Game Options → Arcade Layout → Core default removes one game's file. `removeOwned` stays, now with the rr2-1 check, for a reset if the owner wants one.
- Owner question: (A) add Gamepad Settings → Buttons → "Reset Thimsy's arcade remaps" (runs `removeOwned` under the RetroArch config lock, refused while RetroArch runs; a new string in 21 languages), or (B) no global reset (the docs as they are now). Recommended: B for build 44 (Core default covers a game; a player who wants none of them sets Core default per game or saves a core remap), A later if a tester asks.

### rr2-9: Fight pad is not offered for libretro MAME (low)
- Chosen: the Arcade Layout row cycles Auto and Core default only for a game under `mamearcade` (`nanoarcade::nextChoice(choice, core)`), and shows a Fight pad stored before as Auto (`shownChoice`). FinalBurn Neo and MAME 2003-Plus keep Auto, Core default, Fight pad. README and arcade_controls_plan.md say so. NanoArcadeRemap_test `ArcadeLayoutChoice`.

### rr2-10: the Linux carry-over names the own_timeout property
- fix-sto-6 and TODO's Linux line under "The menu's screen timeout" add a `nanoplat::Power::setOwnTimeout` seam for `publishOwnTimeout` (rr1-1), next to the screen hold's, and the key for control-keys.json; rr1-1 has a Linux line. Docs only.

### rr2-11: round 1's text
- The round-1 intro says both owner questions (rr1-15, rr1-16) were settled on 2026-12-02. sdcardspeed-2's heading and "Chosen" describe `getsCardGroups` / `NanoCardGroups`, with the `PACK_IN_EMULATORS` rule on a "Before" line.

### rr2-checks: what was checked here
- `git apply --cached` of the edited patch on BASE gives exactly the edited tree (980 sections, 21 replaced).
- javac against the built jars: ProcessList, NanoPermGrantBridge and NanoCardGroups (core-oj patched into java.base), no errors or warnings.
- clang `-fsyntax-only` with Nano's AOSP command: NanoArcadeRemap, NanoOwnedFiles, NanoEmuSync, NanoSdMove, NanoMenuButtonMap, NanoMenuPS3Menu, NanoButtonMapReaders, NanoHotkeys, NanoRaConfig and NanoMenuOverlay with none, NanoMenu.cpp with its 3 old warnings; FuseDaemon.cpp with libfuse_jni's command, its one warning in BASE code.
- mame2003_plus.tsv regenerated with merge.py from the pinned sources (the unchanged generator gave the committed table byte for byte first).
- Host: the gtests test_nano_units builds (NanoArcadeRemap, NanoOwnedFiles, NanoMameProfiles, NanoMoveGate, NanoEmuSync, NanoButtonMapReaders among them), the targeted tests and the quick suite (THIMSY_TEST_MODE=quick, 803 tests).
- Not run: an AOSP build, the AOSP test modules, and anything on a Cube.

## review44 round 3: fixes of build 44's third review (TODO.md, the steps each names)

Fifteen confirmed findings on test44 (HEAD 94adda4). The patch was edited with a temporary git index, so it still applies to BASE 0bc531e2 byte for byte. One needs the owner and is marked (decide): rr3-4 (a dim for the monitor). rr2-4 is now tracked in TODO.md too (rr3-13). Nothing here ran on a Cube.

### rr3-1: a launch from the in-game menu writes the arcade remap once the game under it has closed (medium)
- Found: `overlayLaunchGame` ran `nanohotkeys::arcadeRemap` before `overlayLaunchCommand`'s worker closed the app under the overlay. Over a RetroArch game, RetroArch's process was still there, so the writer always said "RetroArch is running" and wrote nothing: a switch from one RetroArch game to an arcade game never got Thimsy's file, and an Arcade Layout choice made from the overlay never took effect on that path.
- Chosen: the reviewer's fix. `overlayLaunchCommand` takes the game's core and ROM (`arcadeCore`, `arcadeRom`) and its worker runs the writer after `overlayCloseRunningApp` and before the `am start`, with the config lock still taken without waiting. A launch queued behind a move of emulator files keeps them (`QueuedLaunch`). The Arcade Layout action still writes at once when RetroArch is not running; over a RetroArch game the next launch writes it, which from the overlay now runs after that game has closed.
- Tests: NanoArcadeRemap_test `WrittenOnceRetroArchHasClosed` (running: "RetroArch is running", nothing written; closed: "wrote ..."); test_nano_units `ArcadeRemapWiring.test_the_overlay_runs_it_after_closing_the_game` (the call is in the worker, after the close, and only there; the queued launch carries the game). TODO's "Owned remaps" steps have the log check.
- To change: the `arcadeRemap` call in `overlayLaunchCommand`'s worker (NanoMenuOverlay.cpp).

### rr3-2: Thimsy's remap records follow the remap folder to the card (medium)
- Found: the sidecar keyed each record by the remap's full path as RetroArch's settings name it. Move Emulator Files rewrites `input_remapping_directory` to the card's `emulator_config/retroarch/config/remaps` and moves the `.rmp` files with it, so after the move no record matched: the files were the player's for good, the badge said "From your remap file", and the old records stayed behind.
- Chosen: records are keyed `retroarch-remaps/<library>/<name>.rmp` (`nanoarcade::remapRecordKey`), the same wherever the remap folder is; RetroArch only ever looks for a game remap at `<remap folder>/<library>/<name>.rmp`. `ownsRemap` (the writer's checks and the badge's) reads that key, then a record under the full path (one a build 44 test image wrote before this); the next write or delete keys it anew and drops the old one. `removeOwned` takes the remap folder in force (`remapDir`) to find a keyed record's file. Not chosen: rewriting the sidecar's keys in the move and its move back (two more writers of the sidecar, under two locks).
- Known: a player who points `input_remapping_directory` elsewhere by hand, and saves there a file with exactly Thimsy's values at the same name, has it taken as Thimsy's. Its text is what Thimsy would write, so nothing of theirs is lost.
- Tests: NanoArcadeRemap_test `RecordFollowsTheRemapFolder` (a re-saved file in a moved folder is kept and then deleted; a reset finds it in the folder named; a full-path record is still read and rekeyed). The other tests read the record by `remapRecordKey`.
- To change: `remapRecordKey`, `ownsRemap` and `removeOwned` in NanoArcadeRemap.cpp.

### rr3-3: adbd's USB side no longer stays paused after the Nano that paused it stops (low)
- Found: only the Nano holding the USB-C lock writes `sys.gammaos.nano.adb_usb_pause`, and nothing cleared it when that Nano stopped. The home exits when it starts a game; with the overlay off no other Nano takes the lock, so a pause left from docking kept `sys.usb.adb.disabled` at 1 through the game, and after a crash.
- Chosen: init clears it when either Nano stops (`init.svc.gammaos-nano=stopped` and `init.svc.gammaos-nano-overlay=stopped` in gammaos-nano.rc), since either can hold the lock. A Nano that takes the lock later sets it again if the port is still the host (its first look), and the Nano that holds the lock while the other stops says it again at its next tick (`adbUsbTick` reads the property back while it shows a pause).
- Tests: test_nano_units `test_adbds_usb_side_waits_while_docked` checks both hooks and the holder's re-set.
- To change: the two stop hooks in gammaos-nano.rc, `adbUsbTick` in NanoMenuMtp.cpp.

### rr3-4 (decide): the monitor does not dim before the screen timeout (low)
- Found: README, TODO's screen timeout step 10 and fix-sto-2 said the panel and the monitor dim and sleep together. `idleDim` writes only the panel's backlight nodes and the lights HAL, and the overlay home's dim is PowerManagerService's brightness, which a DisplayPort monitor does not follow. Docked, the monitor goes from its full picture straight to black.
- Chosen for now: the docs say so (README, TODO step 10, fix-sto-2): the dim is the panel's only, a known gap. No code change.
- Owner question: (A) leave it (the monitor blanks at the timeout with no warning), or (B) add a monitor dim: a SurfaceFlinger colour matrix (or a dim layer) on the external display during the dim stage, cleared at the first input. B needs a new path from Nano to SurfaceFlinger, its own tests and a device check of how each monitor shows it. Recommended: A for build 44, B later if testers miss the warning.
- Linux: fix-sto-2's Linux line already says a monitor has no backlight to dim; B would need a DRM CTM or gamma there.

### rr3-5: Thimsy's Auto device type gives way to the player's own (low)
- Found: on Auto the writer wrote FinalBurn Neo's 517 or MAME 2003-Plus's 769 whenever no remap file existed, even when retroarch.cfg or a core, folder or game override set `input_libretro_device_p1` to something else. RetroArch applies the game remap after the overrides, so Thimsy's device replaced the player's (a MAME 2003-Plus core override with 257, for example).
- Chosen: the reviewer's fix. For an Auto device write (not Fight pad, which the player picks in Nano), `beforeLaunch` stands down when the settings in force set `input_libretro_device_p1` to anything but 1, and deletes its own game file if there is one ("the player's device type N wins" in the log). Button-key remaps are not device types and are written as before. The Button Map now takes the device type from retroarch.cfg and the overrides before a remap (as RetroArch does), and when an override set it and no remap file applies, the badge names that override first ("Core override: MAME 2003-Plus.cfg"); from retroarch.cfg itself the badge's "From your RetroArch settings" says it. No new string.
- Expected, not checked here: RetroArch puts the device back to its value from before the remap when the game closes (`input_remapping_restore_global_config`), so `config_save_on_exit` does not write Thimsy's own 517 or 769 into retroarch.cfg and make the writer stand down for good. TODO's step for rr3-5 shows it on the Cube: after a session of FBNeo `kof98` on Auto, retroarch.cfg's `input_libretro_device_p1` is still 1 and the file is kept.
- Tests: NanoArcadeRemap_test `PlayersDeviceTypeWins` (retroarch.cfg and the three overrides; Fight pad still written; a device of 1 is none; button keys still written); NanoButtonMapReaders_test `DeviceTypeFromAnOverride`. arcade_controls_plan.md §6.1 and NanoArcadeRemap.h's rules say so.
- To change: the `theirDevice` lines in `beforeLaunch` (NanoArcadeRemap.cpp); `deviceNote` and the device line in `readRetroArch` (NanoButtonMapReaders.cpp).

### rr3-6: MAME's default.cfg changes only the game's own buttons on the map (low)
- Found: `applyMameCfg` did not know the game's button count. A `default.cfg` (MAME's input changes for every game) that set P1 Button 3 put "Button 3" on a 2-button game's map, over its button 1.
- Chosen: `applyMameCfg` takes the game's highest button when known (the table's `N`, not `~N`) and skips a button past it; the reader passes it (`mameCfgLayer`). The MAME names wrapper (`tools/arcade-core-wrap/wrap.cpp`, not shipped) does the same; its `THIMSY_BUILD` is 2.
- Tests: NanoButtonMapArcade_test `MameCfg.InvertedThroughTheActiveLayout` (a 2-button layout); NanoButtonMapReaders_test `MameDefaultCfgButtonTheGameLacks` (1942 with a default.cfg for button 3: B stays button 1, no note; its own button 2 still moves); the wrapper's host test.
- To change: `applyMameCfg` in NanoButtonMapArcade.cpp.

### rr3-7: Quick Resume runs the arcade remap writer (low)
- Found: the boot Quick Resume handed RetroArch the game (`launch_rom` / `launch_core`) with no remap step, so a Neo Geo Layout or Arcade Layout change, or a player's folder or core remap saved since, was not applied, and an owned file that should go stayed.
- Chosen: both handoffs (the native preview's and the APK fallback's) run `nanohotkeys::arcadeRemap(qrCore, qrRom)` right after `retroarchConfigFile()`, once the ROM's storage and RetroArch's folder are mounted, before `do_launch`; only when RetroArch's folder's volume is mounted (`isRaConfigVolumeReady`: not after the 30 s fallback, so nothing is written into a card not yet there). The in-process preview (LibretroRunner) still runs the core with no remap: it shows the game for a moment and has no RetroArch input layer.
- Tests: test_nano_units `ArcadeRemapWiring.test_quick_resume_runs_it_before_both_handoffs`. TODO's "Owned remaps" has a Quick Resume step.
- To change: the two `arcadeRemap(qrCore, qrRom)` lines in NanoMenu.cpp.

### rr3-8: the arcade tables' drift guard and ALLOW_BUNDLED_CORES, REFRESH_CORES and build_144.sh (low)
- Found: a core kept from the base under ALLOW_BUNDLED_CORES always failed the guard (its size is the base's), REFRESH_CORES=1 failed it (new lock hashes), build_144.sh did not pass ALLOW_STALE (the guard's only escape) into Docker, the README named none of this, and the guard ran on the 1.2 base, which installs no tables.
- Chosen: build_144.sh passes ALLOW_STALE. mods/10-update-emulators.sh runs the guard on the Nano base only and names the cores it kept from the base (`--kept`): their size or SHA-256 only warns ("arcade tables: warning: ..."), since that `.so` is never the lock's build; a table made for another lock line still fails. The README's cores paragraph says what REFRESH_CORES and ALLOW_BUNDLED_CORES mean for the tables and names ALLOW_STALE.
- Tests: test_check_arcade_tables `test_a_core_kept_from_the_base_only_warns`, and `test_the_build_and_the_refresh_call_it` (the gate, `--kept`, build_144.sh's ALLOW_STALE). tests/e2e/modrun.py clears ALLOW_STALE from the mods' environment.
- To change: the guard's block in mods/10-update-emulators.sh, `problems` in scripts/check_arcade_tables.py.

### rr3-9 to rr3-15: docs
- rr3-9: README's list of what build_144.sh passes into Docker has EDID_1440 and ALLOW_STALE.
- rr3-10: TODO's test 44 arcade checks for phases 0 to 3 say they need Neo Geo Layout Classic (and Arcade Layout Core default for MAME 2003-Plus `sf2`), and give the default build's results and the current badges beside them.
- rr3-11: TODO's scraper step 4 uses the lid or Power during a game (a game pins the screen on, so Android's timeout never turns it off there); scrapewait-3's Bug line says so.
- rr3-12: sdcard_speed_findings.md's item 3 has the per-package card groups (rr2-2), its Notes the rr2-5 cache (no entries or attributes, pages dropped at each open, direct I/O only for `dolphin/` and `hakux/`), and MTP's host is `android.process.media`; arcade44-1's FUSE line the same.
- rr3-13: TODO has rr2-4's owner question as a (decide) item under Arcade and MAME layouts.
- rr3-14: scrape44-10 and scrapewait-3 have Linux lines (the index fields and queue logic carried with NanoScrapePlan.h; a logind sleep inhibitor or `/sys/power/wake_lock` behind a nanoplat seam), and TODO an item.
- rr3-15: TODO's refresh Phase 2 gives REFRESH_SHA256 as `6e1f349f...` (with EDID1440, build 44) and `f9a237f2...` as REFRESH_TABLE1440_SHA256 (EDID_1440=0).

### rr3-checks: what was checked here
- `git apply --cached` of the edited patch on BASE gives exactly the edited tree (980 sections, 15 replaced).
- clang `-fsyntax-only` with Nano's AOSP command: NanoArcadeRemap, NanoButtonMapArcade, NanoButtonMapReaders, NanoMenuMtp, NanoMenuOverlay, NanoMenuPS3Menu, NanoSdMove, NanoMenuButtonMap and NanoHotkeys with none; NanoMenu.cpp with its 3 old warnings. gammaos-nano.rc has no compile check.
- Host: the gtests test_nano_units builds (NanoArcadeRemap, NanoButtonMapArcade, NanoButtonMapReaders, NanoOwnedFiles), the MAME names wrapper's host test (`tools/arcade-core-wrap/build.sh test`), the targeted tests and the quick suite (THIMSY_TEST_MODE=quick, 806 tests, 63 skipped).
- Not run: an AOSP build, the AOSP test modules, the button map goldens, and anything on a Cube.
