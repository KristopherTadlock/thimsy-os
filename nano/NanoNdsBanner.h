// Nintendo DS ROM banner reader: the 32x32 icon and the title text every DS
// cartridge carries in its header banner, used by the DSi home theme as the
// carousel icon and game name when nothing scraped exists. Pure, bounded and
// exception-free: a bad file just returns false.
#pragma once
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

struct NdsBannerInfo {
    std::string title;           // UTF-8, the game's name line(s) without the publisher line
    std::vector<uint8_t> rgba;   // 32*32*4 bytes, index 0 of the palette rendered transparent
};

// path: a raw .nds, or a .zip whose (first .nds) entry is the ROM. Reads at most the
// header and the banner; a deflated zip entry is inflated only as far as the banner
// (capped at kNdsBannerMaxInflate bytes). Returns false for anything that does not
// validate (header CRC, banner CRC, offsets, sizes). *unread: false says nothing about the
// game, the file could not be read (its card was pulled out, its share stopped answering).
bool ndsReadBanner(const std::string& path, NdsBannerInfo& out, bool* unread = nullptr);

// One look at a game's banner, for the worker.
struct NdsBannerJob {
    std::string rom;
    bool known = false;      // looked at before: `ident` says from which file
    uint64_t ident = 0;      // 0: only the last record kept for the path was seen, not the file
    bool wantIcon = false;   // known, but the pixels are gone: read them again
};
struct NdsBannerLoaded {
    enum From {
        Same,     // nothing new about a known game
        File,     // the file `ident`; empty rgba: it has no usable banner
        Copy,     // the file cannot be read now: the last record kept for its path
        Unread,   // nor is there a record: try again after retryMs
    };
    From from = Same;
    NdsBannerInfo info;
    uint64_t ident = 0;
    int64_t retryMs = 0;
};

// Reads through the record files in `dir` (about 4 KB each, made when missing), so a ROM is parsed
// once: one record per path, size and mtime, and a copy per path for a start before the storage is
// up. Blocks on the ROM's storage: never on the render thread.
NdsBannerLoaded ndsBannerLoad(const std::string& dir, const NdsBannerJob& job);

// What is known of the games' banners, and which are to be looked at. No files, threads or GL: the
// caller holds one lock around every call. At most kIconsHeld icons (4 KB each) wait here for their
// first draw; any other is read again from its record when it is drawn.
class NdsBannerBook {
public:
    static constexpr size_t kIconsHeld = 512;
    enum class Icon { Pixels, None, Later };
    struct News {
        bool names = false;    // a title is another one than before
        bool stale = false;    // takeStale() has an icon to drop
        bool repaint = false;  // a drawn tile was waiting for this icon
        bool any() const { return names || stale || repaint; }
    };

    // Have the worker look at this game, for the first time or again (its file may be another one now).
    // False: it is queued already, or could not be read a moment ago.
    bool look(const std::string& rom, int64_t nowMs);
    // The icon of a game that is being drawn. Pixels: in *px, to be uploaded, not kept here. Later: the
    // worker brings it, before the games that are not drawn; *queued when this call asked for it.
    Icon icon(const std::string& rom, int64_t nowMs, std::vector<uint8_t>* px, bool* queued);
    bool next(NdsBannerJob* job);   // false: nothing to do
    News land(const std::string& rom, NdsBannerLoaded got, int64_t nowMs);
    bool queued() const { return !mQueue.empty(); }
    std::string title(const std::string& rom) const;   // "" if unknown or none
    std::vector<std::string> takeStale();              // games whose uploaded icon is an old one
    size_t iconsHeld() const { return mHeld; }

private:
    struct Game {
        std::string title;
        std::vector<uint8_t> px;   // waiting for the upload
        uint64_t ident = 0;
        uint64_t iconHash = 0;     // 0: no icon
        int64_t retryAt = 0;
        bool known = false, waiting = false, wanted = false;
    };
    std::unordered_map<std::string, Game> mGames;
    std::deque<std::string> mQueue;
    std::vector<std::string> mStale;
    size_t mHeld = 0;
};

// The entry drawn longest ago, to make room in a full texture cache (entries have `used`, a counter).
template <class Map>
typename Map::iterator ndsLeastUsed(Map& m) {
    auto old = m.begin();
    for (auto it = m.begin(); it != m.end(); ++it)
        if (it->second.used < old->second.used) old = it;
    return old;
}
