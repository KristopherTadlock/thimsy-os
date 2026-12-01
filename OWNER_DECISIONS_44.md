# Owner decisions for build 44

Where a fix left a decision open, build 44 uses the recommended option. Each entry says what was chosen and how to change it. Please review them.

## dualswitch: switching to Dual Screen over a game (TODO.md, "Dual Screen switch over a game (build 44)")

Owner report from test 43 (2026-12-01): Docked to Dual Screen while hakuX ran on the monitor (1080p 120 Hz) locked up the system.

### dualswitch-1: which home starts go to Nano's target screen
- What the log shows: the Cube's screen was added as display 3 at 13:02:52.937. WindowManager then logged "redirecting startHomeOnDisplay from 3 to nano target 0" and "pending_exit set, immediate cleanup", and ActivityManager force-stopped hakuX (no saved state). The game was not exiting.
- Cause: adding a display asks for a home start on it ("displayAdded"). In Nano mode `startHomeOnDisplay` moved every start to Nano's target display (display 0), so this one ran display 0's exit path. That path treats `pending_exit` as "the game is exiting" and force-stops it. Any Back press in a game arms `pending_exit` (PhoneWindowManager) until the next home start. Here it was the B press that closed the Quick Menu at 13:02:13, so the switch 40 s later closed the game. Without that press, the same start ran the app-exited checks, which happened to find the game alive.
- Chosen: only a start for display 0 (callers pass it whatever Nano's target is), a start for no display in particular, and a Home press go to Nano's target. A start for another display stays there and is skipped, as before for that display: the second screen gets no secondary home (dual_screen_plan.md, framework item 3). Nano draws its panel UI itself. This covers a switch to Dual Screen from Docked, Mirror or the Cube's screen alone, a swap of the main screen, a plug-in in Dual Screen and the second screen at boot (`startHomeOnAllDisplays`). Second, `pending_exit` no longer counts as an exit while the launched game is still the top running activity on Nano's target and no new game is asked for. A Home press still exits, and the flag stays armed for the real exit.
- To change: `gammaosRedirectsHomeStart` and `gammaosNanoAppStillOnTop` in RootWindowContainer.java.

### dualswitch-2: Back over a game that closed under the Quick Menu
- What the log shows: after the force-stop the framework raised Nano's overlay as the home, but it was already up over the game. At 13:02:57 Back at the top level logged "overlay: resume -> dismissed, app resumed": Nano hid its menu over a dead game. The monitor kept the game's last frame and nothing took input until the monitor was unplugged at 13:03:42. This was the lockup the owner saw.
- Chosen: Back (or Resume) over the game checks `app_launched`. When the framework has cleared it, the app is gone, and Nano switches to the home (the wave), as Quit does, instead of hiding. A PSP clock summon is left as it was.
- To change: the first block after the launcher-mode check in `overlayResume` (NanoMenuOverlay.cpp).

### dualswitch-3: frames with no present fence
- What the log shows: "E/Scheduler: trackPendingFrame: Invalid present fence" about 1700 times a minute, from 13:02:53.848 until the unplug, and 13 times at 12:57:47 while hakuX started. Each one follows "SPRDHWComposer: present_display: No job to commit, return ERR_NO_JOB", one for one (13/13, 247/246, 1693/1694 per minute).
- Cause: the vendor composer presents a display with no layers without a present fence. It was the monitor, the pacesetter in Dual Screen: hakuX was gone and Nano's monitor layer is hidden while its menu is on the Cube's screen. Only the pacesetter's fence goes to the latency tracker, so the empty display was the monitor, and the Cube's screen (with Nano's menu) presented normally. The panel's power-on is not the cause: its first error came 0.9 s after it was on, once the game was gone.
- No frame stall from it: the tracker only logs, and a missing fence counts as no pending frame. Nano's menu on the Cube's screen kept answering Back at 13:02:54 and 13:02:57. The frozen picture was dualswitch-2.
- Chosen: SurfaceFlinger gives the tracker only valid fences. One line says when the pacesetter has had nothing to present for 60 frames, and one when it presents again. The composer is a vendor binary and is not changed.
- Also: the stock warning "Trying to change power mode on inactive display without powering off active display" is not logged for the Cube's screen beside an active monitor. Docked and Dual Screen do that by design; the warning is for a foldable's two panels.
- To change: `onCompositionPresented` and `setPowerModeInternal` in SurfaceFlinger.cpp.

### dualswitch-4: not fixed, and the monitor at 120 Hz
- The Cube's screen takes about 0.7 s to come on ("Excessive delay in drm_blank(): 669ms"). SurfaceFlinger waits for the composer on its main thread, as stock Android does, so the monitor's picture holds for that time once per switch. Moving the call off the main thread would need the vendor composer to take calls for two displays at once, which isn't known. Left as it is; the README says so.
- The monitor at 120 Hz paced both screens, as the README says (the Cube's screen is 60 Hz). With only Nano's menu changing, frames were composed exactly 25 ms apart (1920 of 1951 gaps), every third 120 Hz vsync: Nano's menu drew at 40 fps. At 60 Hz the same work would land every second vsync (30 fps). No error came from the 120 Hz pacing itself. TODO step 10 compares the two on the Cube.

### dualswitch-5: what was checked here
- RootWindowContainer.java compiles against the build 43 services jar. SurfaceFlinger.cpp and NanoMenuOverlay.cpp pass the AOSP build's own clang command (`-fsyntax-only`), with no new warning. The patch applies to the base with `git apply --cached` and gives the intended tree; only the four changed sections differ.
- tests/unit/test_dual_switch.py runs the two home-start decisions on the host (compiled from the patch) and checks the guards in the patch. test_surfaceflinger_yuv420.py has the new SurfaceFlinger blobs. The dual screen, screen arrangement, SurfaceFlinger, Nano unit and patch sync tests pass, and the quick suite ran 628 tests: all passed (60 skipped). Not run: nothing on a Cube (TODO.md).
