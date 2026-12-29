// GammaOS Nano: emulator settings in app-private folders, kept in step with the microSD card.
//
// Move Emulator Files to microSD points each emulator at its folder on the card where it has a
// setting for one (NanoSdMove.cpp). Some of what makes an emulator yours has no such setting: its
// Android preferences, the button maps several keep beside them, ScummVM's scummvm.ini, Vita3K's
// config.yml, RetroArch's controller profiles. Those stay in the app's folder, and the card keeps a
// copy of each in <card>/emulator_config/<emu>/app (app/external for a file in Android/data).
//
// The two are kept in step file by file, three ways: what changed since the last sync goes to the
// other side (a file deleted on one side is deleted on the other); changed on both, or never synced
// on this card (a reinstall, another card), the card's copy wins. So the card is the master: a file
// edited on it is what the emulator gets, and a reinstalled Thimsy gets its settings back from it.
// But a file deleted on the card whose copy in the emulator changed since the last sync is kept, and
// goes back to the card (owner decision 2026-12-24): changed by its contents (appContents), not only
// written again as it was. What Nano itself wrote there since counts as a change too, but for a local key.
// ScummVM's scummvm.ini holds your games too: when the card's copy wins over a ScummVM copy that
// changed as well (or was never synced on this card, and is not another card's), the games only
// ScummVM's copy has are kept. WatermelonDS's layouts likewise keep the ones only its copy has;
// where the card's version of one goes over WatermelonDS's, its copy as it was goes beside the
// card's as a .bak (an old card copy of a layout would otherwise undo what was made since). A card
// copy that is not a JSON list never goes over WatermelonDS's: its copy goes to the card instead,
// and the card's is kept as the .bak. A .bak holding something else is never written over: the
// next copy gets a dated name beside it (.bak-<YYYYMMDD-HHMMSS>, sdadopt::keepName).
// What looks like a mass deletion (an emulator installed again, a card folder deleted or unreadable)
// is taken as never synced, so what is left is copied back rather than deleted; an app copy another
// card's sync wrote, unchanged since, gives way to this card's. An item that is one file (scummvm.ini,
// layouts.json), or a folder with one file in it, is such a case too: deleted, it always comes back.
// A card is this one by its id and its own serial (cardKey): the RG Cube gives every card the same id.
// Settings that name the emulator_config folder of a card that is out (a copy of the card with
// another id, the card this one replaced) are pointed at this card when they come in.
// Nano syncs when a card is adopted, every few seconds at the home screen, and for an emulator just
// before it starts; never into an emulator that is running.

#define LOG_TAG "GammaOSNano"

#include "NanoEmuSync.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <set>

