// What a scrape asks the service for, and which games wait (NanoScrapePlan.h): no request for art
// already there when the game's metadata is there too, a lookup for the metadata alone when it is
// missing, and a game the service did not know, or extra media it did not have, waits 24 hours
// unless Overwrite or Scrape This Game asks. And the scrape service's wakelock.

#include <gtest/gtest.h>

#include <stdio.h>
#include <unistd.h>

#include "NanoScrapePlan.h"
#include "nano_test_util.h"

using namespace android::nanoscraper;

namespace {
constexpr long long kNow = 1800000000LL;
constexpr long long kDay = 24 * 3600;
constexpr long long kHour = 3600;

LookupAsk ask(const char* by = "screenscraper", const char* query = "", int plat = 4,
              const char* file = "1048576-1700000000") {
    LookupAsk a;
    a.by = by; a.query = query; a.plat = plat; a.file = file;
    return a;
}

NotFoundNote note(long long at, const LookupAsk& a = ask()) {
    NotFoundNote n;
    n.at = at; n.ask = a;
    return n;
}
}  // namespace

// scrapenet59: a Cube with no Wi-Fi said "ScreenScraper request failed" for every game. The codes and
// errnos are curl's in each case; Linux's were measured in a network namespace (CU-SCRAPENET59-2).
TEST(ScrapePlan, ADeviceWithNoConnectionIsToldApart) {
    EXPECT_TRUE(noConnection(6, 0, false));              // Wi-Fi not connected: no name can be looked up
    EXPECT_TRUE(noConnection(7, ENETUNREACH, true));     // no route
    EXPECT_TRUE(noConnection(7, ENETDOWN, true));
}

TEST(ScrapePlan, WiFiLostWithTheAddressKeptIsNoConnection) {
    EXPECT_TRUE(noConnection(6, 0, false));              // the name server is not reached
    EXPECT_TRUE(noConnection(28, 0, false));             // several name servers, asked until the time was up
}

TEST(ScrapePlan, AServiceItsRouterCallsUnreachableIsNotAMissingConnection) {
    // Switched off, or behind a firewall that says "host prohibited": the name was found.
    EXPECT_FALSE(noConnection(7, EHOSTUNREACH, true));
}

TEST(ScrapePlan, AProxyThatCannotBeFoundIsNoConnection) {
    EXPECT_TRUE(noConnection(5, 0, false));              // the Wi-Fi network's proxy, by name, with Wi-Fi off
    EXPECT_FALSE(noConnection(7, ECONNREFUSED, true));   // it is there and refuses
}

TEST(ScrapePlan, AServiceThatFailsIsNotAMissingConnection) {
    EXPECT_FALSE(noConnection(0, 0, true));              // it worked
    EXPECT_FALSE(noConnection(0, ENETUNREACH, true));    // an errno left from an address curl then got past
    EXPECT_FALSE(noConnection(7, ECONNREFUSED, true));   // the server is down
    EXPECT_FALSE(noConnection(7, 0, true));
    EXPECT_FALSE(noConnection(28, 0, true));             // it did not answer in time
    EXPECT_FALSE(noConnection(35, 0, true));             // TLS (a clock that is far off)
    EXPECT_FALSE(noConnection(42, 0, false));            // the user cancelled
}

TEST(ScrapeReason, WiFiOffFromTheStart) {
    ScrapeReason r;
    EXPECT_EQ(r.shown(0), "");
    r.failed("ScreenScraper request failed", true, true);
    EXPECT_EQ(r.shown(0), kNoConnectionText);
}

TEST(ScrapeReason, AServiceThatDoesNotAnswerKeepsItsOwnWords) {
    ScrapeReason r;
    r.failed("ScreenScraper request failed", true, false);
    r.failed("another", true, false);
    EXPECT_EQ(r.shown(0), "ScreenScraper request failed");
}

TEST(ScrapeReason, WiFiLostHalfway) {
    // The request under way got no answer; the next one finds no way out. The other way round (two
    // threads) says the same.
    ScrapeReason r;
    r.reached();
    r.failed("ScreenScraper request failed", true, false);
    r.failed("ScreenScraper request failed", true, true);
    EXPECT_EQ(r.shown(12), kNoConnectionText);
    r.failed("ScreenScraper request failed", true, false);
    EXPECT_EQ(r.shown(12), kNoConnectionText);
}

TEST(ScrapeReason, WiFiLostDuringTheVideos) {
    // Every lookup is done by then: a download has no words of its own.
    ScrapeReason r;
    r.reached();
    r.failed("", true, true);
    EXPECT_EQ(r.shown(0), kNoConnectionText);            // only extra media were asked for
    EXPECT_EQ(r.shown(5), kNoConnectionText);
    r.reached();                                         // it came back and the next video downloads
    EXPECT_EQ(r.shown(5), "");
}

