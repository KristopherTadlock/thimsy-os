# Owner decisions for build 44

Where a fix left a decision open, build 44 uses the option below. Each entry says what was chosen and how to change it. Please review them.

## scrape44: no lookup for art already there; not-found games wait 30 days (TODO.md, "Boxart scraper: no lookup for art already there (build 44)")

### scrape44-1: where the art on the card is checked
- Bug: owner report from test 43. With Overwrite off, a home left a game out only when Nano's own index listed a cover or fan art. Art in the ES-DE folder that the index did not list (common since test 43 adopts the card's ES-DE folder as it is) was only found after the ScreenScraper lookup, so each such game cost one request of the daily quota on every run.
- Chosen: the scrape service checks the cover and fan art at their ES-DE names before the lookup, the same way the lookup did after it (`existingArt`: Overwrite off, any of .png, .jpg, .jpeg, .webp). It asks only for the parts still missing. A game with every part the scrape wants, every extra medium it wants and its metadata (scrape44-9) makes no request and counts as skipped. The homes still read only the index (and the gamelists they already read, scrape44-9) when they build the list: checking the card's pictures for every game there would slow the start of a large scrape.
- To change: the `identify` lambda in NanoScrapeWorker.cpp and `planScrape` in NanoScrapePlan.h.

### scrape44-2: the art found without a lookup goes into the index
- Owner decision (2026-12-01): "If the game metadata is missing look it up." So a game goes without a lookup only when its art and its metadata are both there (scrape44-9). A game whose metadata is missing is looked up, keeps the art it has, and gets its title and metadata as any lookup does.
- Chosen: the service writes a results line for a game it did not look up with only the kept cover and fan art (`"artonly": true`, `kept` set). Every home adds them to the game's index entry and changes nothing else in it: no title, no metadata, nothing in the gamelist. Such a game already has its metadata in the index or the ES-DE gamelist, so nothing is lost. The next scrape then leaves the game out when it builds the list. The pictures count as kept, so Clear Boxart never deletes them. A lookup that fails reports no kept art: the index would then list the game, the next scrape would leave it out, and the part still missing would never be fetched. A "not found" goes into the entry the same way (`nf`), without any art.
- Note: as before, a game the index lists with a cover or fan art is left out of the next scrape when its metadata is there. A game that had only its cover with Fan Art off gets no fan art when Fan Art is turned on later, unless Overwrite is on (a lookup for missing metadata fetches no art either).
- To change: `artOnly` in `scraperDrainResults` (NanoMenuScraper.cpp) and the two `artOnly` results in NanoScrapeWorker.cpp.

### scrape44-3: which answers count as "not found"
- Chosen: only the service's own answer that it does not know the game: ScreenScraper's "non trouvé" reply, or a reply whose `response` holds no game; TheGamesDB's empty game list with code 200. A network, quota, login or server error, a request this one game could not make, and a lookup a cancel cut short are not remembered (`rememberNotFound`). A TheGamesDB reply with any other code (a rate limit, a server error, maintenance) and a ScreenScraper JSON reply without `response` now count as a failed request, not as "not found". Before, they only marked the extra media as missing; with the 30-day wait, one bad minute would have made every game left in the run wait.
- To change: `rememberNotFound` in NanoScrapePlan.h, or where `notFound` is set in NanoScraper.cpp.

### scrape44-4: how long a not-found game waits, and what asks again
- Chosen: 30 days, the same as extra media the service did not have. Overwrite on, and Scrape This Game, ask again at once. So does any change in how the game would be asked: another service (TheGamesDB after ScreenScraper, or back), another search name (a title typed with Rename / Edit Title, or one taken back), another platform for the system (the scraper `platform` in systems.json, or a new id in Nano's own table; a wrong platform is a common cause of "not found"), or another file at the game's name (a new size or change time, such as a good dump in place of a bad one). A match clears the note, also one without a title. A clock set back before the answer asks again too. The index keeps the time and how the game was asked (`nfwhen`, `nfby`, `nfq`, `nfplat`, `nffile`), as it keeps `xmiss` and `xwhen`.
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
- Where: the home decides when it builds the list (`scrapeSystemsAsync`), from the index and the gamelist metadata it already keeps (`mEsdeGamelistMeta`). With Overwrite off it first reads each scraped system's gamelist on the gamelist worker and waits for it (`esdeEnsureGamelistLoaded`, `kGlWait`). That is one parse per gamelist, again only after it changes; it is the same read the ES-DE theme and the Information screen use. The answer goes in the job (`QueueJob::needMeta`, `"needMeta": true` in the queue file). The service reads no gamelist.
- What the service does: with `needMeta` it looks the game up even when every picture and extra medium the scrape wants is there (`planScrape`, `ScrapePlan::meta`). Nothing is downloaded for the art already there: a picture at its ES-DE name stays and counts as kept, and a game whose art the index lists asks for no cover or fan art. TheGamesDB then skips its images request. The game counts as a hit, and its title and metadata go into the index and, in store mode, into the gamelist fields that are still empty. A "not found" waits 30 days as any other (scrape44-4). A failed request reports nothing, so the next scrape tries again. Overwrite behaves as before, and Scrape This Game always looks the game up.
- Not done: Boxart and Fan Art both off with no extra medium asks for nothing, as before; no lookup for metadata alone then.
- To change: `metaValue`, `hasMetadata`, `lookedUp` and `metadataMissing` in NanoScrapePlan.h (which fields count, and whether a lookup's entry counts), and the `j.needMeta` line in `scrapeSystemsAsync` (NanoMenuScraper.cpp) for where it is read. To count the title too, add it to `hasMetadata`. To skip the gamelist read, drop the `esdeEnsureGamelistLoaded` call (games ES-DE described would then be looked up until the gamelist is read for the ES-DE theme).

### scrape44-checks: what was checked here
- Host tests: `NanoScrapePlan_test.cpp` (17 tests, 4 of them for scrape44-9) through test_scrape_plan, and the wiring check `test_the_scraper_uses_the_scrape_plan`, in tests/unit/test_nano_units.py. The quick suite passes (623 tests, 60 skipped). The results line (resultLine, parseResultLine) and the queue file's `needMeta` have no host test: NanoScrapeQueue.cpp needs Android's property headers and the developer-credentials header.
- NanoMenuScraper.cpp, NanoScraper.cpp, NanoScrapeQueue.cpp, NanoScrapeWorker.cpp and NanoSdMove.cpp pass Nano's AOSP clang command (`-fsyntax-only`) with the scrape service's `-Wall -Werror -Wunused -Wunreachable-code` added. NanoScrapePlan_test.cpp passes it with `-Wall -Wextra -Werror` and the gtest headers. NanoMenu.cpp, NanoThemeEngine.cpp and NanoMenuXmb.cpp, which include NanoMenu.h and the scrape headers, have no errors with Nano's own command.
- Not run: the AOSP unit test module (needs a build), and nothing on a Cube. TODO.md has the device steps.