namespace android {
namespace emusync {

const std::vector<Item>& items() {
    static const std::vector<Item> kItems = {
        {"retroarch", "com.retroarch.aarch64", false, "autoconfig", {}, true},   // controller profiles
        {"ppsspp", "org.ppsspp.ppsspp", false, "shared_prefs", {}},
        {"m64plus", "org.mupen64plusae.v3.fzurita", false, "shared_prefs", {}},
        {"m64plus", "org.mupen64plusae.v3.fzurita", false, "files/Profiles", {}},   // controller and emulation profiles
        // Joey64 keeps its settings as small JSON files in files/ and its launcher's in shared_prefs. Its
        // launcher settings (files/datastore) name folders by a picked-folder grant that belongs to this
        // install, so they are not copied: a reinstall asks for its folders again, or Thimsy's setup gives them.
        {"joey64", "com.joeysretro.joey64", false, "shared_prefs", {}},
        {"joey64", "com.joeysretro.joey64", false, "files/controls", {}},     // controller setup and hotkeys
        {"joey64", "com.joeysretro.joey64", false, "files/video", {}},
        {"joey64", "com.joeysretro.joey64", false, "files/audio", {}},
        {"joey64", "com.joeysretro.joey64", false, "files/emulation", {}},
        {"joey64", "com.joeysretro.joey64", false, "files/onscreen", {}},
        {"joey64", "com.joeysretro.joey64", false, "files/savesettings", {}},
        {"dolphin", "org.dolphinemu.dolphinemu", false, "shared_prefs", {}},
        {"armsx2", "com.armsx2", false, "shared_prefs", {}},
        {"scummvm", "org.scummvm.scummvm", false, "shared_prefs", {}},
        {"scummvm", "org.scummvm.scummvm", false, "files/scummvm.ini", {}, false, true},   // settings, games, key maps
        {"vita3k", "org.vita3k.emulator", false, "shared_prefs", {}},
        {"vita3k", "org.vita3k.emulator", true, "config.yml", {}},
        // Azahar's Android settings: its user folder (CITRA_DIRECTORY), game folder and theme. Since 2127.0 its
        // button maps and emulator settings are in config/config.ini of the user folder, which stays internal.
        {"azahar", "org.azahar_emu.azahar", false, "shared_prefs", {}},
        {"watermelonds", "me.magnum.melondualds", false, "shared_prefs", {}},
        {"watermelonds", "me.magnum.melondualds", false, "files/controller_config.json", {}},
        // Its layouts (a copy for each screen size). Not files/backgrounds.json: each background's
        // image is a document only this install may read, so after a reinstall or on another device
        // WatermelonDS would fail to open it (with Vulkan, at a game's start). Without the list, a
        // layout's background id finds none, and it shows no background.
        {"watermelonds", "me.magnum.melondualds", false, "files/layouts.json", {}, false, false, true},
        {"seedlessds", "com.seedlessds.app", false, "shared_prefs", {}},   // settings, keymap.xml
        // Its saves and states move with the move when kept here (emulator_config/seedlessds).
        {"seedlessds", "com.seedlessds.app", false, "files/SeedlessDS/user", {"backup", "savestates"}},
        {"hakux", "com.rfandango.haku_x", false, "shared_prefs", {}},
        {"hakux", "com.rfandango.haku_x", false, "files/controllers.json", {}},
    };
    return kItems;
}

const std::vector<InternalOnly>& internalOnly() {
    static const std::vector<InternalOnly> kTable = {
        // hakuX: HddStore.root is files/native/hdd (Partition<n> folders, the EEPROM beside them);
        // hdd-* and .restore* are folders its disk import and backup restore make there. The save
        // states (states/<game>/slotN.hxs) follow the card.
        {"hakux", "com.rfandango.haku_x", "files/native", {"hdd", "hdd-*", ".restore*"}, {"states"}},
        // Azahar and Vita3K keep everything in one user folder they cannot split (internalonly-1): all
        // of it stays on internal storage, and the settings files follow the card (items).
        {"azahar", "org.azahar_emu.azahar", "", {"*"}, {}, true},
        {"vita3k", "org.vita3k.emulator", "", {"*"}, {}, true},
    };
    return kTable;
}

const InternalOnly* internalOnlyFor(const std::string& pkg) {
    for (const auto& t : internalOnly()) if (!t.whole && pkg == t.pkg) return &t;
    return nullptr;
}

const InternalOnly* wholeInternalFor(const std::string& pkg) {
    for (const auto& t : internalOnly()) if (t.whole && pkg == t.pkg) return &t;
    return nullptr;
}

bool staysInternal(const InternalOnly& it, const std::string& name) {
    for (const auto& p : it.internal) {
        if (!p.empty() && p.back() == '*') {
            if (name.compare(0, p.size() - 1, p, 0, p.size() - 1) == 0) return true;
        } else if (name == p) {
            return true;
        }
    }
    return false;
}

std::vector<std::string> internalNames(const InternalOnly& it) {
    std::vector<std::string> out;
    for (const auto& p : it.internal) if (!p.empty() && p.back() != '*') out.push_back(p);
    return out;
}

SplitPlan planSplit(const SplitState& s) {
    SplitPlan p;
    if (s.folderLink) {
        if (s.leftover) { p.leftoverFirst = true; return p; }   // its files reach the card first
        if (!s.linkTargetThere) return p;                       // the card is out: as it is, nothing lost
        p.copyFromCard = s.wantCopy;
        p.swapLink = true;
        return p;
    }
    if (s.folderDir) {
        p.linkRest = true;
        p.copyFromCard = s.wantCopy;
        return p;
    }
    if (s.parentThere && s.mayMake) {
        p.makeFolder = true;
        p.linkRest = true;
        p.copyFromCard = s.wantCopy;
    }
    return p;
}

WholePlan planWhole(const WholeState& s) {
    WholePlan p;
    switch (s.at) {
        case DataAt::MovedToCard:
            if (!s.cardThere) p.cardOut = true;   // the card is out: as it is, nothing lost
            else if (s.hasFiles) p.copyBack = true;
            else p.pointOnly = true;              // nothing to bring back, but the emulator must not keep filling the card
            break;
        case DataAt::OwnCardFolder:
            p.leftOnCard = true;                  // the user's own choice: never moved
            break;
        default:
            break;
    }
    return p;
}

std::string wholeReturnFolder(const std::string& base, Spot atBase, Spot atFallback, bool* usable) {
    *usable = true;
    if (atBase != Spot::Holds) return base;
    if (atFallback != Spot::Holds) return base + kReturnSuffix;
    *usable = false;
    return std::string();
}

std::string appPath(const Item& it) {
    return it.media ? std::string("/data/media/0/Android/data/") + it.pkg + "/files/" + it.rel
                    : std::string("/data/data/") + it.pkg + "/" + it.rel;
}

std::string cardPath(const std::string& card, const Item& it) {
    return card + "/emulator_config/" + it.emu + (it.media ? "/app/external/" : "/app/") + it.rel;
}

bool skipFile(const std::string& n) {
    auto ends = [&](const char* s) {
        const size_t l = strlen(s);
        return n.size() >= l && n.compare(n.size() - l, l, s) == 0;
    };
    auto starts = [&](const char* s) { return n.compare(0, strlen(s), s) == 0; };
    // Libraries' own preferences (ids, crash and WebView state): the device's, not the user's.
    if (starts("com.google.") || starts("com.facebook.") || starts("com.crashlytics") || starts("FirebaseHeartBeat")
        || starts("WebViewChromiumPrefs"))
        return true;
    return n.empty() || n[0] == '.' || ends(".bak") || ends(".nanotmp") || ends(".tmp") || ends("~");
}

const std::vector<LocalKey>& localKeys() {
    static const std::vector<LocalKey> kKeys = {
        {"org.dolphinemu.dolphinemu", "shared_prefs/org.dolphinemu.dolphinemu_preferences.xml", "sysDirectoryVersion",
         "files/Sys/GC/font_western.bin"},
    };
    return kKeys;
}

bool hasLocalKeys(const std::string& pkg, const std::string& rel) {
    for (const auto& k : localKeys()) if (pkg == k.pkg && rel == k.rel) return true;
    return false;
}

namespace {

// Where the entry named key is in SharedPreferences text, its line included when it is alone on it:
// [from, to), or npos. <string name="key">..</string>, <int name="key" value=".." />, any element.
std::pair<size_t, size_t> prefsEntry(const std::string& t, const std::string& key) {
    const size_t npos = std::string::npos;
    const std::string attr = "name=\"" + key + "\"";
    for (size_t at = t.find(attr); at != npos; at = t.find(attr, at + 1)) {
        const size_t open = t.rfind('<', at);
        if (open == npos || t.find('>', open) < at || t.compare(open, 2, "</") == 0) continue;
        if (t[at - 1] != ' ' && t[at - 1] != '\t') continue;   // another attribute's tail ("xname=")
        const size_t gt = t.find('>', at);
        if (gt == npos) return {npos, npos};
        size_t end = gt + 1;
        if (t[gt - 1] != '/') {   // <tag ...>value</tag>
            size_t sp = open + 1;
            while (sp < t.size() && (isalnum((unsigned char)t[sp]) || t[sp] == '-')) sp++;
            const std::string close = "</" + t.substr(open + 1, sp - open - 1) + ">";
            const size_t c = t.find(close, gt);
            if (c == npos) return {npos, npos};
            end = c + close.size();
        }
        size_t from = open;
        while (from > 0 && (t[from - 1] == ' ' || t[from - 1] == '\t')) from--;
        size_t to = end;
        while (to < t.size() && (t[to] == ' ' || t[to] == '\t' || t[to] == '\r')) to++;
        if ((from == 0 || t[from - 1] == '\n') && (to == t.size() || t[to] == '\n'))   // alone on its line
            return {from, to < t.size() ? to + 1 : to};
        return {open, end};
    }
    return {npos, npos};
}

}  // namespace

std::string dropLocalKeys(const std::string& pkg, const std::string& rel, const std::string& text) {
    std::string t = text;
    for (const auto& k : localKeys()) {
        if (pkg != k.pkg || rel != k.rel) continue;
        for (int guard = 0; guard < 16; guard++) {
            const auto e = prefsEntry(t, k.key);
            if (e.first == std::string::npos) break;
            t.erase(e.first, e.second - e.first);
        }
    }
    return t;
}

std::string keepLocalKeys(const std::string& pkg, const std::string& rel, const std::string& text, const std::string& appText) {
    std::string t = dropLocalKeys(pkg, rel, text);
    for (const auto& k : localKeys()) {
        if (pkg != k.pkg || rel != k.rel) continue;
        const auto e = prefsEntry(appText, k.key);
        const size_t close = t.rfind("</map>");
        if (e.first == std::string::npos || close == std::string::npos) continue;
        std::string entry = appText.substr(e.first, e.second - e.first);
        // Its own line, indented as SharedPreferences writes it, before </map>.
        size_t ls = close;
        while (ls > 0 && (t[ls - 1] == ' ' || t[ls - 1] == '\t')) ls--;
        if (ls == 0 || t[ls - 1] != '\n') {   // </map> after other text on its line: kept as found
            t.insert(close, entry);
            continue;
        }
        if (entry.empty() || entry.back() != '\n') {
            const size_t s = entry.find_first_not_of(" \t");
            entry = "    " + entry.substr(s == std::string::npos ? 0 : s) + (ls >= 2 && t[ls - 2] == '\r' ? "\r\n" : "\n");
        }
        t.insert(ls, entry);
    }
    return t;
}

bool staleLocalKey(const std::string& pkg, const std::string& rel, const std::string& text,
                   const std::function<bool(const std::string&)>& exists) {
    for (const auto& k : localKeys())
        if (pkg == k.pkg && rel == k.rel && prefsEntry(text, k.key).first != std::string::npos && !exists(k.needs))
            return true;
    return false;
}

Act decide(bool haveBase, int64_t baseApp, int64_t baseCard, int64_t app, int64_t card, bool preferApp) {
    if (!haveBase) {   // never synced on this card: the card's copy wins (or this device's), else the one there is
        if (preferApp && app >= 0) return app == card ? Act::None : Act::ToCard;
        if (card >= 0) return app == card ? Act::None : Act::ToApp;
        return app >= 0 ? Act::ToCard : Act::None;
    }
    const bool appChanged = app != baseApp, cardChanged = card != baseCard;
    if (cardChanged) {
        if (card >= 0) return Act::ToApp;   // also when both changed: the card wins
        if (app < 0) return Act::None;
        return appChanged ? Act::ToCard : Act::DeleteApp;   // deleted there: what the emulator changed is kept
    }
    if (appChanged) return app >= 0 ? Act::ToCard : (card >= 0 ? Act::DeleteCard : Act::None);
    return Act::None;
}

std::string baseKey(const std::string& cardId, const std::string& emu, const std::string& rel) {
    return cardId + "\x1f" + emu + "\x1f" + rel;
}

// One line per file: key, then the app state, the card state and the card copy's hash, tab separated.
std::string baseSave(const Base& b) {
    std::string out;
    for (const auto& kv : b)
        out += kv.first + "\t" + std::to_string(kv.second.app) + "\t" + std::to_string(kv.second.card) + "\t" +
               std::to_string(kv.second.hash) + "\n";
    return out;
}

bool neverEmpty(const std::string& path) {
    for (const char* ext : {".xml", ".json", ".ini", ".yml"}) {
        const size_t n = strlen(ext);
        if (path.size() > n && path.compare(path.size() - n, n, ext) == 0) return true;
    }
    return false;
}

static bool isPrefs(const std::string& rel) {
    static const std::string dir = "shared_prefs/", ext = ".xml";
    return rel.compare(0, dir.size(), dir) == 0 && rel.size() >= ext.size() &&
           rel.compare(rel.size() - ext.size(), ext.size(), ext) == 0;
}

bool prefsCutShort(const std::string& rel, const std::string& text) {
    if (!isPrefs(rel)) return false;
    const size_t end = text.find_last_not_of(" \t\r\n") + 1;   // 0 when there is nothing else
    for (const char* last : {"</map>", "<map />", "<map/>"}) {
        const size_t n = strlen(last);
        if (end >= n && text.compare(end - n, n, last) == 0) return false;
    }
    return true;
}

// A line that is not whole (cut short, or damaged) is left out: its file counts as never synced and is
// copied. Read as some state, it could say a file was there last time, and the other side's be deleted.
Base baseLoad(const std::string& text) {
    // An earlier build's state with the top bit set (fileStamp): the same file's now. -1 is no file.
    auto state = [](int64_t v) { return v < -1 ? v & INT64_MAX : v; };
    Base b;
    for (size_t p = 0; p < text.size();) {
        const size_t nl = text.find('\n', p);
        if (nl == std::string::npos) break;   // baseSave ends every line
        const std::string l = text.substr(p, nl - p);
        p = nl + 1;
        const size_t t1 = l.find('\t'), t2 = t1 == std::string::npos ? t1 : l.find('\t', t1 + 1);
        const size_t t3 = t2 == std::string::npos ? t2 : l.find('\t', t2 + 1);
        if (t3 == std::string::npos || t1 == 0) continue;
        const std::string app = l.substr(t1 + 1, t2 - t1 - 1), card = l.substr(t2 + 1, t3 - t2 - 1), sum = l.substr(t3 + 1);
        const int64_t a = strtoll(app.c_str(), nullptr, 10), c = strtoll(card.c_str(), nullptr, 10);
        const uint64_t h = strtoull(sum.c_str(), nullptr, 10);
        // Whole: each number written again is the text it was read from.
        if (std::to_string(a) != app || std::to_string(c) != card || std::to_string(h) != sum) continue;
        b[l.substr(0, t1)] = {state(a), state(c), h};
    }
    return b;
}

// ---------------------------------------------------------------------------
// Which card is in (review 729)
// ---------------------------------------------------------------------------

std::string volumeSerial(const std::string& head) {
    auto at = [&head](size_t i) { return (unsigned)(unsigned char)head[i]; };
    auto le16 = [&at](size_t i) { return at(i) | at(i + 1) << 8; };
    auto le32 = [&at](size_t i) { return at(i) | at(i + 1) << 8 | at(i + 2) << 16 | at(i + 3) << 24; };
    // n bytes from i as hex, from the last byte when they are a little-endian number; "" when all are 0.
    auto hex = [&at](size_t i, size_t n, bool last) {
        static const char kDigits[] = "0123456789ABCDEF";
        std::string out;
        bool any = false;
        for (size_t k = 0; k < n; k++) {
            const unsigned c = at(last ? i + n - 1 - k : i + k);
            any = any || c != 0;
            out += kDigits[c >> 4];
            out += kDigits[c & 15];
        }
        return any ? out : std::string();
    };
    auto dashed = [](const std::string& s) { return s.empty() ? s : s.substr(0, 4) + "-" + s.substr(4); };   // as Android writes it
    if (head.size() >= 512 && at(510) == 0x55 && at(511) == 0xAA) {
        if (head.compare(3, 8, "EXFAT   ") == 0) return dashed(hex(100, 4, true));
        if (head.compare(3, 8, "NTFS    ") == 0) return hex(72, 8, true);
        const unsigned sector = le16(11), fats = at(16);
        if ((at(0) == 0xEB || at(0) == 0xE9) && (sector == 512 || sector == 1024 || sector == 2048 || sector == 4096)
            && (fats == 1 || fats == 2)) {
            const size_t ext = le16(22) == 0 ? 64 : 36;   // FAT32, or FAT12 and FAT16
            const bool has = at(ext + 2) == 0x29 || at(ext + 2) == 0x28;
            return has ? dashed(hex(ext + 3, 4, true)) : std::string();
        }
    }
    if (head.size() >= 1024 + 124) {   // the superblock, 1 KB in
        if (le16(1024 + 56) == 0xEF53) return hex(1024 + 104, 16, false);       // ext4
        if (le32(1024) == 0xF2F52010u) return hex(1024 + 108, 16, false);       // f2fs
    }
    return std::string();
}

std::string cardKey(const std::string& id, const std::string& serial) {
    return serial.empty() ? id : id + "#" + serial;
}

std::string cardKeyId(const std::string& key) { return key.substr(0, key.find('#')); }

static std::string cardKeySerial(const std::string& key) {
    const size_t at = key.find('#');
    return at == std::string::npos ? std::string() : key.substr(at + 1);
}

bool sameCard(const std::string& a, const std::string& b) {
    const std::string id = cardKeyId(a), sa = cardKeySerial(a), sb = cardKeySerial(b);
    return !id.empty() && id == cardKeyId(b) && (sa.empty() || sb.empty() || sa == sb);
}

CardStep cardStep(const std::string& card, const std::string& adopted, const std::string& skipped, const std::string& failed) {
    if (sameCard(card, skipped)) return CardStep::Leave;
    if (sameCard(card, adopted)) return CardStep::Keep;
    return sameCard(card, failed) ? CardStep::Leave : CardStep::New;
}

// Beside the app folders' records ("\x1e" for the emulator), under a name no folder has.
static std::string markKey(const std::string& card) { return baseKey(cardKeyId(card), "\x1e", "serial"); }

void markCard(Base* b, const std::string& card) {
    const std::string serial = cardKeySerial(card);
    if (!serial.empty()) (*b)[markKey(card)] = {-1, -1, hash(serial)};
}

bool cardMarked(const Base& b, const std::string& card) { return b.count(markKey(card)) != 0; }

bool recordsOfOther(const Base& b, const std::string& card) {
    const std::string serial = cardKeySerial(card);
    const auto it = b.find(markKey(card));
    return !serial.empty() && it != b.end() && it->second.hash != hash(serial);
}

void forgetCard(Base* b, const std::string& card) {
    const std::string id = cardKeyId(card), prefix = id + "\x1f", folders = baseKey(id, "\x1e", "");
    const uint64_t tag = hash(id), gone = hash(prefix);
    for (auto it = b->begin(); it != b->end();) {
        if (it->first.compare(0, folders.size(), folders) == 0) {   // the app folders' records, and the mark
            it = b->erase(it);
            continue;
        }
        // Blank, not erased: of the profiles RetroArch got in one go only the key says they are the player's.
        if (it->first.compare(0, prefix.size(), prefix) == 0) it->second = State{};
        if (it->first[0] == '\x1f' && it->second.hash == tag) it->second.hash = gone;   // an app's file and the card it came from
        ++it;
    }
}

Seen cardSeen(const Base& b, const std::string& card) {
    const bool others = recordsOfOther(b, card);
    bool any = false;
    for (const auto& kv : b) {
        const std::string id = kv.first.substr(0, kv.first.find('\x1f'));
        if (id == cardKeyId(card) && !others) return Seen::This;
        any = any || !id.empty();
    }
    return any ? Seen::Others : Seen::None;
}

CardSync cardSync(const Base& b, const std::string& card, const std::string& adopted, bool adopt) {
    if (!recordsOfOther(b, card)) return CardSync::Go;
    return adopt || adopted == card ? CardSync::Forget : CardSync::Refuse;
}

uint64_t hash(const std::string& data) {   // FNV-1a
    uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : data) { h ^= c; h *= 1099511628211ULL; }
    return h ? h : 1;
}

void cardContents(State* s, int64_t card, const std::string& text) {
    if (s->hash != 0 && hash(text) == s->hash) s->card = card;
}

void appContents(State* s, int64_t app, const std::string& text) {
    if (s->hash != 0 && hash(text) == s->hash) s->app = app;
}

void cardRefused(Base* b, const std::string& key, bool haveBase) {
    auto it = b->find(key);
    if (it == b->end()) return;
    if (haveBase && it->second.hash != 0) it->second.card = -1;
    else b->erase(it);
}

bool recordCounts(const State& s, int64_t card) {
    if (s == State{}) return false;
    return card >= 0 || s.card >= 0 || s.hash == 0;
}

static bool isHex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

bool isVolumeId(const std::string& s) {
    // Where each '-' goes: XXXX-XXXX, or a UUID's 8-4-4-4-12 (the Cube's card); 32 hex digits have none,
    // nor have NTFS's 16.
    static const char kShort[] = "xxxx-xxxx", kUuid[] = "xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx";
    const char* form = s.size() == 9 ? kShort : s.size() == 36 ? kUuid : nullptr;
    if (!form && s.size() != 32 && s.size() != 16) return false;
    for (size_t i = 0; i < s.size(); i++)
        if ((form && form[i] == '-') ? s[i] != '-' : !isHex(s[i])) return false;
    return true;
}

// The card's id and the rest of path when path starts with prefix and a volume id.
static bool cardSplit(const std::string& path, const std::string& prefix, std::string* id, std::string* rest) {
    if (path.compare(0, prefix.size(), prefix) != 0) return false;
    const size_t end = path.find('/', prefix.size());
    const std::string vol = path.substr(prefix.size(), end == std::string::npos ? std::string::npos : end - prefix.size());
    if (!isVolumeId(vol)) return false;
    *id = vol;
    *rest = end == std::string::npos ? std::string() : path.substr(end);
    return true;
}

static const char kStorageDir[] = "/storage/", kMediaRwDir[] = "/mnt/media_rw/";

std::string cardVolume(const std::string& path) {
    std::string id, rest;
    return cardSplit(path, kStorageDir, &id, &rest) || cardSplit(path, kMediaRwDir, &id, &rest) ? id : std::string();
}

std::string storageForm(const std::string& path) {
    std::string id, rest;
    return cardSplit(path, kMediaRwDir, &id, &rest) ? kStorageDir + id + rest : path;
}

std::string linkForm(const std::string& path, bool direct) {
    const std::string s = storageForm(path);
    std::string id, rest;
    if (!direct || !cardSplit(s, kStorageDir, &id, &rest)) return s;
    return kMediaRwDir + id + rest;
}

int cardGroupsFrom(const std::string& value) {
    if (value == "1") return 1;
    if (value == "0") return 0;
    return -1;
}

std::string linkFormFor(const std::string& path, bool cardDirect, int groups, const std::string& current) {
    bool direct = cardDirect && groups == 1;
    if (groups < 0 && !current.empty())
        direct = cardDirect && current.compare(0, sizeof kMediaRwDir - 1, kMediaRwDir) == 0;
    return linkForm(path, direct);
}

std::string repoint(const std::string& text, const std::string& id, const std::function<bool(const std::string&)>& absent) {
    static const char* const kAfter[] = {"/emulator_config", "%3Aemulator_config", "%253Aemulator_config", ":emulator_config"};
    std::string out;
    size_t from = 0;
    for (size_t at = 1; at < text.size(); at++) {   // at: where a volume id may start, after / or %2F
        const bool slash = text[at - 1] == '/' ||
                           (at >= 3 && text[at - 3] == '%' && text[at - 2] == '2' && (text[at - 1] == 'F' || text[at - 1] == 'f'));
        if (!slash || !isHex(text[at])) continue;
        size_t end = at;
        while (end < text.size() && (isHex(text[end]) || text[end] == '-') && end - at < 36) end++;
        const std::string vol = text.substr(at, end - at);
        if (!isVolumeId(vol) || vol == id) continue;
        bool follows = false;
        for (const char* a : kAfter) follows = follows || text.compare(end, strlen(a), a) == 0;
        if (!follows || !absent(vol)) continue;
        out.append(text, from, at - from);
        out += id;
        from = end;
        at = end - 1;
    }
    return from == 0 ? text : out + text.substr(from);
}

static std::string uriDecode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size() && isHex(s[i + 1]) && isHex(s[i + 2])) {
            out += (char)strtol(s.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

std::vector<std::pair<std::string, std::string>> treeUris(const std::string& rawText) {
    // A grant's tree id, encoded: after content://.../tree/ (a document below it, ".../document/...",
    // names it again), or after ScummVM's /saf/ in its paths (Uri.encode leaves !'()* as they are).
    static const char* const kStarts[] = {"content://com.android.externalstorage.documents/tree/", "/saf/"};
    // A JSON string in the settings (ARMSX2's romsDirs, written by org.json) escapes every slash as
    // "\/", which would hide its grants: read with those as plain slashes.
    std::string text = rawText;
    for (size_t at = text.find("\\/"); at != std::string::npos; at = text.find("\\/", at)) text.erase(at, 1);
    std::vector<std::pair<std::string, std::string>> out;
    for (const char* start : kStarts) {
        const size_t n = strlen(start);
        for (size_t at = text.find(start); at != std::string::npos; at = text.find(start, at + 1)) {
            size_t end = at + n;
            while (end < text.size() && (isalnum((unsigned char)text[end]) || strchr("%-_.~!'()*", text[end]))) end++;
            const std::string doc = uriDecode(uriDecode(text.substr(at + n, end - at - n)));
            const size_t colon = doc.find(':');
            if (colon == std::string::npos || colon == 0) continue;
            std::pair<std::string, std::string> u{doc.substr(0, colon), doc.substr(colon + 1)};
            while (!u.second.empty() && u.second.back() == '/') u.second.pop_back();
            if (std::find(out.begin(), out.end(), u) == out.end()) out.push_back(u);
        }
    }
    return out;
}

namespace {

// A section of an ini file: its name and where it is, from the comments above its [name] line to
// the next one's.
struct IniSection {
    std::string name;
    size_t begin, end;
};

// The sections as ScummVM reads them: a line that starts with '[' (after a BOM, on the first line)
// names one, up to the first ']'. The comment lines (#, ; or //) since the last setting are the
// section's own, as ScummVM keeps them: they go with it.
std::vector<IniSection> iniSections(const std::string& t) {
    std::vector<IniSection> out;
    size_t comments = std::string::npos;   // where the comments above the next line start
    for (size_t p = 0; p < t.size();) {
        const size_t nl = t.find('\n', p), next = nl == std::string::npos ? t.size() : nl + 1;
        const size_t s = p == 0 && t.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : p;
        const size_t close = s < next && t[s] == '[' ? t.find(']', s) : std::string::npos;
        size_t c = s;
        while (c < next && (t[c] == ' ' || t[c] == '\t' || t[c] == '\r' || t[c] == '\n')) c++;
        if (close != std::string::npos && close < next) {
            const size_t begin = comments == std::string::npos ? s : comments;
            if (!out.empty()) out.back().end = begin;
            out.push_back({t.substr(s + 1, close - s - 1), begin, t.size()});
            comments = std::string::npos;
        } else if (c < next && (t[c] == '#' || t[c] == ';' || t.compare(c, 2, "//") == 0)) {
            if (comments == std::string::npos) comments = s;
        } else if (c < next) {
            comments = std::string::npos;   // a setting: the comments above it are its own
        }
        p = next;
    }
    return out;
}

std::string lowerAscii(std::string s) {
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

// JSON, read only as far as a merge by id needs: where each value ends.
size_t jsonSkipSpace(const std::string& t, size_t p) {
    while (p < t.size() && (t[p] == ' ' || t[p] == '\t' || t[p] == '\r' || t[p] == '\n')) p++;
    return p;
}

// Lists and objects inside one another deeper than this are not read (a layout has about ten levels).
constexpr int kJsonDepth = 64;

// The end of the JSON value at p, or npos when there is none or it is not written as JSON has it
// (a ',' or quote missing in an entry edited on a PC, zeros where a card lost part of the file).
size_t jsonValueEnd(const std::string& t, size_t p, int depth = 0) {
    const size_t npos = std::string::npos;
    if (p >= t.size()) return npos;
    const char c = t[p];
    if (c == '"') {
        for (size_t i = p + 1; i < t.size(); i++) {
            if (t[i] == '"') return i + 1;
            if ((unsigned char)t[i] < 0x20) return npos;
            if (t[i] != '\\') continue;
            if (++i >= t.size()) return npos;
            if (t[i] == 'u') {
                for (int n = 0; n < 4; n++)
                    if (++i >= t.size() || !isHex(t[i])) return npos;
            } else if (t[i] == '\0' || !strchr("\"\\/bfnrt", t[i])) {
                return npos;
            }
        }
        return npos;
    }
    if (c == '{' || c == '[') {
        const char close = c == '{' ? '}' : ']';
        if (depth >= kJsonDepth) return npos;
        p = jsonSkipSpace(t, p + 1);
        if (p < t.size() && t[p] == close) return p + 1;
        while (true) {
            if (c == '{') {   // "name":
                if (p >= t.size() || t[p] != '"') return npos;
                p = jsonValueEnd(t, p);
                if (p == npos) return npos;
                p = jsonSkipSpace(t, p);
                if (p >= t.size() || t[p] != ':') return npos;
                p = jsonSkipSpace(t, p + 1);
            }
            p = jsonValueEnd(t, p, depth + 1);
            if (p == npos) return npos;
            p = jsonSkipSpace(t, p);
            if (p >= t.size()) return npos;
            if (t[p] == close) return p + 1;
            if (t[p] != ',') return npos;
            p = jsonSkipSpace(t, p + 1);
        }
    }
    for (const char* word : {"true", "false", "null"})
        if (t.compare(p, strlen(word), word) == 0) return p + strlen(word);
    auto digits = [&]() {
        const size_t from = p;
        while (p < t.size() && t[p] >= '0' && t[p] <= '9') p++;
        return p > from;
    };
    if (c == '-') p++;
    if (p < t.size() && t[p] == '0') p++;
    else if (!digits()) return npos;
    if (p < t.size() && t[p] == '.') {
        p++;
        if (!digits()) return npos;
    }
    if (p < t.size() && (t[p] == 'e' || t[p] == 'E')) {
        p++;
        if (p < t.size() && (t[p] == '+' || t[p] == '-')) p++;
        if (!digits()) return npos;
    }
    return p;
}

// The entries of the JSON list t is (spaces and a BOM around it aside): where each starts and ends,
// and where the list's ']' is. false when t is not one list of objects, whole.
bool jsonList(const std::string& t, std::vector<std::pair<size_t, size_t>>* items, size_t* close) {
    size_t p = jsonSkipSpace(t, t.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0);
    if (p >= t.size() || t[p] != '[') return false;
    p = jsonSkipSpace(t, p + 1);
    while (p < t.size() && t[p] != ']') {
        const size_t e = t[p] == '{' ? jsonValueEnd(t, p) : std::string::npos;
        if (e == std::string::npos) return false;
        items->push_back({p, e});
        p = jsonSkipSpace(t, e);
        if (p < t.size() && t[p] == ',') {
            p = jsonSkipSpace(t, p + 1);
            if (p < t.size() && t[p] == ']') return false;   // a ',' with nothing after it
        } else if (p < t.size() && t[p] != ']') {
            return false;
        }
    }
    if (p >= t.size()) return false;
    *close = p;
    return jsonSkipSpace(t, p + 1) == t.size();
}

// The "id" of the object t has at [b, e) (a string member at its top level), in lower case; "" when
// it has none.
std::string jsonId(const std::string& t, size_t b, size_t e) {
    if (t[b] != '{') return std::string();
    size_t p = jsonSkipSpace(t, b + 1);
    while (p < e && t[p] == '"') {
        const size_t keyEnd = jsonValueEnd(t, p);
        if (keyEnd == std::string::npos || keyEnd > e) break;
        const std::string key = t.substr(p + 1, keyEnd - p - 2);
        p = jsonSkipSpace(t, keyEnd);
        if (p >= e || t[p] != ':') break;
        p = jsonSkipSpace(t, p + 1);
        const size_t valueEnd = jsonValueEnd(t, p);
        if (valueEnd == std::string::npos || valueEnd > e) break;
        if (key == "id" && t[p] == '"') return lowerAscii(t.substr(p + 1, valueEnd - p - 2));
        p = jsonSkipSpace(t, valueEnd);
        if (p < e && t[p] == ',') p = jsonSkipSpace(t, p + 1);
    }
    return std::string();
}

}  // namespace

std::string mergeGames(const std::string& card, const std::string& app) {
    // ScummVM's own sections (its settings, key maps, cloud saves; __ ones are never saved): not games.
    static const char* const kOwn[] = {"scummvm", "keymapper", "cloud"};
    std::set<std::string> have;
    for (const auto& s : iniSections(card)) have.insert(lowerAscii(s.name));
    std::string out = card;
    const char* eol = card.find("\r\n") != std::string::npos ? "\r\n" : "\n";
    for (const auto& s : iniSections(app)) {
        const std::string n = lowerAscii(s.name);
        if (n.empty() || n.compare(0, 2, "__") == 0
            || std::any_of(std::begin(kOwn), std::end(kOwn), [&](const char* o) { return n == o; })
            || !have.insert(n).second)
            continue;
        if (!out.empty() && out.back() != '\n') out += eol;
        out.append(app, s.begin, s.end - s.begin);
    }
    return out;
}

bool keepsAppGames(const Item& it, bool haveBase, int64_t baseApp, int64_t app, bool fromOtherCard) {
    return it.games && app >= 0 && !fromOtherCard && (!haveBase || app != baseApp);
}

std::string mergeById(const std::string& card, const std::string& app, bool* replaced) {
    if (replaced) *replaced = false;
    std::vector<std::pair<size_t, size_t>> cardItems, appItems;
    size_t cardClose = 0, appClose = 0;
    if (!jsonList(card, &cardItems, &cardClose) || !jsonList(app, &appItems, &appClose)) {
        if (replaced) *replaced = app != card;
        return card;
    }
    std::map<std::string, std::string> byId;   // id -> the entry as written, the card's first
    std::set<std::string> texts;                // every entry as written
    for (const auto& c : cardItems) {
        const std::string id = jsonId(card, c.first, c.second), text = card.substr(c.first, c.second - c.first);
        if (!id.empty()) byId.emplace(id, text);
        texts.insert(text);
    }
    std::string add;
    for (const auto& a : appItems) {
        const std::string id = jsonId(app, a.first, a.second), text = app.substr(a.first, a.second - a.first);
        if (id.empty()) {
            if (!texts.insert(text).second) continue;   // the same entry is there
        } else {
            auto have = byId.find(id);
            if (have != byId.end()) {   // the card's (or an earlier one) is kept
                if (have->second != text && replaced) *replaced = true;
                continue;
            }
            byId.emplace(id, text);
        }
        if (!cardItems.empty() || !add.empty()) add += ",";
        add += text;
    }
    return add.empty() ? card : card.substr(0, cardClose) + add + card.substr(cardClose);
}

bool keepsAppEntries(const Item& it, bool haveBase, int64_t baseApp, int64_t app, bool fromOtherCard) {
    return it.byId && app >= 0 && !fromOtherCard && (!haveBase || app != baseApp);
}

bool isJsonList(const std::string& t) {
    std::vector<std::pair<size_t, size_t>> items;
    size_t close = 0;
    return jsonList(t, &items, &close);
}

// Whether Android can read v as the value of a <tag> in a preferences file, as Java's parseInt, parseLong and
// parseFloat take a number (a float of any size, NaN and Infinity too; but not one with spaces around it or in
// hex, which Android never writes).
static bool prefsValueReads(const std::string& tag, const std::string& v) {
    if (tag == "boolean") return lowerAscii(v) == "true" || lowerAscii(v) == "false";
    const bool minus = v[0] == '-';   // v[0] of an empty one is 0
    size_t p = minus || v[0] == '+' ? 1 : 0;
    auto digits = [&] {
        const size_t from = p;
        while (p < v.size() && v[p] >= '0' && v[p] <= '9') p++;
        return p - from;
    };
    if (tag == "float") {
        if (v.compare(p, std::string::npos, "NaN") == 0 || v.compare(p, std::string::npos, "Infinity") == 0) return true;
        size_t n = digits();
        if (p < v.size() && v[p] == '.') {
            p++;
            n += digits();
        }
        if (n == 0) return false;
        if (p < v.size() && (v[p] == 'e' || v[p] == 'E')) {
            p++;
            if (p < v.size() && (v[p] == '+' || v[p] == '-')) p++;
            if (digits() == 0) return false;
        }
        if (p < v.size() && (v[p] == 'f' || v[p] == 'F' || v[p] == 'd' || v[p] == 'D')) p++;   // 1.5f, as in Java
        return p == v.size();
    }
    if (digits() == 0 || p != v.size()) return false;
    const size_t from = std::min(v.find_first_not_of("+-0"), v.size());
    std::string most = tag == "int" ? "2147483647" : "9223372036854775807";
    if (minus) most.back()++;
    const size_t n = v.size() - from;
    return n < most.size() || (n == most.size() && v.compare(from, n, most) <= 0);
}

// Whether t is one <map> with every element closed in its turn, attributes in quotes, no bare '<' or '&',
// and in it only the elements Android writes there, each with a value of its type: what Android's parser
// asks of a preferences file (XmlUtils). One slip, and it reads none of the settings.
static bool prefsWhole(const std::string& t) {
    const size_t npos = std::string::npos;
    const char* const space = " \t\r\n";
    auto valued = [](const std::string& tag) {
        return tag == "int" || tag == "long" || tag == "float" || tag == "boolean";
    };
    auto nameEnd = [&](size_t p) {
        while (p < t.size() && (isalnum((unsigned char)t[p]) || t[p] == '-' || t[p] == '_')) p++;
        return p;
    };
    auto entities = [&](size_t from, size_t to) {   // each '&' there starts one XML knows: &amp; &#10; &#xA;
        for (size_t i = t.find('&', from); i < to; i = t.find('&', i + 1)) {
            const size_t e = t.find(';', i);
            if (e >= to) return false;
            const std::string n = t.substr(i + 1, e - i - 1);
            const bool hex = n.compare(0, 2, "#x") == 0;
            if (n.compare(0, 1, "#") == 0) {
                const size_t num = hex ? 2 : 1;
                if (n.size() == num || n.find_first_not_of(hex ? "0123456789abcdefABCDEF" : "0123456789", num) != npos)
                    return false;
            } else if (n != "amp" && n != "lt" && n != "gt" && n != "quot" && n != "apos") {
                return false;
            }
        }
        return true;
    };
    std::vector<std::string> open;
    bool seen = false;   // the <map>
    for (size_t p = t.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0; p < t.size();) {
        const size_t lt = std::min(t.find('<', p), t.size());
        if (open.empty() ? t.find_first_not_of(space, p) < lt : !entities(p, lt)) return false;
        if (lt > p && !open.empty() && (valued(open.back()) || open.back() == "null")) return false;   // text in one
        if (lt == t.size()) break;
        const bool comment = t.compare(lt, 4, "<!--") == 0;
        if (comment || t.compare(lt, 2, "<?") == 0) {
            const size_t end = t.find(comment ? "-->" : "?>", lt + (comment ? 4 : 2));
            if (end == npos) return false;
            p = end + (comment ? 3 : 2);
            continue;
        }
        if (t.compare(lt, 2, "</") == 0) {
            const size_t e = nameEnd(lt + 2), gt = t.find_first_not_of(space, e);
            if (open.empty() || t.substr(lt + 2, e - lt - 2) != open.back() || gt == npos || t[gt] != '>') return false;
            open.pop_back();
            p = gt + 1;
            continue;
        }
        size_t e = nameEnd(lt + 1);
        const std::string tag = t.substr(lt + 1, e - lt - 1);
        if (open.empty()) {
            if (seen || tag != "map") return false;
        } else if ((open.back() != "map" && open.back() != "set")
                   || (!valued(tag) && tag != "string" && tag != "set" && tag != "null")) {
            return false;
        }
        seen = true;
        bool value = !valued(tag);   // it has the one it needs
        for (;;) {   // its attributes, up to '>' or '/>'
            const size_t a = t.find_first_not_of(space, e);
            if (a == npos) return false;
            if (!value && (t[a] == '>' || t[a] == '/')) return false;
            if (t[a] == '>') {
                open.push_back(tag);
                p = a + 1;
                break;
            }
            if (t.compare(a, 2, "/>") == 0) {
                p = a + 2;
                break;
            }
            const size_t ae = nameEnd(a), eq = t.find_first_not_of(space, ae);
            if (ae == a || eq == npos || t[eq] != '=') return false;
            const size_t q = t.find_first_not_of(space, eq + 1);
            if (q == npos || (t[q] != '"' && t[q] != '\'')) return false;
            const size_t end = t.find(t[q], q + 1);
            if (end == npos || t.find('<', q) < end || !entities(q + 1, end)) return false;
            if (valued(tag) && t.compare(a, ae - a, "value") == 0) {
                if (!prefsValueReads(tag, t.substr(q + 1, end - q - 1))) return false;
                value = true;
            }
            e = end + 1;
        }
    }
    return seen && open.empty();
}

bool settingsBroken(const std::string& rel, const std::string& text) {
    if (text.empty()) return neverEmpty(rel);
    if (isPrefs(rel)) return prefsCutShort(rel, text) || !prefsWhole(text);
    static const std::string ext = ".json";
    if (rel.size() <= ext.size() || rel.compare(rel.size() - ext.size(), ext.size(), ext) != 0) return false;
    const size_t p = jsonSkipSpace(text, text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0);
    if (p >= text.size() || (text[p] != '{' && text[p] != '[')) return true;
    const size_t end = jsonValueEnd(text, p);
    return end == std::string::npos || jsonSkipSpace(text, end) != text.size();
}

bool cardListBroken(const Item& it, const std::string& card, const std::string& app) {
    return it.byId && !isJsonList(card) && isJsonList(app);
}

std::vector<size_t> unpackedTogether(const std::vector<int64_t>& mtimes, size_t minCount) {
    std::map<int64_t, size_t> perMinute;
    for (int64_t t : mtimes) perMinute[t / 60]++;
    int64_t best = 0;
    size_t bestCount = 0;
    for (const auto& kv : perMinute) {
        auto next = perMinute.find(kv.first + 1);
        const size_t n = kv.second + (next == perMinute.end() ? 0 : next->second);
        if (n > bestCount) { best = kv.first; bestCount = n; }
    }
    std::vector<size_t> out;
    if (bestCount < minCount) return out;
    for (size_t i = 0; i < mtimes.size(); i++)
        if (mtimes[i] / 60 == best || mtimes[i] / 60 == best + 1) out.push_back(i);
    return out;
}

}  // namespace emusync
}  // namespace android