TEST(ScrapeReason, AWrongLoginAfterWiFiCameBack) {
    ScrapeReason r;
    r.failed("ScreenScraper request failed", true, true);
    r.failed("bad login", false, false);
    EXPECT_EQ(r.shown(0), "bad login");
    r.failed("quota", false, false);                     // the first one stays
    EXPECT_EQ(r.shown(0), "bad login");
}

TEST(ScrapeReason, AWrongLoginAfterARequestWithNoAnswer) {
    ScrapeReason r;
    r.failed("ScreenScraper request failed", true, false);
    r.failed("bad login", false, false);
    EXPECT_EQ(r.shown(0), "bad login");
}

TEST(ScrapeReason, AUsedUpQuotaStaysWhenWiFiGoes) {
    ScrapeReason r;
    r.failed("quota", false, false);
    r.failed("ScreenScraper request failed", true, true);
    EXPECT_EQ(r.shown(0), "quota");
    r.reached();
    EXPECT_EQ(r.shown(0), "quota");
}

TEST(ScrapeReason, OneGameWithoutAConnectionAndTheRestNotFound) {
    // The counts are shown, not a connection that is there again.
    ScrapeReason r;
    r.failed("ScreenScraper request failed", true, true);
    r.reached();
    EXPECT_EQ(r.shown(0), "");
    // Under the count of games that got art, why another did not.
    EXPECT_EQ(r.shown(3), "ScreenScraper request failed");
    r.failed("ScreenScraper request failed", true, true);   // and it goes again
    EXPECT_EQ(r.shown(0), kNoConnectionText);
}

TEST(ScrapeReason, OneAnswerAfterManyGamesWithoutOne) {
    // Wi-Fi comes back for the last game, or one of two services is down: most games were never asked
    // for, so the counts alone ("not found") would be wrong.
    ScrapeReason r;
    for (int i = 0; i < 5; i++) r.failed("TheGamesDB request failed", true, i == 0);
    r.reached();
    EXPECT_EQ(r.shown(0), "TheGamesDB request failed");
    for (int i = 0; i < 4; i++) r.reached();             // as many answers as requests without one
    EXPECT_EQ(r.shown(0), "");
}

TEST(ScrapeReason, TheServiceGoesDownAfterGamesItDidNotKnow) {
    ScrapeReason r;
    r.reached();
    r.failed("ScreenScraper request failed", true, false);
    EXPECT_EQ(r.shown(0), "ScreenScraper request failed");
}

TEST(ScrapeReason, WhyNoMoreGamesAreAskedForComesFirst) {
    // The card is full, or the service refused the account three times in a row: that is why the rest is
    // missing, over anything that went wrong before it.
    ScrapeReason r;
    r.failed("ScreenScraper is busy", false, false);
    r.stopped("There is not enough free space for more box art.");
    EXPECT_EQ(r.shown(0), "There is not enough free space for more box art.");
    EXPECT_EQ(r.shown(4), "There is not enough free space for more box art.");
    r.failed("There is not enough free space for more box art.", false, false);
    r.failed("", true, true);                            // Wi-Fi goes too
    r.reached();
    EXPECT_EQ(r.shown(0), "There is not enough free space for more box art.");

    ScrapeReason off;
    off.failed("ScreenScraper request failed", true, true);
    off.stopped("Save failed");
    EXPECT_EQ(off.shown(0), "Save failed");
}

TEST(ScrapeReason, APictureThatDoesNotComeAfterAnAnswerIsNoMissingConnection) {
    // Wi-Fi is back: the lookup is answered, but the picture's own host is not there.
    ScrapeReason r;
    r.failed("ScreenScraper request failed", true, true);
    r.connected();
    r.failed("ScreenScraper request failed", true, false);
    EXPECT_EQ(r.shown(0), "ScreenScraper request failed");
}

TEST(ScrapePlan, ArtAlreadyThereIsNotAskedFor) {
    // Cover and fan art both at their ES-DE names, no extra media asked for: no request.
    ScrapePlan p = planScrape(true, true, true, true, true, false, 0, false);
    EXPECT_FALSE(p.box);
    EXPECT_FALSE(p.fan);
    EXPECT_FALSE(p.lookup);
    // Only the cover is there: the lookup fetches the fan art alone.
    p = planScrape(true, true, true, true, false, false, 0, false);
    EXPECT_FALSE(p.box);
    EXPECT_TRUE(p.fan);
    EXPECT_TRUE(p.lookup);
    // Only the fan art is there.
    p = planScrape(true, true, false, true, true, false, 0, false);
    EXPECT_TRUE(p.box);
    EXPECT_FALSE(p.fan);
    EXPECT_TRUE(p.lookup);
    // Neither is there: both, as before.
    p = planScrape(true, true, false, true, false, false, 0, false);
    EXPECT_TRUE(p.box);
    EXPECT_TRUE(p.fan);
    EXPECT_TRUE(p.lookup);
}

