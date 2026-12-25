// What a scrape asks the service for, and which games wait (NanoScrapePlan.h): no request for art
// already there when the game's metadata is there too, a lookup for the metadata alone when it is
// missing, and a game the service did not know, or extra media it did not have, waits 24 hours
// unless Overwrite or Scrape This Game asks. And the scrape service's wakelock.

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

#include "NanoScrapePlan.h"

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

// The start of a PNG: signature, IHDR (25 bytes), then a tEXt chunk of this text.
static std::string pngHead(const std::string& text) {
    return std::string(8 + 25 + 4, '\x01') + "tEXt" + text + std::string(40, '\x02');
}

TEST(ScrapePlan, AnAndroidGamesIconIsKnownByItsMark) {
    const std::string now = pngHead(std::string("Software") + '\0' + "org.thimsy.androidgames");
    const std::string before = pngHead(std::string("Software") + '\0' + "org.gammaosnextimproved.androidgames");
    EXPECT_LE(before.size() - 40, kAndroidGamesHead);   // what isAndroidGamesIcon reads holds it
    EXPECT_TRUE(androidGamesMark(now.data(), now.size()));
    EXPECT_TRUE(androidGamesMark(before.data(), before.size()));   // an older build's icon
    // A picture some other program made, one without a text chunk, and one cut off in the mark.
    const std::string other = pngHead(std::string("Software") + '\0' + "org.thimsy.launcher and more text");
    EXPECT_FALSE(androidGamesMark(other.data(), other.size()));
    const std::string plain(96, '\x01');
    EXPECT_FALSE(androidGamesMark(plain.data(), plain.size()));
    EXPECT_FALSE(androidGamesMark(now.data(), now.size() - 41));
    EXPECT_FALSE(androidGamesMark(now.data(), 0));
}

// The files a lookup finds for a game whose theme lists "miximage, cover", in its order: miximages, then
// covers, and in each the chosen media folder, then the default one.
static GameMediaHit lookUp(const std::vector<std::pair<std::string, bool>>& files, bool skipIcons = false) {
    GameMediaPick pick(skipIcons);
    for (const auto& f : files)
        if (pick.offer(f.first, f.second)) break;
    return pick.result();
}

TEST(ScrapePlan, AnIconShowsOnlyWithoutAPicture) {
    // The icon in miximages, a cover in covers: the cover, though its type is listed after.
    GameMediaHit h = lookUp({{"miximages/G.png", true}, {"covers/G.jpg", false}});
    EXPECT_EQ(h.path, "covers/G.jpg");
    EXPECT_FALSE(h.icon);
    // The icon alone, in both folders: the icon, the first one.
    h = lookUp({{"miximages/G.png", true}, {"covers/G.png", true}});
    EXPECT_EQ(h.path, "miximages/G.png");
    EXPECT_TRUE(h.icon);
    // Two pictures: the first, and the search ends there.
    GameMediaPick pick;
    EXPECT_FALSE(pick.offer("miximages/G.png", true));
    EXPECT_TRUE(pick.offer("covers/G.png", false));
    EXPECT_TRUE(pick.offer("covers/G.jpg", false));
    EXPECT_EQ(pick.result().path, "covers/G.png");
    // Nothing.
    h = lookUp({});
    EXPECT_EQ(h.path, "");
    EXPECT_FALSE(h.icon);
}

TEST(ScrapePlan, AnIconIsLookedUpAgain) {
    // The card is out: the icon in the default folder is what there is, and is kept only until the
    // media folders are looked at again.
    GameMediaHit h = lookUp({{"/storage/emulated/0/covers/G.png", true}});
    EXPECT_TRUE(h.icon);
    EXPECT_TRUE(h.provisional());
    // The card is in, with the user's cover: that one, for good.
    h = lookUp({{"/storage/1234-ABCD/covers/G.jpg", false}, {"/storage/emulated/0/covers/G.png", true}});
    EXPECT_EQ(h.path, "/storage/1234-ABCD/covers/G.jpg");
    EXPECT_FALSE(h.provisional());
    EXPECT_TRUE(lookUp({}).provisional());   // a miss, as before
}

