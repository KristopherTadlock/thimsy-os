# AL-13: Scraper in the app

- **Stage:** 3, First usable launcher
- **Depends on:** [AL-09](09-ci-and-merge.md), [AL-11](11-setup-and-library.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 10, 13
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
Artwork and game details download in the launcher as in Thimsy OS, and go on while the user plays.

## Today
- A separate service, `gammaos-nano-scrape`, does the work. The home and the service talk through files and properties (`NanoScrapeQueue.h`), and init starts it.
- `nano/gen_ss_creds.py` creates the credentials header at build time from a file kept outside git. The header is in `.gitignore`.

## Design
### Service
- An Android foreground service of the data transfer type, in its own process, running the same worker code (`NanoScrapeWorker.cpp`).
- The queue and progress files stay as they are, in the app's own folder. Starting the service replaces init's start.
- It runs only while there is work the user started. It holds a wake lock only during a download.
- The notification shows progress and has **Stop**. If notifications are refused, scraping still works and progress is shown in the launcher.
- Recent Android versions limit how long such a service may run. When Android stops it, the queue is kept and continues the next time the launcher opens.
- It pauses on metered networks when the user has chosen that, and when storage is nearly full.

### Credentials
- The same credentials as Thimsy OS, prepared by the same script (D-16).
- They are added only in the owner's release build. Builds on GitHub and from other people have none, and ScreenScraper then asks for the user's own account or is not offered, exactly as in an OS build without them.
- They never appear in logs, reports or error messages.

### Same results
The same matching, names and folders, so artwork on a card is found by every platform.

## Files
- `android/app/.../ScrapeService.kt`, `nano/platform/android/Scrape*.cpp`
- `nano/build/sources.d/android.txt`: the `[scrape]` files
- the release script (AL-15)

## Tests
- The existing scraper tests run on the app's build of the worker.
- Service stopped by Android in each step, then continued with no lost or doubled file.
- Network lost, card removed, storage full.
- A check that an APK from a pull request holds no credentials.

## Done when
- A full system is scraped while a game is played, and the card shows the same artwork in Thimsy OS.