TEST(ScrapePlan, OnlyThePartsTheScrapeWantsCount) {
    // Fan art off: a cover there is all it wants.
    ScrapePlan p = planScrape(true, true, true, false, false, false, 0, false);
    EXPECT_FALSE(p.lookup);
    // Boxart off: a fan art there is all it wants.
    p = planScrape(true, false, false, true, true, false, 0, false);
    EXPECT_FALSE(p.lookup);
    // Fan art off, the cover missing: the cover alone.
    p = planScrape(true, true, false, false, true, false, 0, false);
    EXPECT_TRUE(p.box);
    EXPECT_FALSE(p.fan);
    EXPECT_TRUE(p.lookup);
}

TEST(ScrapePlan, ExtraMediaStillMissingNeedsTheLookup) {
    // Art there, a manual missing: the lookup goes on for the manual, without the art.
    ScrapePlan p = planScrape(true, true, true, true, true, true, 1, false);
    EXPECT_FALSE(p.box);
    EXPECT_FALSE(p.fan);
    EXPECT_TRUE(p.lookup);
    // Art there and every extra medium too: no request.
    p = planScrape(true, true, true, true, true, true, 0, false);
    EXPECT_FALSE(p.lookup);
    // A game whose art the index lists (cover and fan art not asked for): extras alone, as before.
    p = planScrape(true, false, false, false, false, true, 2, false);
    EXPECT_TRUE(p.lookup);
    p = planScrape(true, false, false, false, false, true, 0, false);
    EXPECT_FALSE(p.lookup);
}

TEST(ScrapePlan, OverwriteAsksForEverythingAsBefore) {
    for (bool haveBox : {false, true})
        for (bool haveFan : {false, true}) {
            const ScrapePlan p = planScrape(false, true, haveBox, true, haveFan, false, 0, false);
            EXPECT_TRUE(p.box);
            EXPECT_TRUE(p.fan);
            EXPECT_TRUE(p.lookup);
        }
    const ScrapePlan p = planScrape(false, true, true, false, false, true, 0, false);
    EXPECT_TRUE(p.box);
    EXPECT_TRUE(p.lookup);
}

TEST(ScrapePlan, AJobAskingForNothingGoesOnAsBefore) {
    // scrapeRom answers it without a request ("Scraping disabled").
    EXPECT_TRUE(planScrape(true, false, false, false, false, false, 0, false).lookup);
    EXPECT_TRUE(planScrape(false, false, false, false, false, false, 0, false).lookup);
}

TEST(ScrapePlan, OnlyARealNotFoundIsRemembered) {
    EXPECT_TRUE(rememberNotFound(true, false, false));
    EXPECT_FALSE(rememberNotFound(true, true, false));    // a network, quota or server error
    EXPECT_FALSE(rememberNotFound(true, false, true));    // a cancel
    EXPECT_FALSE(rememberNotFound(false, false, false));  // matched, or a request this game could not make
    EXPECT_FALSE(rememberNotFound(false, true, false));
}

TEST(ScrapePlan, ANotFoundGameWaits24Hours) {
    EXPECT_EQ(kScrapeRecheckSecs, kDay);
    EXPECT_TRUE(notFoundWaits(false, false, note(kNow - 1), ask(), kNow));
    EXPECT_TRUE(notFoundWaits(false, false, note(kNow - 23 * kHour), ask(), kNow));
    EXPECT_TRUE(notFoundWaits(false, false, note(kNow - kDay + 1), ask(), kNow));
    EXPECT_TRUE(notFoundWaits(false, false, note(kNow), ask(), kNow));
    EXPECT_FALSE(notFoundWaits(false, false, note(kNow - kDay), ask(), kNow));
    EXPECT_FALSE(notFoundWaits(false, false, note(kNow - 2 * kDay), ask(), kNow));
    EXPECT_FALSE(notFoundWaits(false, false, note(kNow - 29 * kDay), ask(), kNow));   // build 43 still waited
    EXPECT_FALSE(notFoundWaits(false, false, NotFoundNote(), ask(), kNow));   // never answered "not found"
    // TheGamesDB follows the same rules.
    EXPECT_TRUE(notFoundWaits(false, false, note(kNow - kHour, ask("thegamesdb", "", 6)), ask("thegamesdb", "", 6), kNow));
}