TEST(ScrapePlan, NanosOwnArtBeforeAnIcon) {
    // Nano's cover stands in for any type it is asked for.
    EXPECT_TRUE(androidGamesIconSkipped("miximage", true, false));
    // Its fan art only where the theme lists fanart, as a whole word.
    EXPECT_TRUE(androidGamesIconSkipped("fanart", false, true));
    EXPECT_TRUE(androidGamesIconSkipped("cover, fanart", false, true));
    EXPECT_TRUE(androidGamesIconSkipped("fanart cover", false, true));
    EXPECT_FALSE(androidGamesIconSkipped("cover, miximage", false, true));
    EXPECT_FALSE(androidGamesIconSkipped("cover, myfanart", false, true));
    EXPECT_FALSE(androidGamesIconSkipped("fanarts", false, true));
    EXPECT_FALSE(androidGamesIconSkipped("", false, true));
    EXPECT_FALSE(androidGamesIconSkipped("cover, fanart", false, false));   // no fan art
    // With the icon skipped the lookup finds nothing, and Nano's own art is drawn.
    EXPECT_EQ(lookUp({{"covers/G.png", true}}, true).path, "");
    EXPECT_EQ(lookUp({{"covers/G.png", true}, {"covers/G.jpg", false}}, true).path, "covers/G.jpg");
}

TEST(ScrapePlan, AStoredPictureNamesTheIconInFrontOfIt) {
    // A cover, screenshot or title screen of any file type: the helper's miximage of that game.
    const std::string media = "/storage/1234-ABCD/ES-DE/downloaded_media";
    const std::string icon = media + "/androidgames/miximages/Dr. Mario & Co.png";
    EXPECT_EQ(androidGamesMiximage(media + "/androidgames/covers/Dr. Mario & Co.png"), icon);
    EXPECT_EQ(androidGamesMiximage(media + "/androidgames/covers/Dr. Mario & Co.jpg"), icon);
    EXPECT_EQ(androidGamesMiximage(media + "/androidgames/screenshots/Dr. Mario & Co.webp"), icon);
    EXPECT_EQ(androidGamesMiximage(media + "/androidgames/titlescreens/Dr. Mario & Co.jpeg"), icon);
    // What the ES-DE app does not show in a miximage's place, or shows before it.
    EXPECT_EQ(androidGamesMiximage(media + "/androidgames/fanart/G.jpg"), "");
    EXPECT_EQ(androidGamesMiximage(media + "/androidgames/marquees/G.png"), "");
    EXPECT_EQ(androidGamesMiximage(media + "/androidgames/videos/G.mp4"), "");
    EXPECT_EQ(androidGamesMiximage(media + "/androidgames/miximages/G.png"), "");
    // Another system's cover, Nano's own cover cache, a name without a type, nothing.
    EXPECT_EQ(androidGamesMiximage(media + "/psx/covers/G.png"), "");
    EXPECT_EQ(androidGamesMiximage("/data/system/nano_scrape/0123abcd.box.png"), "");
    EXPECT_EQ(androidGamesMiximage(media + "/androidgames/covers/G"), "");
    EXPECT_EQ(androidGamesMiximage(media + "/androidgames/covers/"), "");
    EXPECT_EQ(androidGamesMiximage(""), "");
}

TEST(ScrapePlan, TheHelpersIconsAreLookedForAfterItWasAsked) {
    AndroidGamesLooks looks;
    EXPECT_FALSE(looks.waiting());   // nothing to do until the helper is asked
    EXPECT_FALSE(looks.due(1000000));
    looks.start(1000000);
    EXPECT_TRUE(looks.waiting());
    EXPECT_FALSE(looks.due(1000000));
    EXPECT_FALSE(looks.due(1001999));
    EXPECT_TRUE(looks.due(1002000));    // 2 s: once
    EXPECT_FALSE(looks.due(1002001));
    EXPECT_TRUE(looks.due(1021000));    // 5, 10 and 20 s passed together (a game ran): one look
    EXPECT_FALSE(looks.due(1021001));
    looks.start(1030000);               // asked again: from the start
    EXPECT_FALSE(looks.due(1031000));
    EXPECT_TRUE(looks.due(1032000));
    EXPECT_TRUE(looks.due(1200000));    // over a minute later: the last one
    EXPECT_FALSE(looks.waiting());
    EXPECT_FALSE(looks.due(1300000));
}
