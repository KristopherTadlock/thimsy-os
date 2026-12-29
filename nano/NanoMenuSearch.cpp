// NanoMenuSearch.cpp - global search (Select on the home XMB). Opens the on-screen
// keyboard for a query, then shows a categorized results overlay spanning every XMB
// section (Games, Music, Photos, Videos). Activating a result hands off to that
// section's existing launch / open path. Lazy by construction: nothing is built until
// the user runs a search, and gsearchClose() frees the result list so an idle launcher
// holds no search state. Replaces the old (non-functional) Y-to-search.
#include "NanoMenu.h"
#include "NanoI18n.h"      // trDyn() runtime translation of hardcoded UI strings
#include "NanoBidi.h"
#include "NanoMenuPS3.h"
#include "NanoMenuUtils.h"   // setLaunchRomPath for the Applications launch
#include "NanoLaunchCommit.h"   // commitLaunch: the launch handshake's writes
#include "NanoDiscs.h"       // nanodiscs::pickerRowPitch: rows a fingertip tall
#include "NanoSearchMatch.h" // which names match, the best of them, a row's place in a list made again
#include "platform/seams/OverlayLayer.h"  // appBehind: whether the return place is another home's

#include <algorithm>
#include <string.h>
#include <linux/input.h>   // BTN_* for the touch button zones

#include <cutils/properties.h>
#include <utils/SystemClock.h>   // uptimeMillis (touch-launch fade stamp)