TEST(ScrapePlan, MissingExtraMediaWaits24Hours) {
    EXPECT_TRUE(extrasMissingWaits(false, false, kNow - kHour, kNow));
    EXPECT_TRUE(extrasMissingWaits(false, false, kNow - kDay + 1, kNow));
    EXPECT_FALSE(extrasMissingWaits(false, false, kNow - kDay, kNow));
    EXPECT_FALSE(extrasMissingWaits(false, false, kNow - 29 * kDay, kNow));
    EXPECT_FALSE(extrasMissingWaits(false, false, 0, kNow));              // never asked
    EXPECT_FALSE(extrasMissingWaits(false, false, kNow + kHour, kNow));   // a clock set back
    EXPECT_FALSE(extrasMissingWaits(true, false, kNow - kHour, kNow));    // Overwrite
    EXPECT_FALSE(extrasMissingWaits(false, true, kNow - kHour, kNow));    // Scrape This Game
}

TEST(ScrapePlan, TheScrapeServiceStaysAwake) {
    // A timed lock: 60 s in nanoseconds, so it lapses on its own after a crash.
    EXPECT_EQ(scrapeWakeLockLine(), std::string("nano_scrape 60000000000"));
    EXPECT_LT(kScrapeWakeRearmMs * 2, kScrapeWakeLockMs);   // armed again well before it lapses
    EXPECT_TRUE(scrapeWakeRearm(0, 5));                       // the first time
    EXPECT_FALSE(scrapeWakeRearm(1000, 1000 + kScrapeWakeRearmMs - 1));
    EXPECT_TRUE(scrapeWakeRearm(1000, 1000 + kScrapeWakeRearmMs));
    EXPECT_TRUE(scrapeWakeRearm(1000, 500));                  // a clock that went back
}

TEST(ScrapePlan, OverwriteAndScrapeThisGameAskAgain) {
    EXPECT_FALSE(notFoundWaits(true, false, note(kNow - kHour), ask(), kNow));
    EXPECT_FALSE(notFoundWaits(false, true, note(kNow - kHour), ask(), kNow));
    EXPECT_FALSE(notFoundWaits(true, true, note(kNow - kHour), ask(), kNow));
}

TEST(ScrapePlan, AnotherServiceOrSearchNameAsksAgain) {
    // TheGamesDB after ScreenScraper did not know it, or a title typed since (Rename / Edit Title).
    EXPECT_FALSE(notFoundWaits(false, false, note(kNow - kHour), ask("thegamesdb"), kNow));
    EXPECT_FALSE(notFoundWaits(false, false, note(kNow - kHour), ask("screenscraper", "Super Game"), kNow));
    EXPECT_FALSE(notFoundWaits(false, false, note(kNow - kHour, ask("screenscraper", "Super Game")), ask(), kNow));
}

TEST(ScrapePlan, AnotherPlatformOrFileAsksAgain) {
    // The system's platform set again (Scrape Platform), or another dump at the same name.
    EXPECT_FALSE(notFoundWaits(false, false, note(kNow - kHour), ask("screenscraper", "", 3), kNow));
    EXPECT_FALSE(notFoundWaits(false, false, note(kNow - kHour), ask("screenscraper", "", 4, "1048576-1700000500"), kNow));
    EXPECT_FALSE(notFoundWaits(false, false, note(kNow - kHour), ask("screenscraper", "", 4, "2097152-1700000000"), kNow));
    EXPECT_TRUE(sameAsk(ask(), ask()));
    EXPECT_FALSE(sameAsk(ask(), ask("screenscraper", "", 0)));
}

TEST(ScrapePlan, AClockSetBackAsksAgain) {
    EXPECT_FALSE(notFoundWaits(false, false, note(kNow + kDay), ask(), kNow));
}

TEST(ScrapePlan, AMatchClearsTheNotFoundNote) {
    NotFoundNote n = note(kNow - kHour);
    // No lookup, or a failure: the note stays.
    noteLookup(&n, NotFoundNote(), false);
    EXPECT_EQ(n.at, kNow - kHour);
    EXPECT_EQ(n.ask.by, std::string("screenscraper"));
    // A new "not found" replaces it.
    noteLookup(&n, note(kNow, ask("thegamesdb", "Other", 6)), false);
    EXPECT_EQ(n.at, kNow);
    EXPECT_EQ(n.ask.by, std::string("thegamesdb"));
    EXPECT_EQ(n.ask.query, std::string("Other"));
    EXPECT_EQ(n.ask.plat, 6);
    // A match clears it, also one with no title (only names of other regions).
    noteLookup(&n, NotFoundNote(), true);
    EXPECT_EQ(n.at, 0);
    EXPECT_TRUE(n.ask.by.empty());
    EXPECT_TRUE(n.ask.query.empty());
    EXPECT_TRUE(n.ask.file.empty());
    EXPECT_FALSE(notFoundWaits(false, false, n, ask(), kNow));
}

TEST(ScrapePlan, KeptArtJoinsTheEntry) {
    // A fresh entry gets the kept cover and fan art.
    std::string box, fan;
    int kept = 0;
    mergeKeptArt(&box, &fan, &kept, "/c/covers/a.png", "/c/fanart/a.jpg", 3);
    EXPECT_EQ(box, std::string("/c/covers/a.png"));
    EXPECT_EQ(fan, std::string("/c/fanart/a.jpg"));
    EXPECT_EQ(kept, 3);
    // Only a cover found: the entry's fan art (a scraped one, not kept) stays as it is.
    box = "/cache/a-box.png"; fan = "/cache/a-fan.jpg"; kept = 0;
    mergeKeptArt(&box, &fan, &kept, "/c/covers/a.png", "", 1);
    EXPECT_EQ(box, std::string("/c/covers/a.png"));
    EXPECT_EQ(fan, std::string("/cache/a-fan.jpg"));
    EXPECT_EQ(kept, 1);
    // Only a fan art found: the kept cover stays kept.
    mergeKeptArt(&box, &fan, &kept, "", "/c/fanart/a.jpg", 2);
    EXPECT_EQ(box, std::string("/c/covers/a.png"));
    EXPECT_EQ(fan, std::string("/c/fanart/a.jpg"));
    EXPECT_EQ(kept, 3);
    // Nothing found (a "not found" result): nothing changes, nothing is wiped.
    mergeKeptArt(&box, &fan, &kept, "", "", 0);
    EXPECT_EQ(box, std::string("/c/covers/a.png"));
    EXPECT_EQ(fan, std::string("/c/fanart/a.jpg"));
    EXPECT_EQ(kept, 3);
}

TEST(ScrapePlan, AGameWithoutMetadataIsLookedUp) {
    // Cover and fan art there, the metadata missing: a lookup for the metadata alone, no download.
    ScrapePlan p = planScrape(true, true, true, true, true, false, 0, true);
    EXPECT_FALSE(p.box);
    EXPECT_FALSE(p.fan);
    EXPECT_TRUE(p.meta);
    EXPECT_TRUE(p.lookup);
    // The same with its metadata there: no request.
    p = planScrape(true, true, true, true, true, false, 0, false);
    EXPECT_FALSE(p.meta);
    EXPECT_FALSE(p.lookup);
    // Art the index lists (cover and fan art not asked for), no extra media: the metadata alone.
    p = planScrape(true, false, false, false, false, false, 0, true);
    EXPECT_FALSE(p.box);
    EXPECT_FALSE(p.fan);
    EXPECT_TRUE(p.meta);
    EXPECT_TRUE(p.lookup);
    // Every extra medium there too: still looked up for the metadata.
    p = planScrape(true, false, false, false, false, true, 0, true);
    EXPECT_TRUE(p.meta);
    EXPECT_TRUE(p.lookup);
    // A part still missing: the lookup fetches it and brings the metadata as any lookup does.
    p = planScrape(true, true, true, true, false, false, 0, true);
    EXPECT_FALSE(p.box);
    EXPECT_TRUE(p.fan);
    EXPECT_FALSE(p.meta);
    EXPECT_TRUE(p.lookup);
    p = planScrape(true, true, true, true, true, true, 1, true);
    EXPECT_FALSE(p.box);
    EXPECT_FALSE(p.fan);
    EXPECT_TRUE(p.meta);
    EXPECT_TRUE(p.lookup);
}

TEST(ScrapePlan, OverwriteIgnoresMissingMetadata) {
    // Overwrite asks for everything as before; needMeta adds nothing.
    for (bool needMeta : {false, true}) {
        ScrapePlan p = planScrape(false, true, true, true, true, false, 0, needMeta);
        EXPECT_TRUE(p.box);
        EXPECT_TRUE(p.fan);
        EXPECT_FALSE(p.meta);
        EXPECT_TRUE(p.lookup);
        p = planScrape(false, false, false, false, false, false, 0, needMeta);
        EXPECT_FALSE(p.meta);
        EXPECT_TRUE(p.lookup);   // asks for nothing: scrapeRom answers it without a request
    }
    EXPECT_FALSE(metadataMissing(true, true, false, false, false));
}