namespace android {

namespace {
// Sections 0-4 are the search results; 5 and 6 are the home view shown while the query is empty.
const char* kSectionName[7] = { "Games", "Music", "Photos", "Videos", "IPTV", "Recently Played", "Favorites" };
constexpr int kSecRecent = 5, kSecFavorite = 6;
// The kind of the "See more..." row (the sixth row of the home's Recently Played area): not a game, it
// opens the list of every recently played game. No PS3_* item kind is negative.
constexpr int kKindSeeMore = -7;
// What a Recently Played row opens: the game's path, or the app of an entry that has none.
template <class Entry>
std::string recentOpens(const Entry& r) { return r.romPath.empty() ? "app:" + r.launchPkg : r.romPath; }
// Where FILE is in a media list, -1 when it is not there.
template <class List>
int fileAt(const List& list, const std::string& file) {
    for (size_t i = 0; i < list.size(); i++) if (list[i].file == file) return (int)i;
    return -1;
}
// DSi-theme search list layout, in DS 256x192 units. Shared by renderGlobalSearch's DSi branch,
// gsearchTouch and gsearchTouchScroll so the drawn rows and the tap hit-test stay in lockstep. The
// list always scrolls from kNdsListTop (whole-row scroll via mGSearchScrollRow); item rows are glossy
// buttons, section headers are thin labels between them. A row is at least a fingertip tall
// (nanodiscs::pickerRowPitch, as the disc picker), so the pitch is worked out from the panel size.
constexpr float kNdsListTop = 30.0f, kNdsListBot = 166.0f;
constexpr float kNdsBx = 12.0f, kNdsBw = 230.0f;
constexpr float kNdsBarH = 23.0f;   // the header band is the search bar (tap it for the keyboard)
inline float ndsScaleFor(int w, int h) {
    float scale = (float)h / 192.0f;
    if (256.0f * scale > (float)w + 0.5f) scale = (float)w / 256.0f;
    return scale;
}
inline float ndsPitchFor(int w, int h) {
    const float scale = ndsScaleFor(w, h);
    if (scale < 1e-3f) return 21.0f;
    return std::max(21.0f, nanodiscs::pickerRowPitch(w, h) / scale);
}
inline float ndsBtnHFor(float pitch) { return pitch - 3.0f; }
inline int ndsFitRowsFor(int w, int h) { return (int)((kNdsListBot - kNdsListTop) / ndsPitchFor(w, h)); }
}

// Search: open the search view full screen with the search bar highlighted. The query starts EMPTY
// (item searchhome-4: the last query is no longer filled in), so the view shows the home: the five
// games played most recently (and "See more..."), then the favorites. No keyboard yet: A / Select / a tap on the bar opens it.
void NanoMenu::gsearchOpen() {
    if (minimaAppGridActive() && !ndsInModal()) { minimaAppGridOpenSearch(); return; }   // Minima Applications: its own search bar
    if (mLaunchPending) cancelPendingLaunch();   // a launch that waits would press A in the search
    overlayListsNow("the search");   // its home shows the favourites
    mGSearchQuery.clear();
    mGSearchBuiltQuery.clear();
    mGSearchOnBar = true;
    mGSearchAnim = 0.0f;
    mGSearchMore = false;   // always the home, never a left-over "See more..." list
    gsearchBuildHome();
    mGSearchActive = true;
    esdeApplySettingsTheme();   // opened over Game Options: the ES-DE home takes the Minima lend back for the search
    mDisplayDirty = true;
}

// The search bar was chosen (A on it, a tap on it): the keyboard, filled with what the bar holds.
// What is typed shows at once (gsearchSync follows the keyboard's text every frame); Enter moves
// onto the results, Back closes the keyboard and keeps the text.
void NanoMenu::gsearchOpenKeyboard() {
    if (!mGSearchActive || mOskActive) return;
    mGSearchOnBar = true;
    openOskForPassword("Search", [this](const std::string& v) {
        if (!mGSearchActive) return;
        if (v != mGSearchBuiltQuery) gsearchBuild(v);
        mGSearchOnBar = mGSearchHome || mGSearchResults.empty();   // Enter: on to the results
    });
    mOskPasswordMode = false;
    mOskPlaintext = true;
    mOskQuery = mGSearchQuery;
    mOsk.caret = (int)mOskQuery.size();
    // mGSearchBuiltQuery is left alone: text typed and closed with Back before the 200 ms debounce built
    // it differs from it, so gsearchSync (or Enter) builds it now instead of keeping the old list.
    mDisplayDirty = true;
}

void NanoMenu::gsearchClose() {
    // The view's own keyboard goes with it (the view can be closed from elsewhere while it is open).
    if (mOskActive && !mOsk.closing && !mOskOverApp && mOskPasswordPrompt == "Search") {
        mOskPasswordCallback = nullptr;
        if (mOsk.miniOpen) closeOsk();   // an accent popup closes first, then the keyboard
        closeOsk();
    }
    mGSearchActive = false;
    mGSearchHome = false;
    mGSearchMore = false;
    mGSearchOnBar = true;
    mGSearchStale = false;
    mGSearchQuery.clear();
    mGSearchPendingQuery.clear();
    mGSearchBuiltQuery.clear();
    mGSearchResults.clear();
    mGSearchResults.shrink_to_fit();   // release the backing store (no idle cost)
    mGSearchRows.clear(); mGSearchRows.shrink_to_fit();
    mGSearchRowOf.clear(); mGSearchRowOf.shrink_to_fit();
    mGSearchSel = 0;
    mGSearchScrollRow = 0;
    mGSearchAnim = 0.0f;
    esdeApplySettingsTheme();   // back to Game Options behind it: the Minima lend returns
}

// Once a frame while the view is up (renderGlobalSearch calls it). While the search keyboard is open the
// results follow what is typed: the first character clears the home and shows the results, deleting back
// to nothing shows the home again. When what the list was made from changed under it (a scan found or lost
// a game, a favorite toggled, the media or the channels read), it is made again. Idle cost: a string
// compare, and the signature twice a second.
void NanoMenu::gsearchSync() {
    if (!mGSearchActive) return;
    const int64_t nowMs = (int64_t)uptimeMillis();
    const bool typing = mOskActive && !mOsk.closing && mOskPasswordPrompt == "Search";
    if (typing && mGSearchQuery != mOskQuery) mGSearchQuery = mOskQuery;   // the bar shows the text right away
    if (typing && mOskQuery != mGSearchBuiltQuery) {
        // Typing is debounced: the results are built once the text has sat still for 200 ms, so a
        // burst of keys costs one search, not one per key. Emptying the bar shows the home at once
        // (that is cheap and it is what the user expects to see).
        bool blank = true;
        for (char c : mOskQuery) if (c != ' ' && c != '	') { blank = false; break; }
        if (mOskQuery != mGSearchPendingQuery) { mGSearchPendingQuery = mOskQuery; mGSearchPendingAtMs = nowMs; }
        if (blank || nowMs - mGSearchPendingAtMs >= 200) gsearchBuild(mOskQuery);
        else mDisplayDirty = true;   // come back in a frame to check the clock
        return;
    }
    // Text typed and closed with Back before the debounce built it (the keyboard's Back runs no callback):
    // the list follows the bar now, so what is on screen is what the bar says (review51).
    if (!typing && mGSearchQuery != mGSearchBuiltQuery) {
        gsearchBuild(mGSearchQuery);
        return;
    }
    if (mStreamLists.load() != mGSearchStreamLists) mGSearchStale = true;
    if (mGSearchStale) mDisplayDirty = true;   // drawn until it is made again
    // At most twice a second, and not under a finger: the row it pressed is the one it opens.
    if (mTouchDown || nowMs - mGSearchHomeBuiltMs < 500) return;
    mGSearchHomeBuiltMs = nowMs;
    if (mGSearchStale || gsearchHomeSignature() != mGSearchHomeSig) gsearchRefresh();
}

// What the lists are made from, as one number: the recents and the favorites in their order, and each
// system's name, whether it is shown and how many games it has. A game that moved or was renamed is told by
// gamesMoved, the media lists by gsearchLibraryChanged.
size_t NanoMenu::gsearchHomeSignature() const {
    const std::hash<std::string> of{};
    size_t h = mXmbRecent.size() * 1000003u + mXmbFavorites.size();
    for (const auto& r : mXmbRecent) h = (h * 31u + of(r.romPath)) * 31u + of(r.displayName);
    for (const auto& f : mXmbFavorites) h = h * 31u + of(f);
    for (const auto& s : mXmbSystems)
        h = ((h * 31u + of(s.id)) * 31u + of(s.name)) * 31u + s.roms.size() * 2u + (s.enabled ? 1u : 0u);
    return h * 31u + mAppEntries.size();
}

// The list on screen is being made from what there is now.
void NanoMenu::gsearchMarkBuilt() {
    mGSearchHomeBuiltMs = (int64_t)uptimeMillis();
    mGSearchHomeSig = gsearchHomeSignature();
    mGSearchStreamLists = mStreamLists.load();
    mGSearchStale = false;
}

// The same list made again under the user's hands: the bar or the list keeps the focus, the highlight stays
// on what its row opens (the nearest row when that is gone), and the scroll stays.
void NanoMenu::gsearchRefresh() {
    const int place = mGSearchSel, scroll = mGSearchScrollRow;
    GSearchResult was;
    const bool had = place >= 0 && place < (int)mGSearchResults.size();
    if (had) was = mGSearchResults[place];
    if (mGSearchHome) gsearchBuildHome();
    else gsearchBuild(std::string(mGSearchBuiltQuery));
    mGSearchScrollRow = scroll;   // the render clamps it to the new length
    if (had) mGSearchSel = nanosearchmatch::samePlace(mGSearchResults, was, place);
    if (mGSearchResults.empty()) mGSearchOnBar = true;
}

// The home view (item searchhome): "Recently Played" = the games played most recently (five, newest
// first, a game whose file is gone left out) with a sixth "See more..." row when there are more, then
// "Favorites" = the favorites, alphabetical by name. With mGSearchMore set the list is instead the "See more..."
// list: every recently played game, newest first, no Favorites. The choosing is NanoSearchHome.h
// (host-tested); this converts the lists and makes the rows. A recent opens as a PS3_RECENT row and a
// favorite as a PS3_ROM row, so gsearchActivate launches them exactly as it launches a search hit (the
// return-to-the-game's-list note, the disc picker for an m3u). The "See more..." row is kKindSeeMore.
void NanoMenu::gsearchBuildHome() {
    gsearchMarkBuilt();
    mGSearchResults.clear();
    mGSearchSel = 0;
    mGSearchScrollRow = 0;
    mGSearchHome = true;

    std::vector<nanosearchhome::Recent> rec;
    rec.reserve(mXmbRecent.size());
    for (const XmbRecentEntry& r : mXmbRecent) {
        nanosearchhome::Recent x;
        if (r.romPath.empty()) { x.key = "app:" + r.launchPkg; x.exists = false; }   // a standalone app is not a game: left out
        else { x.key = hiddenKey(r.romPath); x.exists = romFileExists(r.romPath); }
        rec.push_back(std::move(x));
    }
    std::vector<nanosearchhome::Fav> fav;
    fav.reserve(mXmbFavorites.size());
    const std::vector<nanoreturnplace::Place> favAt = collectionResolveRoms(mXmbFavorites);   // as the Favorites page finds them
    auto favName = [&](size_t i) {   // what the row shows, and what the section is sorted by
        const std::vector<std::string>& names = mXmbSystems[favAt[i].sys].displayNames;
        return favAt[i].game < (int)names.size() ? names[favAt[i].game] : mXmbFavorites[i];
    };
    for (size_t i = 0; i < mXmbFavorites.size(); i++) {
        nanosearchhome::Fav x;
        x.key = hiddenKey(mXmbFavorites[i]);
        x.resolved = favAt[i].kind != nanoreturnplace::Kind::None;
        if (x.resolved) x.name = favName(i);
        fav.push_back(std::move(x));
    }

    // The "See more..." list has no Favorites and no "See more..." row: a plain list of every recent game.
    const std::vector<nanosearchhome::Row> homeRows = mGSearchMore ? nanosearchhome::buildAllRecents(rec)
                                                                  : nanosearchhome::build(rec, fav);
    for (const nanosearchhome::Row& row : homeRows) {
        GSearchResult gr;
        if (row.section == nanosearchhome::Section::SeeMore) {
            gr.section = kSecRecent; gr.kind = kKindSeeMore;
            gr.label = trDyn("See more...");   // no sub text: the row is an action, not a game
        } else if (row.section == nanosearchhome::Section::Recent) {
            const XmbRecentEntry& r = mXmbRecent[row.src];
            gr.section = kSecRecent; gr.label = r.displayName; gr.kind = PS3_RECENT; gr.payload = recentOpens(r);
            gr.sub = r.systemName;
            for (const XmbSystem& sys : mXmbSystems) {   // the system's full name, as buildRecentSubmenu finds its icon
                if (sys.shortname == r.systemName || (!r.romDir.empty() && sys.romDir == r.romDir)) { gr.sub = sys.name; break; }
            }
        } else {
            const XmbSystem& sys = mXmbSystems[favAt[row.src].sys];
            gr.section = kSecFavorite; gr.kind = PS3_ROM; gr.sysId = sys.id; gr.payload = sys.roms[favAt[row.src].game];
            gr.label = favName(row.src);
            gr.sub = sys.name;
        }
        mGSearchResults.push_back(std::move(gr));
    }
    gsearchRebuildRows();
    mDisplayDirty = true;
}

// Run the search across every section. Each section is lazily ensured-loaded first so
// the libraries are parsed on demand (the same as visiting the section). Results are
// grouped by section and sorted ALPHABETICALLY by label within a section (owner, 2026-12-10: only the
// Recently Played lists are by time). The old "Recently Played" hits are plain games here: they sit among the
// others by name, never first. An empty query is not a search: it is the home (gsearchBuildHome).
// Every match of a section is found first, and the best are kept (NanoSearchMatch.h): with a cap reached in
// library order a common word filled it from the first systems, and the games of systems added later never
// showed (reported 2026-09-29). Rows are made for those only: a letter matches most of a library.
void NanoMenu::gsearchBuild(const std::string& q) {
    const bool again = q == mGSearchBuiltQuery;   // the same list made again: its workers have been asked
    mGSearchQuery = q;
    mGSearchBuiltQuery = q;
    mGSearchResults.clear();
    mGSearchSel = 0;
    mGSearchScrollRow = 0;
    nanosearchmatch::Query query(q);
    if (query.empty()) {
        gsearchBuildHome();
        if (!mGSearchActive) { mGSearchActive = true; mGSearchAnim = 0.0f; }
        return;
    }
    mGSearchHome = false;
    mGSearchMore = false;   // typing anything clears both home areas, the "See more..." list too
    mGSearchCut = false;
    gsearchMarkBuilt();

    const size_t kMaxPerSection = 80, kMaxGames = 250;   // the list scrolls
    using nanosearchmatch::Hit;
    std::vector<Hit> hits;
    auto look = [&](const std::string& name, int list, size_t at) {
        const nanosearchmatch::Rank rank = query.rank(name);
        if (rank != nanosearchmatch::kNone) hits.push_back({rank, &name, list, (int)at});
    };
    auto best = [&](size_t cap) { if (nanosearchmatch::keepBest(&hits, cap)) mGSearchCut = true; };

    // --- Games: recents, ROMs per system, installed apps (collected in that order, shown alphabetically) ---
    constexpr int kRecents = -1, kApps = -2;
    for (size_t i = 0; i < mXmbRecent.size(); i++) look(mXmbRecent[i].displayName, kRecents, i);
    for (size_t s = 0; s < mXmbSystems.size(); s++) {
        const XmbSystem& sys = mXmbSystems[s];
        if (!sys.enabled) continue;
        for (size_t i = 0; i < sys.displayNames.size() && i < sys.roms.size(); i++) look(sys.displayNames[i], (int)s, i);
    }
    for (size_t i = 0; i < mAppEntries.size(); i++) look(mAppEntries[i].label, kApps, i);
    best(kMaxGames);
    for (const Hit& h : hits) {
        GSearchResult gr; gr.section = 0; gr.label = *h.name;
        if (h.list == kRecents) {
            gr.sub = trDyn("Recently Played"); gr.kind = PS3_RECENT; gr.payload = recentOpens(mXmbRecent[h.at]);
        } else if (h.list == kApps) {
            gr.sub = trDyn("Application"); gr.kind = PS3_APP; gr.payload = mAppEntries[h.at].packageName;
        } else {
            const XmbSystem& sys = mXmbSystems[h.list];
            gr.sub = sys.name; gr.kind = PS3_ROM; gr.sysId = sys.id; gr.payload = sys.roms[h.at];
        }
        mGSearchResults.push_back(std::move(gr));
    }

    // --- Music: tracks (title / artist / album) ----------------------------
    musicEnsureLoaded();
    hits.clear();
    for (size_t i = 0; i < mMusicTracks.size(); i++) {
        const MusicTrack& t = mMusicTracks[i];
        const nanosearchmatch::Rank rank = query.rankAny({&t.title, &t.artist, &t.album});
        if (rank != nanosearchmatch::kNone) hits.push_back({rank, t.title.empty() ? &t.album : &t.title, 0, (int)i});
    }
    best(kMaxPerSection);
    for (const Hit& h : hits) {
        const MusicTrack& t = mMusicTracks[h.at];
        GSearchResult gr; gr.section = 1; gr.label = *h.name;
        gr.sub = t.artist.empty() ? t.album : (t.artist + "  -  " + t.album);
        gr.kind = PS3_MUSIC_TRACK; gr.payload = t.file;
        mGSearchResults.push_back(std::move(gr));
    }

    // --- Photos: by name ---------------------------------------------------
    photoEnsureLoaded();
    hits.clear();
    for (size_t i = 0; i < mPhotos.size(); i++) look(mPhotos[i].name, 0, i);
    best(kMaxPerSection);
    for (const Hit& h : hits) {
        GSearchResult gr; gr.section = 2; gr.label = *h.name;
        gr.sub = mPhotos[h.at].date; gr.kind = PS3_PHOTO; gr.payload = mPhotos[h.at].file;
        mGSearchResults.push_back(std::move(gr));
    }

    // --- Videos: by name ---------------------------------------------------
    videoEnsureLoaded();
    hits.clear();
    for (size_t i = 0; i < mVideos.size(); i++) look(mVideos[i].name, 0, i);
    best(kMaxPerSection);
    for (const Hit& h : hits) {
        const VideoItem& v = mVideos[h.at];
        GSearchResult gr; gr.section = 3; gr.label = v.name;
        char sub[64];
        if (v.w > 0 && v.h > 0)
            snprintf(sub, sizeof(sub), "%s  %dx%d", v.vcodec.c_str(), v.w, v.h);
        else snprintf(sub, sizeof(sub), "%s", v.vcodec.c_str());
        gr.sub = sub; gr.kind = PS3_VIDEO_FILE; gr.payload = v.file;
        mGSearchResults.push_back(std::move(gr));
    }

    // --- IPTV: live channels by name, and Internet Radio's stations (under the Music section). The first
    // search has them read by a worker; the list is made again when they are there (mStreamLists) ---
    if (property_get_bool("persist.gammaos.nano.iptv", true)) {
        if (!again) iptvFetchAsync();
        std::lock_guard<std::mutex> lk(mIptvMutex);
        hits.clear();
        for (size_t i = 0; i < mIptvChannels.size(); i++) look(mIptvChannels[i].name, 0, i);
        best(kMaxPerSection);
        for (const Hit& h : hits) {
            GSearchResult gr; gr.section = 4; gr.label = *h.name;
            gr.sub = trDyn("IPTV"); gr.kind = PS3_IPTV_CHANNEL; gr.payload = mIptvChannels[h.at].url;
            mGSearchResults.push_back(std::move(gr));
        }
    }
    if (property_get_bool("persist.gammaos.nano.radio", true)) {
        if (!again) radioFetchAsync();
        std::lock_guard<std::mutex> lk(mRadioMutex);
        hits.clear();
        for (size_t i = 0; i < mRadioStations.size(); i++) look(mRadioStations[i].name, 0, i);
        best(kMaxPerSection);
        for (const Hit& h : hits) {
            GSearchResult gr; gr.section = 1; gr.label = *h.name;
            gr.sub = trDyn("Internet Radio"); gr.kind = PS3_RADIO_STATION; gr.payload = mRadioStations[h.at].url;
            mGSearchResults.push_back(std::move(gr));
        }
    }

    // Stable order: by section, then label alphabetically (case-insensitive, locale-independent:
    // nanosearchhome::compareNames). std::stable_sort keeps the within-section discovery order for equal
    // labels.
    std::stable_sort(mGSearchResults.begin(), mGSearchResults.end(),
        [](const GSearchResult& a, const GSearchResult& b) {
            if (a.section != b.section) return a.section < b.section;
            return nanosearchhome::compareNames(a.label, b.label) < 0;
        });

    gsearchRebuildRows();
    if (!mGSearchActive) { mGSearchActive = true; mGSearchAnim = 0.0f; }   // typing into an open view must not restart its fade-in
}

// The games, or the music, photo or video list, changed: the open list is made again (gsearchSync).
void NanoMenu::gsearchLibraryChanged() {
    if (!mGSearchActive) return;
    mGSearchStale = true;
    mDisplayDirty = true;
}

// The visual rows, built once when the list is (not per frame): one header row before each section's
// first result, then a row per result. Drawing, scrolling and the touch hit-test all read this.
void NanoMenu::gsearchRebuildRows() {
    mGSearchRows.clear();
    mGSearchRowOf.assign(mGSearchResults.size(), 0);
    mGSearchRows.reserve(mGSearchResults.size() + 8);
    int prevSection = -1;
    for (int k = 0; k < (int)mGSearchResults.size(); k++) {
        if (mGSearchResults[k].section != prevSection) {
            prevSection = mGSearchResults[k].section;
            mGSearchRows.push_back(-(prevSection + 1));
        }
        mGSearchRowOf[k] = (int)mGSearchRows.size();
        mGSearchRows.push_back(k);
    }
}

// Visual row of a result (each section is preceded by one header row).
int NanoMenu::gsearchVisRow(int resultIdx) const {
    if (resultIdx >= 0 && resultIdx < (int)mGSearchRowOf.size()) return mGSearchRowOf[resultIdx];
    return (int)mGSearchRows.size();
}

// Total visual rows = one header per section + one row per result.
int NanoMenu::gsearchTotalVisRows() const { return (int)mGSearchRows.size(); }

// Inverse of gsearchVisRow: the result index at visual row `target`, or -1 if that row is a
// section header or out of range.
int NanoMenu::gsearchResultAtVisRow(int target) const {
    if (target < 0 || target >= (int)mGSearchRows.size()) return -1;
    return mGSearchRows[target] >= 0 ? mGSearchRows[target] : -1;
}

// Back (and a swipe right in Minima, the DSi "Back" button). From the "See more..." list it goes back to the
// home with the cursor on the "See more..." row (owner, 2026-12-10); from anywhere else it closes the view.
// The view itself is the same in every theme, so is this.
void NanoMenu::gsearchBack() {
    if (mGSearchActive && mGSearchHome && mGSearchMore) {
        mGSearchMore = false;
        mGSearchOnBar = false;
        gsearchBuildHome();
        for (int i = 0; i < (int)mGSearchResults.size(); i++)
            if (mGSearchResults[i].kind == kKindSeeMore) { mGSearchSel = i; break; }
        mDisplayDirty = true;
        return;
    }
    gsearchClose();
}

// Up / Down. The search bar is above the list: Down from it enters the list at the first row, Up from the
// first row returns to it (item searchhome-5).
void NanoMenu::gsearchMove(int dir) {
    int n = (int)mGSearchResults.size();
    if (mGSearchOnBar) {
        if (dir > 0 && n > 0) {
            mGSearchOnBar = false; mGSearchSel = 0;
            if (mNdsTheme) {   // DSi keeps the touch-scrolled view: enter at the first row on screen, not the top
                for (int vr = mGSearchScrollRow; vr < (int)mGSearchRows.size(); vr++) {
                    const int ri = gsearchResultAtVisRow(vr);
                    if (ri >= 0) { mGSearchSel = ri; break; }
                }
            }
        }
        return;
    }
    if (n == 0) { mGSearchOnBar = true; return; }
    if (dir < 0 && mGSearchSel <= 0) { mGSearchOnBar = true; return; }
    mGSearchSel += dir;
    if (mGSearchSel < 0) mGSearchSel = 0;
    if (mGSearchSel >= n) mGSearchSel = n - 1;
}

// Activate the selected result via the owning section's existing path.
// Opened from a game's options: they stay behind the keyboard and the results until one opens.
void NanoMenu::gsearchLeaveGameOptions() {
    if (!mPs3Stack.empty() && isGameOptionsLevel(mPs3Stack.front())) {
        mPs3Stack.clear();
        // The ES-DE home wore the Minima theme for those levels: it is the ES-DE home again at once, not a
        // frame later, so the launch that follows places the menu (and saves the return) as the ES-DE home.
        esdeApplySettingsTheme();
    }
}

void NanoMenu::gsearchActivate() {
    if (mGSearchSel < 0 || mGSearchSel >= (int)mGSearchResults.size()) return;
    const GSearchResult r = mGSearchResults[mGSearchSel];   // copy: gsearchClose clears the vector
    if (r.kind == kKindSeeMore) {   // "See more..." (pad A / Select, a tap): the list of every recent game
        mGSearchMore = true;
        mGSearchOnBar = false;
        gsearchBuildHome();   // the cursor starts on the newest game
        mDisplayDirty = true;
        return;
    }
    gsearchStart(r);
}

// Starts or opens what a row names, looked up now: the lists may have changed since the row was made, or
// while the launch waited. When it is not there any more nothing else is started: a message says so.
void NanoMenu::gsearchStart(const GSearchResult& r) {
    int sys = -1, at = 0;   // an app and a stream need no looking up
    switch (r.kind) {
        case PS3_RECENT:
            at = -1;
            for (size_t i = 0; i < mXmbRecent.size() && at < 0; i++) if (recentOpens(mXmbRecent[i]) == r.payload) at = (int)i;
            break;
        case PS3_ROM: {
            const nanoreturnplace::Place p = nanoreturnplace::resolve(
                    mXmbSystems, r.sysId, r.payload, [](const std::string& a, const std::string& b) { return sameFile(a, b); });
            const bool there = p.kind == nanoreturnplace::Kind::Exact || p.kind == nanoreturnplace::Kind::SameFile;
            sys = p.sys; at = there ? p.game : -1;
            break;
        }
        case PS3_MUSIC_TRACK: at = fileAt(mMusicTracks, r.payload); break;
        case PS3_VIDEO_FILE:  at = fileAt(mVideos, r.payload); break;
        case PS3_PHOTO:       at = fileAt(mPhotos, r.payload); break;
        default: break;
    }
    if (at < 0) {
        gsearchLibraryChanged();
        showRomMissingMsg(r.label);
        return;
    }
    switch (r.kind) {
        case PS3_RECENT: {
            gsearchClose(); gsearchLeaveGameOptions();
            mXmbSystemIndex = -1; mXmbGameIndex = at; mSearchActive = false;
            // Item searchret: this launch came from the search, so the menu returns to the game's own list.
            mLaunchSearchRom = mXmbRecent[at].romPath;
            if (mOverlayMode) overlayLaunchGame(); else launchXmbGame();
            searchLaunchNoteSettle();
            gsearchKeepWaiting(r);
            return;
        }
        case PS3_ROM: {
            gsearchClose(); gsearchLeaveGameOptions();
            mXmbSystemIndex = sys; mXmbGameIndex = at; mSearchActive = false;
            mLaunchSearchRom = mXmbSystems[sys].roms[at];
            if (mOverlayMode) overlayLaunchGame(); else launchXmbGame();
            searchLaunchNoteSettle();
            gsearchKeepWaiting(r);
            return;
        }
        case PS3_APP: {
            if (r.payload.empty()) return;
            gsearchClose(); gsearchLeaveGameOptions();
            if (panelLaunch(r.payload)) {}   // dual screen: on the Cube's screen
            else if (mOverlayMode) overlayLaunchPackage(r.payload);
            else launchInstalledApp(r.payload, true);   // as from Applications: an app in plainAppComponent (Flycast) by its component
            gsearchKeepWaiting(r);
            return;
        }
        case PS3_MUSIC_TRACK: {
            gsearchClose(); gsearchLeaveGameOptions();
            std::vector<Ps3Item> list;
            Ps3Item it; it.kind = PS3_MUSIC_TRACK; it.a = at; list.push_back(it);
            openMusicPlayer(list, 0);
            return;
        }
        case PS3_VIDEO_FILE: {
            gsearchClose(); gsearchLeaveGameOptions();
            std::vector<Ps3Item> list;
            Ps3Item it; it.kind = PS3_VIDEO_FILE; it.a = at; list.push_back(it);
            openVideoPlayer(list, 0);
            return;
        }
        case PS3_PHOTO: {
            gsearchClose(); gsearchLeaveGameOptions();
            std::vector<int> list; list.push_back(at);
            openPhotoViewer(list, 0);
            return;
        }
        case PS3_IPTV_CHANNEL: {
            gsearchClose(); gsearchLeaveGameOptions();
            std::vector<VidStreamRef> q;
            VidStreamRef s; s.name = r.label; s.url = r.payload; q.push_back(s);
            openIptvStream(q, 0);
            return;
        }
        case PS3_RADIO_STATION: {
            gsearchClose(); gsearchLeaveGameOptions();
            std::vector<Ps3Item> list;
            Ps3Item it; it.kind = PS3_RADIO_STATION; it.label = r.label; it.payloadStr = r.payload;
            list.push_back(it);
            openRadioStation(list, 0);
            return;
        }
        default: return;
    }
}

// A launch that has to wait ("Your game will launch shortly") is run again by the main loop, which presses A
// on the menu. The search is closed by then and the menu is on something else, so the row waits by itself.
void NanoMenu::gsearchKeepWaiting(const GSearchResult& r) {
    if (!mLaunchPending || !mDiscLaunch.rom.empty()) return;   // started, refused, or the disc chooser's answer waits
    mGSearchWaiting = r;
    mGSearchWaits = true;
}

void NanoMenu::gsearchStartWaiting() {
    mGSearchWaits = false;
    const GSearchResult r = mGSearchWaiting;   // a copy: it may have to wait again
    gsearchStart(r);
}

// "12 results", "250+ results" when only the best are listed.
std::string NanoMenu::gsearchCountText() const {
    const size_t n = mGSearchResults.size();
    return std::to_string(n) + (mGSearchCut ? "+ " : " ") + (n == 1 ? trDyn("result") : trDyn("results"));
}

// Full-screen search view (item searchhome): a dark scrim over the live wave, the search bar at the top
// (highlighted while it has the focus), then the list below it: the home (Recently Played, then
// Favorites) while the query is empty, the categorized results once something is typed. The selected row
// is highlighted and the list scrolls when it overflows. Rows are at least a fingertip tall
// (nanodiscs::pickerRowPitch, as the disc picker). Everything the list draws comes from the rows built
// once in gsearchBuild / gsearchBuildHome; nothing is rebuilt here.
void NanoMenu::renderGlobalSearch() {
    gsearchSync();   // follow the keyboard's text; make a list whose games or files changed again
    int W = mWidth, H = mHeight;
    float dt = mFrameDt; if (dt < 0.0f) dt = 0.0f; if (dt > 0.1f) dt = 0.1f;
    mGSearchAnim += (1.0f - mGSearchAnim) * (1.0f - expf(-13.0f * dt));
    if (mGSearchAnim > 0.999f) mGSearchAnim = 1.0f;
    float a = mGSearchAnim;
    float slide = (1.0f - a) * 24.0f;
    float ts = fmaxf(1.0f, (float)H / 768.0f);
    const bool onBar = mGSearchOnBar;
    const bool blink = fmodf(mEffectTime, 1.0f) < 0.6f;   // the bar's caret while the keyboard is open
    const bool barPlaceholder = mGSearchQuery.empty();
    std::string barText = barPlaceholder ? std::string(trDyn("Search")) : mGSearchQuery;
    if (mOskActive && !mOsk.closing && blink && !barPlaceholder) barText += "|";

    // Minima theme: a flat black list in the Minima language - the search bar (a capsule, the accent ring
    // while it has the focus), then each hit as a white row (selected in a white capsule) with its
    // section/sub in the accent on the right. The home view adds a small accent header per section.
    // Nav stays on the shared gsearch* handlers (mGSearchSel).
    if (mMinimaTheme) {
        setUiBlend();
        const int prevOutline = mTextOutlineMode; mTextOutlineMode = 2;
        const float kF = 16.0f;
        float ar, ag, ab; minimaAccent(ar, ag, ab);
        const float rw = (float)W, rh = (float)H;
        const float sc = fminf(rw, rh) / 336.0f;   // the short edge, as the Minima list
        const float pad = 10.0f * sc, btnPad = 12.0f * sc;
        const float rowH = fmaxf(30.0f * sc, nanodiscs::pickerRowPitch(W, H));   // a fingertip tall
        drawQuad(0.0f, 0.0f, rw, rh, 0.0f, 0.0f, 0.0f, 0.96f * a);
        // Touch: the results cover the home; a swipe right closes them (or leaves "See more..."), as Back does.
        const bool touchRes = mRenderingPanel == 0 && mGSearchActive && !mOskActive && !(mLaunchFadeStart > 0 && !mOverlayMode);
        if (touchRes) {
            mTouch.block({0.0f, 0.0f, rw, rh});
            mTouch.swipe({0.0f, 0.0f, rw, rh}, [this](int axis, int dir) {
                if (axis == TouchZones::kAcross && dir > 0 && mGSearchActive) { gsearchBack(); mDisplayDirty = true; }
            });
        }
        // The search bar.
        const float barY = pad, barH = rowH, barW = rw - 2.0f * pad, ring = fmaxf(1.5f, 2.0f * sc);
        drawRoundedRect(pad + slide, barY, barW, barH, barH * 0.5f,
                        onBar ? ar : 0.30f, onBar ? ag : 0.30f, onBar ? ab : 0.33f, a);
        drawRoundedRect(pad + slide + ring, barY + ring, barW - 2.0f * ring, barH - 2.0f * ring, (barH - 2.0f * ring) * 0.5f, 0.06f, 0.06f, 0.07f, a);
        if (touchRes)
            mTouch.tap({pad + slide, barY, barW, barH}, [this]() { gsearchOpenKeyboard(); mDisplayDirty = true; });
        int nres = (int)mGSearchResults.size();
        float cntW = 0.0f;
        if (!mGSearchHome && !barPlaceholder) {
            const std::string c = gsearchCountText();
            float cfs = (13.0f * sc) / kF; cntW = measureText(c.c_str(), cfs);
            drawText(c.c_str(), rw - pad - btnPad - cntW, barY + (barH - 13.0f * sc) * 0.5f, cfs, 0.6f, 0.6f, 0.65f, a);
            cntW += 10.0f * sc;
        }
        { float fs = (18.0f * sc) / kF, tw = measureText(barText.c_str(), fs);
          const float maxW = barW - 2.0f * btnPad - cntW;
          if (tw > maxW && maxW > 1.0f) fs *= maxW / tw;
          if (barPlaceholder) drawText(barText.c_str(), pad + btnPad + slide, barY + (barH - 18.0f * sc) * 0.5f, fs, 0.5f, 0.5f, 0.55f, a);
          else drawText(barText.c_str(), pad + btnPad + slide, barY + (barH - 18.0f * sc) * 0.5f, fs, ar, ag, ab, a); }
        const float listTop = barY + barH + pad * 0.8f, listBot = rh - pad;
        if (nres == 0) {
            if (!mGSearchHome) {
                const std::string msg = std::string(trDyn("No results for")) + " \"" + mGSearchQuery + "\"";
                float fs = (15.0f * sc) / kF, mw = measureText(msg.c_str(), fs);
                if (mw > rw * 0.9f && mw > 1.0f) { fs *= rw * 0.9f / mw; mw = measureText(msg.c_str(), fs); }
                drawText(msg.c_str(), rw * 0.5f - mw * 0.5f, rh * 0.5f, fs, 0.6f, 0.6f, 0.6f, a);
            }
        } else {
            // The home shows its section headers; ordinary results are as they always were here (rows only).
            const bool hdrs = mGSearchHome;
            const int nrows = hdrs ? (int)mGSearchRows.size() : nres;
            int sel = mGSearchSel; if (sel < 0) sel = 0; if (sel >= nres) sel = nres - 1;
            int visRows = (int)fmaxf(1.0f, floorf((listBot - listTop) / rowH));
            int selRow = hdrs ? mGSearchRowOf[sel] : sel;
            int top = onBar ? 0 : selRow - visRows / 2;
            if (top > nrows - visRows) top = nrows - visRows;
            if (top < 0) top = 0;
            const float fsR = (16.0f * sc) / kF;
            if (touchRes)   // a drag moves the selection a row per row; a row's tap opens that result
                mTouch.scroll({0.0f, listTop, rw, (float)visRows * rowH}, TouchZones::kUpDown, rowH, [this, nres](int dir) {
                    if (!mGSearchActive || (int)mGSearchResults.size() != nres || mGSearchSel + dir < 0 || mGSearchSel + dir >= nres) return false;
                    gsearchMove(dir);
                    mDisplayDirty = true;
                    return true;
                });
            for (int rr = top; rr < nrows && rr < top + visRows; rr++) {
                const int i = hdrs ? mGSearchRows[rr] : rr;
                float rowY = listTop + (float)(rr - top) * rowH + slide;
                if (i < 0) {   // a section header of the home view
                    const int sec = -i - 1;
                    drawText(trDyn(kSectionName[(sec >= 0 && sec < 7) ? sec : 0]), pad + btnPad + slide,
                             rowY + (rowH - 14.0f * sc) * 0.5f, (14.0f * sc) / kF, ar, ag, ab, 0.9f * a);
                    continue;
                }
                const auto& r = mGSearchResults[i];
                if (touchRes)
                    mTouch.tap({pad + slide, rowY, rw - 2.0f * pad, rowH}, [this, i, nres]() {
                        if (!mGSearchActive || (int)mGSearchResults.size() != nres) return;
                        mGSearchOnBar = false;
                        mGSearchSel = i;
                        gsearchActivate();
                        mDisplayDirty = true;
                    });
                float ty = rowY + (rowH - 16.0f * sc) * 0.5f;
                std::string subv = r.kind == kKindSeeMore ? std::string()   // an action row: no text on the right
                                 : r.sub.empty() ? std::string(trDyn(kSectionName[(r.section >= 0 && r.section < 7) ? r.section : 0]))
                                                 : r.sub;
                float subFs = fsR * 0.8f, subW = measureText(subv.c_str(), subFs);
                const std::string& lbl = r.label;
                float fs = fsR, tw = measureText(lbl.c_str(), fs);
                const nanosearchmatch::Fit fit = nanosearchmatch::fitRow(rw - 2.0f * pad - btnPad * 2.0f, 14.0f * sc, tw, subW);
                if (fit.sub < 1.0f) { subFs *= fit.sub; subW = measureText(subv.c_str(), subFs); }
                if (fit.name < 1.0f) { fs *= fit.name; tw = measureText(lbl.c_str(), fs); }
                if (i == sel && !onBar) {
                    float pillH = rowH * 0.86f, pillW = fminf(tw + btnPad * 2.0f, rw - 2.0f * pad);
                    drawRoundedRect(pad + slide, rowY + rowH * 0.07f, pillW, pillH, pillH * 0.5f, 1.0f, 1.0f, 1.0f, a);
                    drawText(lbl.c_str(), pad + btnPad + slide, ty, fs, 0.0f, 0.0f, 0.0f, a);
                } else {
                    drawText(lbl.c_str(), pad + btnPad + slide, ty, fs, 1.0f, 1.0f, 1.0f, a);
                }
                if (!subv.empty()) drawText(subv.c_str(), rw - pad - subW, ty, subFs, ar, ag, ab, 0.85f * a);
            }
        }
        mTextOutlineMode = prevOutline;
        return;
    }

    // DSi theme: render the view as the DSi System-Settings-style dark glossy list on the bottom
    // screen (matching renderNdsPickerList / renderNdsSidePanel) instead of the XMB dark overlay, so
    // search fits the DSi look when that theme is selected. Header band = the search bar (a dark field,
    // a blue ring while it has the focus; tap it for the keyboard) with the result count; each
    // result is a glossy button (label left, section/subtitle right); section names are thin blue
    // dividers between them. Whole-row scroll via mGSearchScrollRow; tap handling is gsearchTouch.
    if (mNdsTheme) {
        setUiBlend();
        const float kFontH = 16.0f;                                   // DS glyph cell height (FONT_CHAR_H)
        const bool ndsPrevFont = mNdsFontPref; mNdsFontPref = true;
        const int  ndsPrevOutline = mTextOutlineMode; mTextOutlineMode = 2;   // DSi text is flat
        const float scale = ndsScaleFor(W, H);
        const float offY = ((float)H - 192.0f * scale) * 0.5f;
        const float cx = (float)W * 0.5f;
        auto Y = [&](float d){ return offY + d * scale; };
        auto S = [&](float v){ return v * scale; };
        auto X = [&](float d){ return cx + (d - 128.0f) * scale; };
        const float lh = fmaxf(1.0f, S(1.0f));
        const float pitch = ndsPitchFor(W, H), btnH = ndsBtnHFor(pitch);   // rows a fingertip tall
        const int nres = (int)mGSearchResults.size();

        // background: #383838 scanline field + darker #303030 header band (renderNdsPickerList parity)
        drawQuad(0, 0, (float)W, (float)H, 0.220f, 0.220f, 0.220f, 1.0f);
        for (float yy = 0; yy < (float)H; yy += S(2.0f)) drawQuad(0, yy, (float)W, lh, 0.255f, 0.255f, 0.255f, 1.0f);
        drawQuad(0, 0, (float)W, Y(kNdsBarH), 0.188f, 0.188f, 0.188f, 1.0f);
        for (float yy = 0; yy < Y(kNdsBarH); yy += S(2.0f)) drawQuad(0, yy, (float)W, lh, 0.220f, 0.220f, 0.220f, 1.0f);

        // header: the search bar (query or "Search", shrunk to fit) + result count (right, blue)
        { const float bx = X(6.0f), by = Y(3.0f), bw = X(250.0f) - X(6.0f), bh = Y(20.0f) - Y(3.0f), ring = fmaxf(1.0f, S(1.5f));
          if (onBar) drawRoundedRect(bx - ring, by - ring, bw + 2.0f * ring, bh + 2.0f * ring, S(5.0f), 0.45f, 0.70f, 1.0f, 1.0f);
          drawRoundedRect(bx, by, bw, bh, S(4.0f), 0.118f, 0.118f, 0.118f, 1.0f);
          float cntW = 0.0f;
          if (!mGSearchHome && !barPlaceholder) {
              const std::string c = gsearchCountText();
              float cfs = S(11.0f) / kFontH; cntW = measureText(c.c_str(), cfs);
              drawText(c.c_str(), X(246.0f) - cntW, Y(6.0f), cfs, 0.62f, 0.78f, 1.0f, 1.0f);
              cntW += S(6.0f);
          }
          float fs = S(13.0f) / kFontH;
          const float qmaxW = fmaxf(bw * 0.25f, bw - S(10.0f) - cntW), qw = measureText(barText.c_str(), fs);
          if (qw > qmaxW && qw > 1.0f) fs *= qmaxW / qw;
          if (barPlaceholder) drawText(barText.c_str(), X(10.0f), Y(5.0f), fs, 0.50f, 0.50f, 0.50f, 1.0f);
          else drawText(barText.c_str(), X(10.0f), Y(5.0f), fs, 0.984f, 0.984f, 0.984f, 1.0f); }
        for (float xx = X(2.0f); xx < X(254.0f); xx += S(4.0f)) drawQuad(xx, Y(kNdsBarH - 1.5f), fmaxf(1.0f, S(2.0f)), lh, 0.510f, 0.510f, 0.510f, 1.0f);
        // The view covers the home: a tap on the bar opens the keyboard, a drag scrolls the list, a tap on a
        // result opens it, Back and OK press their buttons.
        const bool tz = ndsZonesLive() && !mOskActive;
        if (tz) {
            mTouch.block({0.0f, 0.0f, (float)W, (float)H});
            mTouch.tap({0.0f, 0.0f, (float)W, Y(kNdsBarH)}, [this]() { gsearchOpenKeyboard(); mDisplayDirty = true; });
        }

        if (nres == 0) {
            if (!mGSearchHome) {
                const std::string msg = std::string(trDyn("No results for")) + " \"" + mGSearchQuery + "\"";
                float fs = S(13.0f) / kFontH, mw = measureText(msg.c_str(), fs);
                if (mw > S(236.0f) && mw > 1.0f) fs *= S(236.0f) / mw, mw = measureText(msg.c_str(), fs);
                drawText(msg.c_str(), cx - mw * 0.5f, Y(92.0f), fs, 0.70f, 0.70f, 0.70f, 1.0f);
            }
        } else {
            const int fitRows = ndsFitRowsFor(W, H);
            const int totalRows = gsearchTotalVisRows();
            // keep the selected item's visual row (and its section header) in view; whole-row scroll
            if (!onBar) {
                int selVis = gsearchVisRow(mGSearchSel);
                if (selVis < mGSearchScrollRow + 1) mGSearchScrollRow = selVis - 1;
                if (selVis > mGSearchScrollRow + fitRows - 1) mGSearchScrollRow = selVis - fitRows + 1;
            }
            int maxScroll = totalRows - fitRows; if (maxScroll < 0) maxScroll = 0;
            if (mGSearchScrollRow > maxScroll) mGSearchScrollRow = maxScroll;
            if (mGSearchScrollRow < 0) mGSearchScrollRow = 0;

            if (tz && maxScroll > 0)
                mTouch.scroll({X(kNdsBx), Y(kNdsListTop), S(kNdsBw), Y(kNdsListBot) - Y(kNdsListTop)}, TouchZones::kUpDown,
                              S(pitch), [this](int dir) { return gsearchTouchScroll(dir); });
            for (int vi = 0; vi < fitRows; vi++) {
                int rr = mGSearchScrollRow + vi;
                if (rr < 0 || rr >= totalRows) continue;
                float rowY = kNdsListTop + (float)vi * pitch;
                int ridx = gsearchResultAtVisRow(rr);
                if (ridx < 0) {                                        // a section header row
                    const int sec = -mGSearchRows[rr] - 1;
                    if (sec >= 0 && sec < 7) {
                        float fs = S(10.0f) / kFontH;
                        drawText(trDyn(kSectionName[sec]), X(kNdsBx + 2.0f), Y(rowY + (pitch - 4.0f) * 0.5f - 2.0f), fs, 0.55f, 0.75f, 1.0f, 1.0f);
                    }
                    drawQuad(X(kNdsBx), Y(rowY + pitch - 4.0f), S(kNdsBw), lh, 0.45f, 0.45f, 0.45f, 1.0f);
                    continue;
                }
                const GSearchResult& g = mGSearchResults[ridx];
                bool sel = (ridx == mGSearchSel) && !onBar;
                drawNdsGlossyBtn(X(kNdsBx), Y(rowY), S(kNdsBw), S(btnH), S(4.0f), sel);
                if (tz) mTouch.tap({X(kNdsBx), Y(rowY), S(kNdsBw), S(btnH)}, [this, ridx]() {
                    if (!mGSearchActive || mOskActive || ridx >= (int)mGSearchResults.size()) return;
                    mGSearchOnBar = false; mGSearchSel = ridx; gsearchActivate(); mDisplayDirty = true;
                });
                float ic = sel ? 1.0f : 0.157f;                        // white on blue sel / #282828 idle
                float subc = sel ? 0.85f : 0.42f;
                float sfs = S(10.0f) / kFontH;
                float subw = g.sub.empty() ? 0.0f : measureText(g.sub.c_str(), sfs);
                float fs = S(12.0f) / kFontH;
                const nanosearchmatch::Fit fit = nanosearchmatch::fitRow(S(kNdsBw - 16.0f), S(10.0f), measureText(g.label.c_str(), fs), subw);
                fs *= fit.name;
                if (fit.sub < 1.0f) { sfs *= fit.sub; subw = measureText(g.sub.c_str(), sfs); }
                const float textY = rowY + (btnH - 12.0f) * 0.5f;      // centred in the button
                drawText(g.label.c_str(), X(kNdsBx + 8.0f), Y(textY), fs, ic, ic, ic, 1.0f);
                if (subw > 0.0f)
                    drawText(g.sub.c_str(), X(kNdsBx + kNdsBw - 8.0f) - subw, Y(textY + 1.0f), sfs, subc, subc, subc, 1.0f);
            }
            // right-edge scrollbar when the list overflows (DSi track + thumb)
            if (totalRows > fitRows) {
                float trackH = S(kNdsListBot - kNdsListTop);
                drawQuad(X(250.0f), Y(kNdsListTop), S(6.0f), trackH, 0.125f, 0.125f, 0.125f, 1.0f);
                float thumbH = trackH * (float)fitRows / (float)totalRows;
                float thumbY = Y(kNdsListTop) + (trackH - thumbH) * ((float)mGSearchScrollRow / (float)(totalRows - fitRows));
                drawQuad(X(250.0f), thumbY, S(5.0f), thumbH, 0.827f, 0.827f, 0.827f, 1.0f);
            }
        }

        // bottom hint bar (Back / OK), identical to renderNdsPickerList. OK is A: on the bar it opens the keyboard.
        drawQuad(0, Y(171.0f), (float)W, lh, 0.443f, 0.443f, 0.443f, 1.0f);
        { const int NB = 14; float bandH = (Y(186.0f) - Y(172.0f)) / (float)NB;
          for (int b = 0; b < NB; b++) { float t = (float)b / (float)(NB - 1); float c = 0.349f * (1.0f - t) + 0.188f * t;
              drawQuad(0, Y(172.0f) + (float)b * bandH, (float)W, bandH + 0.6f, c, c, c, 1.0f); }
          drawQuad(0, Y(186.0f), (float)W, Y(192.0f) - Y(186.0f), 0.188f, 0.188f, 0.188f, 1.0f); }
        { float fs = S(11.0f) / kFontH;
          drawText(trDyn("Back"), X(8.0f), Y(176.0f), fs, 0.898f, 0.898f, 0.898f, 1.0f);
          if (nres > 0 || onBar) { float tw = measureText(trDyn("OK"), fs); drawText(trDyn("OK"), X(248.0f) - tw, Y(176.0f), fs, 0.898f, 0.898f, 0.898f, 1.0f);
              if (tz) touchButtonZone(BTN_SOUTH, {X(240.0f) - tw, Y(171.0f), X(256.0f) - X(240.0f) + tw, Y(192.0f) - Y(171.0f)}); }
          if (tz) {
              const float bw0 = measureText(trDyn("Back"), fs);
              touchButtonZone(BTN_EAST, {X(0.0f), Y(171.0f), X(8.0f) + bw0 + S(8.0f) - X(0.0f), Y(192.0f) - Y(171.0f)});
          } }

        mTextOutlineMode = ndsPrevOutline;
        mNdsFontPref = ndsPrevFont;
        mDisplayDirty = true;   // transient full-screen list: keep it painting while open
        return;
    }

    // XMB and ES-DE (ES-DE falls through to this too): the scrim, the title, the search bar (a ring in the
    // accent while it has the focus), then the list.
    drawQuad(0, 0, (float)W, (float)H, 0.04f, 0.05f, 0.06f, 0.90f * a);
    // Touch: the view covers the home; a tap on the bar opens the keyboard, a drag moves the selection a
    // row per row, a result's tap opens it, the hint bar presses its buttons.
    const bool tz = mRenderingPanel == 0 && mGSearchActive && !mOskActive && !(mLaunchFadeStart > 0 && !mOverlayMode);
    if (tz) mTouch.block({0.0f, 0.0f, (float)W, (float)H});

    float margin = W * 0.06f;
    int n = (int)mGSearchResults.size();
    drawText(mGSearchMore ? trDyn("Recently Played") : mGSearchHome || mGSearchQuery.empty() ? trDyn("Search") : trDyn("Search Results"),
             margin, 22.0f * ts + slide, 1.5f * ts, 1.0f, 1.0f, 1.0f, a);

    const float rowH = fmaxf(30.0f * ts, nanodiscs::pickerRowPitch(W, H));   // a fingertip tall
    {   // the search bar
        const float barY = 66.0f * ts + slide, barW = (float)W - 2.0f * margin, ring = fmaxf(1.5f, 2.0f * ts), rad = rowH * 0.25f;
        if (onBar) drawRoundedRect(margin, barY, barW, rowH, rad, 0.55f, 0.78f, 1.0f, a);
        else       drawRoundedRect(margin, barY, barW, rowH, rad, 0.30f, 0.35f, 0.45f, 0.8f * a);
        drawRoundedRect(margin + ring, barY + ring, barW - 2.0f * ring, rowH - 2.0f * ring, rad, 0.07f, 0.09f, 0.12f, 0.95f * a);
        if (tz) mTouch.tap({margin, barY, barW, rowH}, [this]() { gsearchOpenKeyboard(); mDisplayDirty = true; });
        float cntW = 0.0f;
        if (!mGSearchHome && !barPlaceholder) {
            const std::string c = gsearchCountText();
            cntW = measureText(c.c_str(), 0.85f * ts);
            drawText(c.c_str(), margin + barW - 14.0f * ts - cntW, barY + (rowH - 16.0f * 0.85f * ts) * 0.5f, 0.85f * ts, 0.62f, 0.72f, 0.82f, a);
            cntW += 16.0f * ts;
        }
        float fs = 1.0f * ts, tw = measureText(barText.c_str(), fs);
        const float maxW = barW - 28.0f * ts - cntW;
        if (tw > maxW && maxW > 1.0f) fs *= maxW / tw;
        const float tyb = barY + (rowH - 16.0f * fs) * 0.5f;
        if (barPlaceholder) drawText(barText.c_str(), margin + 14.0f * ts, tyb, fs, 0.55f, 0.60f, 0.68f, a);
        else drawText(barText.c_str(), margin + 14.0f * ts, tyb, fs, 0.75f, 0.85f, 0.95f, a);
    }
    if (n == 0 && !mGSearchHome) {
        const std::string info = std::string(trDyn("No results for")) + " \"" + mGSearchQuery + "\"";
        const float iw = measureText(info.c_str(), 1.0f * ts), room = (float)W - 2.0f * margin;
        drawText(info.c_str(), margin, 66.0f * ts + rowH + 18.0f * ts + slide, iw > room ? ts * room / iw : ts,
                 0.75f, 0.85f, 0.95f, a);
    }

    float top = 66.0f * ts + rowH + 12.0f * ts + slide;
    float hintSpace = 64.0f * ts;
    int visRows = (int)((H - top - hintSpace) / rowH);
    if (visRows < 1) visRows = 1;
    const int totalRows = (int)mGSearchRows.size();

    // Keep the selected item's visual row in view.
    if (!onBar && n > 0 && mGSearchSel >= 0 && mGSearchSel < n) {
        const int selVis = mGSearchRowOf[mGSearchSel];
        if (selVis < mGSearchScrollRow + 1) mGSearchScrollRow = selVis - 1;          // keep the header above visible
        if (selVis >= mGSearchScrollRow + visRows) mGSearchScrollRow = selVis - visRows + 1;
    }
    if (mGSearchScrollRow < 0) mGSearchScrollRow = 0;
    int maxScroll = totalRows - visRows; if (maxScroll < 0) maxScroll = 0;
    if (mGSearchScrollRow > maxScroll) mGSearchScrollRow = maxScroll;

    if (tz && n > 0)
        mTouch.scroll({0.0f, top, (float)W, (float)visRows * rowH}, TouchZones::kUpDown, rowH, [this, n](int dir) {
            if (!mGSearchActive || (int)mGSearchResults.size() != n || mGSearchSel + dir < 0 || mGSearchSel + dir >= n) return false;
            gsearchMove(dir);
            mDisplayDirty = true;
            return true;
        });

    float pulse = 0.5f + 0.5f * cosf(mEffectTime * 2.0f * 3.14159f / 1.5f);
    for (int vi = 0; vi < visRows; vi++) {
        int rr = mGSearchScrollRow + vi;
        if (rr < 0 || rr >= totalRows) continue;
        float y = top + vi * rowH;
        const int ri = mGSearchRows[rr];
        if (ri < 0) {   // a section header
            const int sec = -ri - 1;
            drawText(trDyn(kSectionName[(sec >= 0 && sec < 7) ? sec : 0]), margin, y + (rowH - 16.0f * 0.92f * ts) * 0.5f,
                     0.92f * ts, 0.55f, 0.78f, 1.0f, a);
            continue;
        }
        const GSearchResult& g = mGSearchResults[ri];
        bool sel = (ri == mGSearchSel) && !onBar;
        float ix = margin + 26.0f * ts;   // indent items under their header
        if (tz)
            mTouch.tap({margin, y, (float)W - margin * 2.0f, rowH}, [this, ridx = ri, n]() {
                if (!mGSearchActive || (int)mGSearchResults.size() != n) return;
                mGSearchOnBar = false;
                mGSearchSel = ridx;
                gsearchActivate();
                mDisplayDirty = true;
            });
        if (sel) {
            float ga = (0.30f + 0.12f * pulse) * a;
            drawQuad(margin, y, (float)W - margin * 2.0f, rowH, 0.85f, 0.90f, 1.0f, ga);
        }
        float lr = sel ? 1.0f : 0.92f, lg = sel ? 1.0f : 0.92f, lb = sel ? 1.0f : 0.92f;
        float ls = 0.95f * ts, ss = 0.78f * ts, sw = g.sub.empty() ? 0.0f : measureText(g.sub.c_str(), ss);
        const float room = (float)W - margin - ix, gap = 14.0f * ts;
        // A name whose every byte were a glyph a cell and a half wide would fit: it need not be measured.
        if ((float)g.label.size() * 24.0f * ls + gap + sw > room) {
            const nanosearchmatch::Fit fit = nanosearchmatch::fitRow(room, gap, measureText(g.label.c_str(), ls), sw);
            ls *= fit.name;
            if (fit.sub < 1.0f) { ss *= fit.sub; sw = measureText(g.sub.c_str(), ss); }
        }
        drawText(g.label.c_str(), ix, y + (rowH - 16.0f * ls) * 0.5f, ls, lr, lg, lb, a);
        if (sw > 0.0f)
            drawText(g.sub.c_str(), (float)W - margin - sw, y + (rowH - 16.0f * ss) * 0.5f, ss, 0.62f, 0.70f, 0.80f, a);
    }

    // hint bar: on the bar A opens the keyboard, so the hint shows even with no rows
    const bool canPick = n > 0 || onBar;
    const char* hint = canPick ? trDyn("Enter  Select       Back  Cancel") : trDyn("Back  Cancel");
    float hs = 0.85f * ts;
    float hw = measureText(hint, hs);
    const float hx = (W - hw) * 0.5f, hy = H - hintSpace + 22.0f * ts;
    drawText(hint, hx, hy, hs, 0.85f, 0.90f, 1.0f, a);
    if (tz) {
        const float hh = 16.0f * hs;   // the glyph cell height (FONT_CHAR_H)
        const std::string h = hint;
        const size_t gap = h.find("   ");
        if (!canPick) {
            touchButtonZone(BTN_EAST, {hx, hy, hw, hh});
        } else if (gap == std::string::npos) {
            touchHintPairZone({hx, hy, hw, hh}, BTN_SOUTH, BTN_EAST);
        } else {
            // The two hints either side of the wide gap; a right-to-left line starts at the right.
            const size_t next = h.find_first_not_of(' ', gap);
            float x0 = measureText(h.substr(0, gap).c_str(), hs);
            float x1 = next == std::string::npos ? hw : measureText(h.substr(0, next).c_str(), hs);
            const bool rtl = nanoTextIsRtl(hint);
            if (rtl) { const float m = hw - x1; x1 = hw - x0; x0 = m; }
            touchButtonZone(rtl ? BTN_EAST : BTN_SOUTH, {hx, hy, x0, hh});
            touchButtonZone(rtl ? BTN_SOUTH : BTN_EAST, {hx + x1, hy, hw - x1, hh});
        }
    }
}

// DSi theme: the results scrolled one row by a drag. renderGlobalSearch keeps the selection between
// the second and the last visible row, so a selection the scroll leaves behind moves to the nearest
// result still in view. With the search bar focused there is no selection to keep: the list just scrolls.
bool NanoMenu::gsearchTouchScroll(int dir) {
    if (!mGSearchActive || mOskActive) return false;
    const int fitRows = ndsFitRowsFor(mWidth, mHeight), totalRows = gsearchTotalVisRows(), nres = (int)mGSearchResults.size();
    const int maxScroll = (totalRows > fitRows) ? (totalRows - fitRows) : 0;
    const int ns = mGSearchScrollRow + dir;
    if (ns < 0 || ns > maxScroll) return false;
    mGSearchScrollRow = ns;
    if (mGSearchOnBar) { mDisplayDirty = true; return true; }
    const int selVis = gsearchVisRow(mGSearchSel);
    if (selVis < ns + 1 || selVis > ns + fitRows - 1) {
        for (int k = 0; k < fitRows - 1; k++) {
            const int r = gsearchResultAtVisRow(dir > 0 ? ns + 1 + k : ns + fitRows - 1 - k);
            if (r >= 0 && r < nres) { mGSearchSel = r; break; }
        }
    }
    mDisplayDirty = true;
    return true;
}

// DSi theme: touch the view on a device with a second panel. Tap the bar (the header band) for the keyboard,
// tap a result row to select + activate it, drag the list to scroll it, tap the bottom-left "Back" to cancel.
// Mirrors renderGlobalSearch's DSi layout (the shared kNds* constants and the pitch helper) so the tapped
// row maps to exactly the result the renderer drew. Only dispatched in the DSi theme once the query
// keyboard has closed (mGSearchActive && !mOskActive).
void NanoMenu::gsearchTouch() {
    if (!mOverlayMode && mLaunchFadeStart > 0) { mTouchWasDown = mTouchDown; return; }  // frozen during launch
    float px, py; bool mapped = touchMapRaw(mTouchRawX, mTouchRawY, px, py);
    float scale = ndsScaleFor(mWidth, mHeight);
    if (scale < 1e-3f) { mTouchWasDown = mTouchDown; return; }
    float offY = ((float)mHeight - 192.0f * scale) * 0.5f;
    float dsX = mapped ? 128.0f + (px - (float)mWidth * 0.5f) / scale : mNdsTouchDownX;
    float dsY = mapped ? (py - offY) / scale : mNdsTouchDownY;

    const float pitch = ndsPitchFor(mWidth, mHeight), btnH = ndsBtnHFor(pitch);
    const int totalRows = gsearchTotalVisRows();
    const int fitRows = ndsFitRowsFor(mWidth, mHeight);
    const int maxScroll = (totalRows > fitRows) ? (totalRows - fitRows) : 0;
    bool down = mTouchDown, downEdge = down && !mTouchWasDown, upEdge = !down && mTouchWasDown;

    if (downEdge && mapped) {
        mNdsTouchMoved = false; mNdsTouchDownX = dsX; mNdsTouchDownY = dsY;
        mNdsSubDownSel = mGSearchScrollRow;                  // scroll origin for a drag
        if (const int bar = ndsBarHit(dsX, dsY, true)) {     // the Back / OK bar is a press (touchPress)
            touchPress([this, bar]() {
                if (!mGSearchActive) return;
                if (bar < 0) gsearchBack();                  // "Back" cancels (or leaves "See more...")
                else if (mGSearchOnBar) gsearchOpenKeyboard();   // "OK" on the bar: the keyboard
                else if (mGSearchSel >= 0 && mGSearchSel < (int)mGSearchResults.size()) {
                    gsearchActivate();                       // "OK" opens the selected result
                    if (mWaitForRelease && !mOverlayMode && mLaunchFadeStart == 0) mLaunchFadeStart = uptimeMillis();
                }
            });
            return;
        }
    } else if (down && mapped) {
        if (fabsf(dsY - mNdsTouchDownY) > kNdsTouchSlopDs || fabsf(dsX - mNdsTouchDownX) > kNdsTouchSlopDs) mNdsTouchMoved = true;
        if (mNdsTouchMoved && maxScroll > 0) {               // drag to scroll (whole-row)
            int ns = mNdsSubDownSel + (int)lroundf((mNdsTouchDownY - dsY) / pitch);
            if (ns < 0) ns = 0; if (ns > maxScroll) ns = maxScroll;
            if (ns != mGSearchScrollRow) { mGSearchScrollRow = ns; mDisplayDirty = true; }
        }
    } else if (upEdge && !mNdsTouchMoved) {                  // a TAP
        if (mNdsTouchDownY < kNdsBarH) {                     // the search bar
            gsearchOpenKeyboard();
        } else if (mNdsTouchDownY >= kNdsListTop && mNdsTouchDownY <= kNdsListBot &&
            mNdsTouchDownX >= kNdsBx && mNdsTouchDownX <= kNdsBx + kNdsBw) {
            int vi = (int)floorf((mNdsTouchDownY - kNdsListTop) / pitch);
            float rowY = kNdsListTop + (float)vi * pitch;   // reject taps in the inter-row gap
            if (vi >= 0 && vi < fitRows && mNdsTouchDownY <= rowY + btnH) {
                int ridx = gsearchResultAtVisRow(mGSearchScrollRow + vi);   // -1 for a section header
                if (ridx >= 0 && ridx < (int)mGSearchResults.size()) {
                    mGSearchOnBar = false;
                    mGSearchSel = ridx;
                    gsearchActivate();   // select + launch/open (clears the search state itself)
                    // A touch tap has no select-key release, so stamp the launch fade here (as
                    // ndsTouchFrame does) or an armed game/app launch would hang forever.
                    if (mWaitForRelease && !mOverlayMode && mLaunchFadeStart == 0)
                        mLaunchFadeStart = uptimeMillis();
                }
            }
        }
    }
    mTouchWasDown = mTouchDown;
}

// ---------------------------------------------------------------------------------------------
// Item searchret (owner, 2026-12-09): after a game launched from the search, the menu shows that
// game's own system list with the game selected (in every theme), not where the cursor was before
// the search. The lookup is NanoReturnPlace.h (host-tested); this is the wiring.
// ---------------------------------------------------------------------------------------------

// The launch of ROMPATH is committed (it will start: the file exists, a disc was chosen). If it came
// from a search hit, remember where it lives for returnPlaceApply. Every commit clears the note, so a
// later launch of another game never inherits it. SYSIDX is -1 for a Recently Played entry.
void NanoMenu::noteLaunchPlace(int sysIdx, const std::string& romPath) {
    const bool fromSearch = !mLaunchSearchRom.empty() && mLaunchSearchRom == romPath;
    mLaunchSearchRom.clear();
    mReturnPlaceRom.clear();
    mReturnPlaceSys.clear();
    if (!fromSearch) return;
    mReturnPlaceRom = romPath;
    if (sysIdx >= 0 && sysIdx < (int)mXmbSystems.size()) mReturnPlaceSys = mXmbSystems[sysIdx].id;
}

// Right after the search handed a hit to the launch: unless a disc chooser is open for it, the note was
// either taken by noteLaunchPlace or the launch was refused or waits (it is noted again when it starts), so
// it must not stay armed for a later launch of the same ROM from somewhere else.
void NanoMenu::searchLaunchNoteSettle() {
    if (mDiscLaunch.rom.empty()) mLaunchSearchRom.clear();
}

// Move the menu onto the game: its system's list with it selected and in view. False when it cannot
// (the system has no tile in this theme, the menu is not built), and then nothing has been changed.
bool NanoMenu::placeMenuOnGame(int sysIdx, int gameIdx) {
    if (sysIdx < 0 || sysIdx >= (int)mXmbSystems.size()) return false;
    const int nRoms = (int)mXmbSystems[sysIdx].roms.size();
    if (gameIdx < 0 || gameIdx >= std::max(1, nRoms)) return false;
    if (nanoreturnplace::esdeHome(mEsdeTheme, mEsdeSettingsMinima)) {
        // ES-DE (also while it lends its settings levels to Minima): the system in the carousel, its game list open, the game selected (the same state
        // esdeApplyReturn restores), the camera snapped so it does not slide there.
        for (int i = 0; i < (int)mEsdeSysList.size(); i++) {
            if (mEsdeSysList[i] != sysIdx) continue;
            mEsdeSysSel = i;
            mEsdeInGamelist = true;
            mEsdeGameSel = gameIdx;
            mEsdeCamCursor = -1;
            mEsdeGridCursor = -1; mEsdeGridScroll = 0.0f;
            mEsdeOtherViewAnim = EsdeViewAnim();
            mEsdeGridAnimDur = 0.0f; mEsdeGridTransFactor = 1.0f;
            mDisplayDirty = true;
            return true;
        }
        return false;
    }
    if (!mPs3Xmb || !mPs3MenuBuilt) return false;
    // XMB, DSi and Minima: the Game category, the system's tile, and its game list pushed with the
    // game selected (as the Startup Menu target does, applyBootToTarget).
    int game = -1;
    for (size_t i = 0; i < mPs3Cats.size(); i++) if (mPs3Cats[i].name == "Game") { game = (int)i; break; }
    if (game < 0) return false;
    int tile = -1;
    for (size_t j = 0; j < mPs3Cats[game].items.size(); j++) {
        const Ps3Item& gi = mPs3Cats[game].items[j];
        if (gi.kind == PS3_SYSTEM && gi.a == sysIdx) { tile = (int)j; break; }
    }
    if (tile < 0) return false;
    Ps3Level lvl;
    buildRomSubmenu(sysIdx, lvl);
    int sel = nRoms > 0 ? -1 : 0;   // a system with no games has only the row that says so
    for (int i = 0; i < (int)lvl.items.size() && sel < 0; i++)
        if (lvl.items[i].kind == PS3_ROM && lvl.items[i].b == gameIdx) sel = i;
    if (sel < 0) return false;   // never another game
    lvl.sel = sel;
    mPs3CatIdx = game;
    mPs3ItemIdx = tile;
    if (game < (int)mPs3CatItemSel.size()) mPs3CatItemSel[game] = tile;
    mPs3Stack.clear();
    mPs3Stack.push_back(lvl);
    mNdsAtRoot = false;
    // Settle at once, nothing animates across lists (the end of ndsRestoreReturnPath).
    mPs3DlgActive = mPs3OptActive = mPs3DlgClosing = mPs3OptClosing = false;
    mPs3SubAnimStart = -1.0f; mPs3SubAnim = 0.0f; mPs3SubDir = 0;
    mPs3ItemAnimStart = -1.0f; mPs3AnimItem = (float)sel;
    mNdsCamera = (float)sel;
    mNdsScrubbing = false; mNdsFlingVel = 0.0f; mNdsFastScroll = false;
    mListWrapSnap = true;
    mXmbGameScrollTop = 0;
    mDisplayDirty = true;
    return true;
}

// The hand-off to the launched game begins (the launch fade has ended, or the overlay is starting the
// app): if the game came from a search hit, move the menu onto it, so every way back (the game closing,
// Back held, Home) finds it there. PERSIST is true where this process exits and a fresh one is the home
// after the game: ES-DE and DSi save their own place right after this call (esdeSaveReturnPath,
// ndsSaveReturnPath); XMB and Minima have none, so the place goes in a one-shot property that
// returnPlaceTick applies. The hit is looked up again by path, so a game that a rescan removed gives
// its system's top, a system that is gone changes nothing, and never another game.
void NanoMenu::returnPlaceApply(bool persist) {
    if (mReturnPlaceRom.empty()) return;
    const std::string rom = mReturnPlaceRom, sysId = mReturnPlaceSys;
    mReturnPlaceRom.clear(); mReturnPlaceSys.clear();
    const nanoreturnplace::Place p = nanoreturnplace::resolve(
            mXmbSystems, sysId, rom, [](const std::string& a, const std::string& b) { return sameFile(a, b); });
    if (p.kind == nanoreturnplace::Kind::None) return;
    if (!placeMenuOnGame(p.sys, p.game)) return;
    if (!nanoreturnplace::usesProperty(persist, mEsdeTheme, mEsdeSettingsMinima, mNdsTheme)) return;
    // The property carries the system's own id and the game's scraper key, as the ES-DE return does.
    std::string v = nanoreturnplace::encode(mXmbSystems[p.sys].id,
            p.kind == nanoreturnplace::Kind::SystemOnly ? std::string("-")
                                                        : nanoscraper::cacheKey(mXmbSystems[p.sys].roms[p.game]));
    if (v.empty() || v.size() >= PROPERTY_VALUE_MAX) return;
    property_set("sys.gammaos.nano.return_game", v.c_str());
}

// Once, at the start of a fresh home process: take the one-shot returnPlaceApply left. The ES-DE and DSi
// homes restore their own, and the property is cleared for them too, so it never outlives one start.
void NanoMenu::returnPlaceReadProp() {
    // review50: the resident overlay builds its menu while it warms behind the game it launched with: it
    // takes the place only when it is raised as the home (overlayPrepareXmb), so the 20 s window starts
    // there and a Quick Menu raise meanwhile is never moved to the game list.
    if (mOverlayMode && !mOverlayWallpaper) return;
    char v[PROPERTY_VALUE_MAX] = {0};
    property_get("sys.gammaos.nano.return_game", v, "");
    if (!v[0]) return;
    if (nanoreturnplace::takesProperty(
                mOverlayMode, nanoseam::overlaylayer::appBehind() != nanoseam::overlaylayer::AppBehind::NotAsked))
        property_set("sys.gammaos.nano.return_game", "");
    if (mEsdeTheme || mNdsTheme) return;
    mReturnWant = v;
    mReturnWantMs = (int64_t)uptimeMillis();
    mReturnWantNextMs = 0;
    mReturnWantSysDone = false;
}

// One empty-string test a frame when nothing is pending. The library can still be loading at start, so
// the place is retried for a while, and never once the user has pressed a key.
void NanoMenu::returnPlaceTick() {
    if (mReturnWant.empty()) return;
    const int64_t now = (int64_t)uptimeMillis();
    if (now - mReturnWantMs > nanoreturnplace::kRetryMs || mLastPressMs > mReturnWantMs) { mReturnWant.clear(); return; }
    std::string id, key;
    if (!nanoreturnplace::decode(mReturnWant, &id, &key)) { mReturnWant.clear(); return; }
    if (mXmbSystems.empty() || !mPs3MenuBuilt) return;
    if (now < mReturnWantNextMs) return;
    mReturnWantNextMs = now + 250;   // a system's keys are made four times a second at most, not every frame
    // The keys of one system's games, built only for the system the id names.
    int sysIdx = -1;
    for (size_t s = 0; s < mXmbSystems.size(); s++) if (mXmbSystems[s].id == id) { sysIdx = (int)s; break; }
    if (sysIdx < 0) return;    // not in the library yet (or gone: the retry limit ends it)
    int game = -1;
    if (key != "-") {
        const auto& roms = mXmbSystems[sysIdx].roms;
        for (int r = 0; r < (int)roms.size(); r++)
            if (nanoscraper::cacheKey(roms[r]) == key) { game = r; break; }
    }
    // The system is there, the game not (yet): show the system's top once and keep looking. A menu that
    // is not ready for either is asked again.
    if (game < 0 && !mReturnWantSysDone) mReturnWantSysDone = placeMenuOnGame(sysIdx, 0);
    if (key == "-" ? mReturnWantSysDone : game >= 0 && placeMenuOnGame(sysIdx, game)) mReturnWant.clear();
}

}  // namespace android