TEST(ScrapePlan, WhatCountsAsMetadata) {
    EXPECT_FALSE(metaValue(""));
    EXPECT_FALSE(metaValue("unknown"));   // ES-DE's "not set" for genre, players, developer, publisher
    EXPECT_FALSE(metaValue("Unknown"));
    EXPECT_FALSE(metaValue("0"));         // ES-DE's "not set" rating
    EXPECT_FALSE(metaValue("0.0"));
    EXPECT_TRUE(metaValue("0.8"));
    EXPECT_TRUE(metaValue("1-2"));
    EXPECT_TRUE(metaValue("Unknown Soldier"));
    EXPECT_TRUE(metaValue("A platform game."));
    const std::string none;
    // No field at all (only a title, which is not passed): missing.
    EXPECT_FALSE(hasMetadata(none, none, none, none, none, none, none));
    EXPECT_FALSE(hasMetadata(none, "unknown", "unknown", "0", none, "unknown", "unknown"));
    // Any one field is metadata.
    EXPECT_TRUE(hasMetadata("A platform game.", none, none, none, none, none, none));
    EXPECT_TRUE(hasMetadata(none, "Platform", none, none, none, none, none));
    EXPECT_TRUE(hasMetadata(none, none, "1", none, none, none, none));
    EXPECT_TRUE(hasMetadata(none, none, none, "16/20", none, none, none));
    EXPECT_TRUE(hasMetadata(none, none, none, none, "1991-11-21", none, none));
    EXPECT_TRUE(hasMetadata(none, none, none, none, none, "Nintendo EAD", none));
    EXPECT_TRUE(hasMetadata(none, none, none, none, none, none, "Nintendo"));
}

TEST(ScrapePlan, MetadataCountsWhereverItIs) {
    // Overwrite off, the scrape asks for something.
    EXPECT_TRUE(metadataMissing(false, true, false, false, false));    // nowhere
    EXPECT_FALSE(metadataMissing(false, true, false, true, false));    // in Nano's index entry
    EXPECT_FALSE(metadataMissing(false, true, false, false, true));    // in the ES-DE gamelist (adopted as it is)
    EXPECT_FALSE(metadataMissing(false, true, true, false, false));    // a lookup wrote the entry, with no text
    EXPECT_FALSE(metadataMissing(false, false, false, false, false));  // Boxart, Fan Art and extra media off
    EXPECT_TRUE(lookedUp("screenscraper"));
    EXPECT_TRUE(lookedUp("thegamesdb"));
    EXPECT_FALSE(lookedUp(""));         // only kept art, or a "not found"
    EXPECT_FALSE(lookedUp("manual"));   // a cover picked by hand
}

TEST(ScrapePlan, KeptArtJoinsAfterAFailedMetadataLookup) {
    // Cover and fan art kept, only the metadata asked: a "not found" still adds both to the index.
    EXPECT_EQ(keptArtAfterFailure(false, false, 3), 3);
    EXPECT_EQ(keptArtAfterFailure(false, false, 1), 1);   // Fan Art off: the cover alone
    EXPECT_EQ(keptArtAfterFailure(false, false, 0), 0);   // nothing kept: nothing to add
    // A cover or fan art still to fetch: the kept one stays out, or the game would be left out.
    EXPECT_EQ(keptArtAfterFailure(false, true, 1), 0);
    EXPECT_EQ(keptArtAfterFailure(true, false, 2), 0);
    // Only the cover and fan art bits.
    EXPECT_EQ(keptArtAfterFailure(false, false, 7), 3);
}

// The Android Games helper's icons (NanoMenu::androidGameIcon asks these only for a game without a file).
TEST(ScrapePlan, AnAppIconBelongsToAnAndroidGame) {
    const std::string dir = "/icons";
    EXPECT_EQ(androidGamesIconFile(dir, "/storage/emulated/0/ROMs/androidgames/Game.app"), "/icons/Game.png");
    EXPECT_EQ(androidGamesIconFile(dir, "/roms/androidgames/A & B v1.5 (2).app"), "/icons/A & B v1.5 (2).png");
    EXPECT_EQ(androidGamesIconFile(dir, "/roms/androidgames/a.app.app"), "/icons/a.app.png");
    EXPECT_EQ(androidGamesIconFile("", "/roms/androidgames/Game.app"), "");   // no helper (Linux)
    for (const char* rom : {"/roms/ports/Game.app", "/roms/myandroidgames/Game.app", "/roms/androidgames/x/Game.app",
                            "/roms/androidgames/Game.zip", "/roms/androidgames/.app", "/roms/androidgames/",
                            "androidgames/Game.app", "/Game.app", "Game.app", "/", ""}) {
        EXPECT_EQ(androidGamesIconFile(dir, rom), "") << rom;
        EXPECT_FALSE(androidGamesFile(rom)) << rom;
    }
}

// Picked with its app not installed, such a file is refused with a message (launchSelectedAppShortcut).
TEST(ScrapePlan, AnAndroidGamesFileIsKnownOnEveryDrive) {
    for (const char* rom : {"/storage/emulated/0/ROMs/androidgames/Game.app", "/mnt/media_rw/12AB-34CD/roms/androidgames/a.app"})
        EXPECT_TRUE(androidGamesFile(rom)) << rom;
}

TEST(ScrapePlan, AnAppFileIsAnAndroidGame) {
    EXPECT_TRUE(appFile("/roms/androidgames/Game.app"));
    for (const char* rom : {"/roms/snes/Game.zip", "/roms/snes/Game.app.zip", "/roms/snes/app", ".app", ""})
        EXPECT_FALSE(appFile(rom)) << rom;
}

// The same lines as GameFilesCheck.java's readsWhatAPersonWrites.
TEST(ScrapePlan, AnAppFileNamesItsPackage) {
    for (const char* line : {"com.a", "com.a\n", " com.a \r\n", "\xEF\xBB\xBF" "com.a\r\n", "com.a/.Main\n"})
        EXPECT_EQ(appFilePackage(line), "com.a") << line;
    for (const char* line : {"", "\n", " \r\n", "\xEF\xBB\xBF", "/", "/.Main\n"})
        EXPECT_EQ(appFilePackage(line), "") << line;
}

TEST(ScrapePlan, AnAppIconShowsWhereBoxArtWould) {
    for (const char* types : {"cover", "image", "miximage", "marquee, cover", "screenshot,miximage", "fanart, cover", ""})
        EXPECT_TRUE(androidGamesIconTurn(types, false, false)) << types;
    for (const char* types : {"screenshot", "marquee", "fanart", "video", "none", "titlescreen, screenshot"})
        EXPECT_FALSE(androidGamesIconTurn(types, false, false)) << types;
}

TEST(ScrapePlan, NanosOwnArtBeforeAnAppIcon) {
    // A scraped or set box, whatever is asked for.
    for (const char* types : {"cover", "miximage", "fanart, cover", ""})
        EXPECT_FALSE(androidGamesIconTurn(types, true, false)) << types;
    // Scraped fan art where the list names it, before or after the box; elsewhere it does not show.
    EXPECT_FALSE(androidGamesIconTurn("fanart, cover", false, true));
    EXPECT_FALSE(androidGamesIconTurn("cover fanart", false, true));
    EXPECT_TRUE(androidGamesIconTurn("cover", false, true));
}

// A PortMaster port with a cover and a screenshot of its own: the type the theme lists first is shown.
TEST(ScrapePlan, TheCoverGoesBeforeAPortsScreenshotWhereItIsListedFirst) {
    for (const char* types : {"cover, screenshot", "cover screenshot", "miximage, screenshot, cover", "marquee,image,screenshot"})
        EXPECT_TRUE(standsInBefore("screenshot", types, true, false)) << types;
    for (const char* types : {"screenshot", "screenshot, cover", "marquee, screenshot, miximage", "3dbox, screenshot", ""})
        EXPECT_FALSE(standsInBefore("screenshot", types, true, false)) << types;
    // Scraped fan art shows the same way; what Nano does not have stands in for nothing.
    EXPECT_TRUE(standsInBefore("screenshot", "fanart, screenshot", true, true));
    EXPECT_FALSE(standsInBefore("screenshot", "fanart, screenshot", true, false));
    EXPECT_FALSE(standsInBefore("screenshot", "cover, screenshot", false, false));
}

TEST(ScrapePlan, AHandPickedCoverStaysManual) {
    // A lookup for the metadata of a game whose cover was picked by hand: the cover stays manual.
    EXPECT_EQ(resultScraper("manual", true, false, "screenscraper"), std::string("manual"));
    EXPECT_EQ(resultScraper("manual", true, false, "thegamesdb"), std::string("manual"));
    // A result with a cover (Overwrite) replaces it, and so the scraper too.
    EXPECT_EQ(resultScraper("manual", true, true, "screenscraper"), std::string("screenscraper"));
    // No hand-picked cover there: the service's name, as before.
    EXPECT_EQ(resultScraper("manual", false, false, "screenscraper"), std::string("screenscraper"));
    EXPECT_EQ(resultScraper("", true, false, "thegamesdb"), std::string("thegamesdb"));
    EXPECT_EQ(resultScraper("thegamesdb", true, false, "screenscraper"), std::string("screenscraper"));
}

TEST(ScrapePlan, ACoverThatDidNotArriveIsAskedForAgain) {
    EXPECT_EQ(1, artStillToGet(1, false, true));   // the network failed for the cover, the fan art was saved
    EXPECT_EQ(0, artStillToGet(1, true, true));    // a cover picked by hand since
    EXPECT_EQ(2, artStillToGet(2, true, false));
    EXPECT_EQ(0, artStillToGet(0, true, false));   // the service has no fan art: not asked for each time
}

// "Scrape with Custom Name" found the game, and its cover did not arrive.
TEST(ScrapePlan, WhatAGameLacksIsAskedForUnderTheNameItWasFoundBy) {
    EXPECT_EQ("Right Name", searchName(true, 1, "Right Name", ""));
    EXPECT_EQ("Right Name", searchName(true, 0, "Right Name", "My Title"));   // extra media turned on since
    EXPECT_EQ("Right Name", searchName(false, 3, "Right Name", ""));          // no picture arrived
    EXPECT_EQ("Right Name", searchName(false, 3, "Right Name", "My Title"));  // nor for a game renamed before
    EXPECT_EQ("", searchName(true, 1, "", "My Title"));                       // found by its file, renamed since
    // The title the user typed: for a game not found yet, and an older build's entry.
    EXPECT_EQ("My Title", searchName(false, 0, "", "My Title"));
    EXPECT_EQ("My Title", searchName(true, 0, "", "My Title"));
    EXPECT_EQ("", searchName(true, 0, "", ""));
}

// The name found the wrong game and no picture of it is there: Edit Title or Reset Boxart takes it back.
TEST(ScrapePlan, ATitleTypedOrACoverResetTakesTheSearchNameBack) {
    std::string search = "Wrong Name";
    int later = 3;
    forgetSearch(false, &search, &later);
    EXPECT_EQ("", search);
    EXPECT_EQ(0, later);
    EXPECT_EQ("My Title", searchName(false, later, search, "My Title"));   // typed
    EXPECT_EQ("", searchName(false, later, search, ""));                   // emptied: the file name
    // A game with art renamed: its missing cover is still asked for under the name that found it.
    search = "Right Name";
    later = 1;
    forgetSearch(true, &search, &later);
    EXPECT_EQ("Right Name", searchName(true, later, search, "My Title"));
    EXPECT_EQ(1, later);
}

// Titles the user typed are dropped only for a game that is surely gone, never for a card that is out.
TEST(ScrapePlan, AGameIsGoneOnlyWhileItsFolderIsThere) {
    const std::string dir = nanotest::makeTempDir("scrapeplan");
    ASSERT_FALSE(dir.empty());
    const auto noRoot = [](const std::string&) { return false; };
    const auto everyRoot = [](const std::string&) { return true; };
    const std::string rom = dir + "/game.zip";
    FILE* f = fopen(rom.c_str(), "wb");
    ASSERT_NE(nullptr, f);
    fclose(f);
    EXPECT_FALSE(romGone(rom, noRoot));                      // there
    EXPECT_TRUE(romGone(dir + "/deleted.zip", noRoot));      // its folder is there, the game is not
    EXPECT_FALSE(romGone(dir + "/card/game.zip", noRoot));   // the folder is away (the card is out)
    EXPECT_FALSE(romGone(dir + "/deleted.zip", everyRoot));  // at the top of a card's mount folder
    EXPECT_FALSE(romGone(rom + "/inside", noRoot));          // not "no such file": not known
    EXPECT_FALSE(romGone("", noRoot));
    EXPECT_FALSE(romGone("game.zip.gone", noRoot));
    unlink(rom.c_str());
    rmdir(dir.c_str());
}

// The service had no video (bit 2); ten minutes later only the cover is asked for, or another medium.
TEST(ScrapePlan, ACoverFetchedLaterKeepsTheWaitForExtraMedia) {
    int missing = 2;
    long long at = kNow;
    noteExtras(&missing, &at, 0, 0, kNow + 600);
    EXPECT_EQ(2, missing);
    EXPECT_EQ(kNow, at);
    noteExtras(&missing, &at, 4, 4, kNow + 900);
    EXPECT_EQ(6, missing);
    EXPECT_EQ(kNow + 900, at);
    noteExtras(&missing, &at, 6, 4, kNow + kDay);   // the video is there now
    EXPECT_EQ(4, missing);
}

// What another game lacked, or a game the service did not know, says nothing about the one found now.
TEST(ScrapePlan, MissingExtraMediaWaitsOnlyForTheSameGame) {
    EXPECT_TRUE(sameGameAsked("", NotFoundNote(), ""));                      // its cover came later
    EXPECT_TRUE(sameGameAsked("Right Name", NotFoundNote(), "Right Name"));
    EXPECT_FALSE(sameGameAsked("", NotFoundNote(), "My Title"));             // the file name found another game
    EXPECT_FALSE(sameGameAsked("Wrong Name", NotFoundNote(), ""));
    EXPECT_FALSE(sameGameAsked("", note(kNow), "My Title"));                 // not found, renamed, found
    EXPECT_FALSE(sameGameAsked("", note(kNow), ""));                         // not found, platform set, found
}

TEST(ScrapePlan, OnlyPicturesAreDeletedAsArt) {
    for (const char* p : {"/a/b.png", "/a/b.JPG", "/a/b.jpeg", "/a/b.webp", "/a/b.box.png"}) EXPECT_TRUE(isPictureName(p)) << p;
    for (const char* p : {"", "/a/b", "/a/b.", "/a/systems.json", "/a/game.zip", "/a.png/b", "/a/b.png.bak"})
        EXPECT_FALSE(isPictureName(p)) << p;
}
