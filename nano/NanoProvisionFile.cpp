#define LOG_TAG "GammaOSNano"   // before the first include: log.h else sets none

#include "NanoProvisionFile.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/xattr.h>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <iterator>
#include <map>
#include <set>

#include <utils/Log.h>

#include "NanoHotkeyCombo.h"
#include "NanoOwnedFiles.h"

namespace android {
namespace nanoprovision {

static const char* const kBom = "\xEF\xBB\xBF";

// Opens the folder of `path` without following any link on the way. false when it does not exist
// (the emulator has not been set up) or is reached through a link.
bool openTarget(const std::string& path, Target* t) {
    const size_t slash = path.rfind('/');
    if (path.empty() || path[0] != '/' || slash == std::string::npos || slash + 1 >= path.size()) return false;
    t->path = path;
    t->name = path.substr(slash + 1);
    int fd = open("/", O_PATH | O_DIRECTORY | O_CLOEXEC);
    size_t from = 1;
    while (fd >= 0 && from < slash) {
        size_t to = path.find('/', from);
        if (to == std::string::npos || to > slash) to = slash;
        const std::string part = path.substr(from, to - from);
        from = to + 1;
        if (part.empty() || part == ".") continue;
        const int next = part == ".." ? -1 : openat(fd, part.c_str(), O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        close(fd);
        fd = next;
    }
    if (fd < 0) return false;
    if (fstat(fd, &t->dirSt) != 0 || !S_ISDIR(t->dirSt.st_mode)) { close(fd); return false; }
    t->dfd = fd;
    return true;
}

bool readTarget(Target& t, std::string* out) {
    t.haveRead = false;
    const int fd = openat(t.dfd, t.name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_nlink != 1 || st.st_size > kMaxSettingsFile) {
        ALOGW("provision: %s is not a plain settings file; left alone", t.path.c_str());
        close(fd);
        return false;
    }
    out->clear();
    char buf[4096];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        out->append(buf, (size_t)n);
        if ((off_t)out->size() > kMaxSettingsFile) { close(fd); return false; }
    }
    close(fd);
    if (n < 0) return false;
    t.readSt = st;
    t.haveRead = true;
    return true;
}

// A profile value as text: a string, or a number or true/false written without quotes.
std::string valueText(const njson::Value& v) {
    if (v.isNumber()) {
        char buf[32];
        if (v.num == std::floor(v.num) && std::fabs(v.num) < 1e15) snprintf(buf, sizeof(buf), "%lld", (long long)v.num);
        else snprintf(buf, sizeof(buf), "%.17g", v.num);
        return buf;
    }
    if (v.isBool()) return v.b ? "true" : "false";
    return v.asString();
}

static std::string xmlEscape(const std::string& s) {
    std::string out;
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out += c;
        }
    }
    return out;
}

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r");
    return s.substr(a, b - a + 1);
}

static std::vector<std::string> split(const std::string& s, const std::string& sep) {
    std::vector<std::string> out;
    if (sep.empty()) { out.push_back(s); return out; }
    size_t from = 0;
    for (;;) {
        size_t at = s.find(sep, from);
        out.push_back(trim(s.substr(from, at == std::string::npos ? std::string::npos : at - from)));
        if (at == std::string::npos) break;
        from = at + sep.size();
    }
    return out;
}

// The value a rule wants for a key that has `cur` (present: the key exists). Returns false to
// leave it. Modes: "add" (default) sets a missing or empty key; "append" also adds the value to a
// key bound to something else, joined with `sep`; "ifUnset" only sets a missing key; "set"
// always sets it.
static bool wantValue(const std::string& mode, const std::string& sep, bool present, const std::string& cur,
               const std::string& want, std::string* out) {
    if (present && cur == want) return false;
    if (mode == "set") { *out = want; return true; }
    if (mode == "ifUnset") { if (present) return false; *out = want; return true; }
    if (!present || cur.empty()) { *out = want; return true; }
    if (mode == "append") {
        auto parts = split(cur, sep);
        std::string v = cur;
        for (const auto& w : split(want, sep))
            if (std::find(parts.begin(), parts.end(), w) == parts.end()) v += sep + w;
        if (v == cur) return false;
        *out = v;
        return true;
    }
    return false;
}

// Replaces the file through a temporary one in the same open folder. The new file belongs to the
// folder's owner, with the old file's permission bits (rw only; 0660 for a new file). `fresh`: a
// new file; otherwise nothing is written if the emulator changed the file since it was read.
bool copyFolderLabel(int dirFd, int fd);   // below, with the stickClicks helpers

// A full or failing disk, not a file system or a user that has no say over owners and labels.
static bool diskFailed(int err) { return err == ENOSPC || err == EDQUOT || err == EIO; }

bool writeLines(Target& t, const std::vector<std::string>& lines, bool fresh) {
    const bool haveBefore = !fresh && t.haveRead;
    if (!fresh && !haveBefore) return false;
    // One provisioning run at a time (provision's lock), so one fixed name, cleared first so a run
    // cut short leaves nothing behind, and created exclusively, never through a link. Not the name
    // RetroArch's folder move (NanoRaConfig.cpp) uses for the same config.
    const std::string tmp = t.name + ".nanohotkeys";
    unlinkat(t.dfd, tmp.c_str(), 0);
    const int fd = openat(t.dfd, tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    FILE* o = fdopen(fd, "w");
    if (!o) { close(fd); unlinkat(t.dfd, tmp.c_str(), 0); return false; }
    for (const auto& l : lines) {
        fwrite(l.data(), 1, l.size(), o);   // by its length: a damaged file's line can hold a NUL byte
        fputc('\n', o);
    }
    bool ok = fflush(o) == 0 && !ferror(o);
    // Owner, mode and label, then the sync, which covers them. Shared storage, a FAT card and Nano as its own
    // user (Linux) may refuse them, and the app reads the file all the same; when the disk failed, the file
    // could be one the app cannot open, so the old one stays.
    struct stat mine;
    if (fstat(fileno(o), &mine) == 0) {
        if ((mine.st_uid != t.dirSt.st_uid || mine.st_gid != t.dirSt.st_gid)
            && fchown(fileno(o), t.dirSt.st_uid, t.dirSt.st_gid) != 0) {
            if (diskFailed(errno)) ok = false;
            ALOGW("provision: chown %s failed: %s", t.path.c_str(), strerror(errno));
        }
        const mode_t mode = haveBefore ? (t.readSt.st_mode & 0666) : 0660;
        if ((mine.st_mode & 07777) != mode) fchmod(fileno(o), mode);
    }
    if (!copyFolderLabel(t.dfd, fileno(o))) {
        if (diskFailed(errno)) ok = false;
        ALOGW("provision: label %s failed: %s", t.path.c_str(), strerror(errno));
    }
    ok = ok && fsync(fileno(o)) == 0;
    ok = fclose(o) == 0 && ok;
    struct stat now;
    if (ok && haveBefore && (fstatat(t.dfd, t.name.c_str(), &now, AT_SYMLINK_NOFOLLOW) != 0
                             || now.st_ino != t.readSt.st_ino || now.st_size != t.readSt.st_size
                             || now.st_mtim.tv_sec != t.readSt.st_mtim.tv_sec
                             || now.st_mtim.tv_nsec != t.readSt.st_mtim.tv_nsec)) {
        ALOGW("provision: %s changed while binding keys; left for next time", t.path.c_str());
        ok = false;
    }
    if (ok && fresh && fstatat(t.dfd, t.name.c_str(), &now, AT_SYMLINK_NOFOLLOW) == 0) ok = false;   // appeared meanwhile
    if (!ok || renameat(t.dfd, tmp.c_str(), t.dfd, t.name.c_str()) != 0) {
        unlinkat(t.dfd, tmp.c_str(), 0);
        return false;
    }
    if (t.syncFolder) {
        const int d = openat(t.dfd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);   // t.dfd is O_PATH
        if (d >= 0) {
            fsync(d);
            close(d);
        }
    }
    ALOGI("provision: wrote %s", t.path.c_str());
    return true;
}


std::vector<std::string> toLines(const std::string& text) {
    std::vector<std::string> lines;
    size_t from = 0;
    while (from < text.size()) {
        size_t nl = text.find('\n', from);
        std::string l = text.substr(from, nl == std::string::npos ? std::string::npos : nl - from);
        if (!l.empty() && l.back() == '\r') l.pop_back();
        lines.push_back(l);
        if (nl == std::string::npos) break;
        from = nl + 1;
    }
    return lines;
}

// Line-based settings files: "ini" ([section] then key = value) and "retroarch_cfg"
// (key = "value", no sections).
// ---- "stickClicks" rules (RuleState): the binds Nano made, recorded in the sidecar under
// "<file>#l3r3" as key -> value, so only those are ever taken off again.
constexpr const char* kStickOwner = "l3r3-binds";
std::string stickRecordKey(const std::string& path) { return path + "#l3r3"; }

bool copyFolderLabel(int dirFd, int fd) {
    char ctx[256];
    const std::string pp = "/proc/self/fd/" + std::to_string(dirFd);
    const ssize_t n = getxattr(pp.c_str(), "security.selinux", ctx, sizeof(ctx));
    return n <= 0 || fsetxattr(fd, "security.selinux", ctx, (size_t)n, 0) == 0;
}

std::map<std::string, std::string> stickOwned(const RuleState& st, const std::string& path) {
    std::map<std::string, std::string> out;
    nanoowned::FileRecord r;
    if (st.sidecar.empty() || !nanoowned::fileRecord(st.sidecar, stickRecordKey(path), &r) || r.owner != kStickOwner)
        return out;
    for (const auto& k : r.keys) {
        auto it = r.values.find(k);
        if (it != r.values.end()) out[k] = it->second;
    }
    return out;
}

void stickRecord(const RuleState& st, const std::string& path, const std::map<std::string, std::string>& owned) {
    if (st.sidecar.empty()) return;
    if (owned.empty()) {
        nanoowned::forgetFile(st.sidecar, stickRecordKey(path));
        return;
    }
    nanoowned::FileRecord r;
    r.file = stickRecordKey(path);
    r.owner = kStickOwner;
    std::string text;
    for (const auto& kv : owned) {
        r.keys.push_back(kv.first);
        r.values[kv.first] = kv.second;
        text += kv.first + "=" + kv.second + "\n";
    }
    // The sidecar keeps only records with a SHA-256 (NanoOwnedFiles.cpp recordFile, fileRecord): of the
    // binds recorded here, which is all this record stands for (review54).
    r.sha256 = nanoowned::sha256Hex(text);
    if (!nanoowned::recordFile(st.sidecar, r)) ALOGW("hotkeys: %s: the L3/R3 binds could not be recorded", path.c_str());
}

// ---- "once" rules (owner54-6, nano-144 8a0ad128 and its review rounds 2 and 3): a setting Nano gives an
// app once, such as a shader. Set whatever the key holds, then recorded in the sidecar under "<file>#once"
// (owner "settings-once") and never set again: a value the user picks later, or a key the app removes when
// its option is turned off (PPSSPP, Dolphin), stays. No sidecar (the host runs without one): nothing is set.
static constexpr const char* kOnceOwner = "settings-once";
static std::string onceRecordKey(const std::string& path) { return path + "#once"; }

std::set<std::string> onceDone(const RuleState& st, const std::string& path) {
    std::set<std::string> out;
    nanoowned::FileRecord r;
    if (!st.sidecar.empty() && nanoowned::fileRecord(st.sidecar, onceRecordKey(path), &r) && r.owner == kOnceOwner)
        out.insert(r.keys.begin(), r.keys.end());
    return out;
}

static bool onceRecord(const RuleState& st, const std::string& path, const std::set<std::string>& keys) {
    if (st.sidecar.empty() || keys.empty()) return false;
    nanoowned::FileRecord r;
    r.file = onceRecordKey(path);
    r.owner = kOnceOwner;
    std::string text;
    for (const auto& k : keys) {
        r.keys.push_back(k);
        text += k + "\n";
    }
    r.sha256 = nanoowned::sha256Hex(text);
    if (nanoowned::recordFile(st.sidecar, r)) return true;
    ALOGW("provision: %s: the settings set once could not be recorded", path.c_str());
    return false;
}

// The decision for one key of a "once" rule: false to leave it (set once before, or no sidecar to record it
// in); else *out is the value, and the key joins *newly (recorded once written, or when it holds it already).
static bool onceValue(const RuleState& st, const std::set<std::string>& done, const std::string& key, bool present,
                      const std::string& cur, const std::string& want, std::set<std::string>* newly, std::string* out) {
    if (st.sidecar.empty() || done.count(key)) return false;
    newly->insert(key);
    if (present && cur == want) return false;
    *out = want;
    return true;
}

// done and newly recorded together, before anything is written; false: not recorded, write nothing.
static bool onceRecordAll(const RuleState& st, const std::string& path, const std::set<std::string>& done,
                          const std::set<std::string>& newly) {
    std::set<std::string> all = done;
    all.insert(newly.begin(), newly.end());
    return onceRecord(st, path, all);
}

// A write that failed after its record (the app changed the file meanwhile, an I/O error): the record as it
// was, so the next run tries again.
void onceRestore(const RuleState& st, const std::string& path, const std::set<std::string>& done) {
    if (done.empty()) nanoowned::forgetFile(st.sidecar, onceRecordKey(path));
    else onceRecord(st, path, done);
}

bool knownPathVars(const std::string& p) {
    for (size_t at = p.find("${"); at != std::string::npos; at = p.find("${", at + 2)) {
        const size_t close = p.find('}', at + 2);
        if (close == std::string::npos) return false;
        const std::string var = p.substr(at, close - at + 1);
        if (var != "${sdcard}" && var != "${azahar}" && var != "${flycast}" &&
            var != "${ra_autoconfig}")
            return false;
    }
    return true;
}

// The sidecar key a rule's value is recorded under. Plain "once" keeps its
// historical bare key (XML-escaped for xml_prefs), so records already on a
// device still count. "onceIfDefault" and the section/player/slot formats
// namespace theirs by format and section: Dolphin's GCPad1..4 sections in
// one file all write a "Device" key, and bare keys would collide and settle
// each other (padmerge56 review).
static std::string recordKeyFor(const njson::Value& rule, const std::string& key) {
    const std::string format = rule.getString("format", "ini");
    const std::string mode = rule.getString("mode", "add");
    if (mode != "onceIfDefault" && format != "ini_section" && format != "json_players" &&
        format != "json_slots")
        return format == "xml_prefs" ? xmlEscape(key) : key;
    std::string out = format + "|";
    if (format == "ini" || format == "ini_section") out += rule.getString("section") + "|";
    return out + (format == "xml_prefs" ? xmlEscape(key) : key);
}

// Every record key a rule will settle, in rule order (empty when the rule
// records nothing). onceSettled and the appliers share this, so they cannot
// disagree about what "done" means.
static std::vector<std::string> ruleRecordKeys(const njson::Value& rule) {
    std::vector<std::string> out;
    const std::string format = rule.getString("format", "ini");
    if (rule.getBool("onceFile")) {
        out.push_back("@file");
        return out;
    }
    if (format == "ini_section") {
        out.push_back(recordKeyFor(rule, "@section"));
        return out;
    }
    if (format == "json_players") {
        const njson::Value* players = rule.find("players");
        if (players && players->isArray())
            for (size_t i = 0; i < players->arr.size(); ++i)
                out.push_back(recordKeyFor(rule, "player" + std::to_string(i + 1)));
        return out;
    }
    if (format == "json_slots") {
        const njson::Value* slots = rule.find("slots");
        if (slots && slots->isArray())
            for (size_t i = 0; i < slots->arr.size(); ++i)
                out.push_back(recordKeyFor(rule, "slot" + std::to_string(i + 1)));
        return out;
    }
    const njson::Value* values = rule.find("values");
    if (values && values->isObject())
        for (const auto& kv : values->obj) out.push_back(recordKeyFor(rule, kv.first));
    return out;
}

// Whether this rule records its work in the #once sidecar at all.
static bool ruleRecordsOnce(const njson::Value& rule) {
    const std::string mode = rule.getString("mode", "add");
    return mode == "once" || mode == "onceIfDefault" || rule.getBool("onceFile");
}

// The descriptors Android gives the slot devices "Thimsy Player 1" to "Thimsy Player 16" (section 6.2):
// what every player rule on a settings file writes. The host test computes them from EventHub's formula.
static const char* const kSlotDescriptors[] = {
    "13295b2d080291d8e751f037f844c0226cd17f35", "63a73400230e9f5a500c46059b938258c80a3140",
    "ebaf89b91a42c95a85e2ae083dfe15080a16ed49", "70f9eb3877ee4ad33378289473a93ebe27780933",
    "88882a4173241e5d01a4c24d05e68d94a8ed0d76", "f3eb4ca48921c091cbd8a982f766884e4050b445",
    "8476319db368efedb66818de40440dd68ded1d15", "8bde232fb1da0b8b9c087033d36f4f1ec246196a",
    "5d7de25a1edacc66d9dce7def04aa2d2791e7954", "451ac7d44f2341a9760d7beec231d86f3ab38374",
    "912b995a688c1aff7a6a168c0b27438b639d52ec", "c95066383fc7d40b21dd318dcab1ac587d680fec",
    "a97885464dc99a4c1ed6aa1ddfdfedc82ad3eaff", "e96e086b49d297a9c3f55ea04f1daccfe6fde3a0",
    "69df08d33687b3b5ae8bc14548641f6390f9d6ce", "5ce6775943e63058ab871d3e36db917ec0aad75c",
};
bool namesSlot(const std::string& text) {
    if (text.find("Thimsy Player ") != std::string::npos) return true;
    return std::any_of(std::begin(kSlotDescriptors), std::end(kSlotDescriptors),
                       [&](const char* d) { return text.find(d) != std::string::npos; });
}

// The record keys (recordKeyFor) that are not a player binding's: Joey64's "ask" (a setting whose default
// the user may have picked) and the bare keys of plain "once" rules stay recorded for good.
std::set<std::string> withoutPlayerKeys(const std::set<std::string>& done) {
    std::set<std::string> out;
    for (const std::string& k : done)
        if (k.compare(0, 10, "xml_prefs|") != 0 && k.compare(0, 13, "json_players|") != 0 &&
            k.compare(0, 11, "json_slots|") != 0)
            out.insert(k);
    return out;
}

// Every key of a "once"/"onceIfDefault" rule (or the file of an "onceFile"
// one) recorded already: the rule has nothing left to do.
static bool onceSettled(const RuleState& st, const std::string& path, const njson::Value& rule) {
    if (st.sidecar.empty() || !ruleRecordsOnce(rule)) return false;
    const std::set<std::string> done = onceDone(st, path);
    const std::vector<std::string> keys = ruleRecordKeys(rule);
    if (keys.empty()) return false;
    for (const std::string& k : keys)
        if (!done.count(k)) return false;
    return true;
}

// "hhhh:hhhh <name>", a pad by its USB ids and name (kPadIdsDefault).
static bool namesPadByIds(const std::string& v) {
    if (v.size() < 11 || v[4] != ':' || v[9] != ' ') return false;
    for (size_t i = 0; i < 9; ++i)
        if (i != 4 && !isxdigit((unsigned char)v[i])) return false;
    return true;
}

// The decision for one key of a "onceIfDefault" rule (player bindings,
// padmerge56 section 15, and RetroArch's menu combo): recorded either way, written only where the key
// is missing, empty, or still one of the rule's listed defaults for it, so
// a value the user set is never replaced and a recorded key is never
// written again. False to leave it (recorded before, no sidecar, or the
// user's value stands); the key still joins *newly in the last case.
// With "onlyDefaults" a missing key is left to the emulator (nothing is
// recorded yet), and an empty one is the user's.
static bool onceIfDefaultValue(const RuleState& st, const std::set<std::string>& done,
                        const njson::Value& rule, const std::string& key, bool present,
                        const std::string& cur, const std::string& want,
                        std::set<std::string>* newly, std::string* out) {
    const std::string rec = recordKeyFor(rule, key);
    const bool only = rule.getBool("onlyDefaults");
    if (st.sidecar.empty() || done.count(rec) || (only && !present)) return false;
    newly->insert(rec);
    if (present && cur == want) return false;
    if (only && cur.empty()) return false;
    if (!present || cur.empty()) {
        *out = want;
        return true;
    }
    const njson::Value* defaults = rule.find("defaults");
    const njson::Value* listed = defaults && defaults->isObject() ? defaults->find(key) : nullptr;
    if (listed && listed->isArray()) {
        for (const auto& d : listed->arr) {
            const std::string dv = valueText(d);
            // XML values are compared as they sit in the file (escaped) and
            // as the rule lists them (raw): either spelling is the default.
            if (cur == dv || cur == xmlEscape(dv) || (dv == kPadIdsDefault && namesPadByIds(cur)) ||
                (dv == kRaMovedDefault && st.raComboMoved && cur == hkcombo::kRaComboMoved)) {
                *out = want;
                return true;
            }
        }
    }
    return false;
}

// Fail closed on a rule Nano does not understand (padmerge56 review): an
// unknown mode, format or path variable, or a malformed values / defaults /
// players / slots / template / mkdir, refuses the whole rule before any
// folder or template file is made and before anything is recorded, instead
// of falling through to add-mode behaviour in a literal ${...} folder.
bool validRule(const njson::Value& rule) {
    if (!rule.isObject()) return false;
    static const char* const kKeys[] = {"file", "format", "mode", "values", "defaults",
                                        "section", "type", "template", "mkdir", "always",
                                        "onceFile", "requires", "binds", "separator", "assign",
                                        "freeKey", "stickClicks", "unique", "players", "slots",
                                        "onlyDefaults", "while"};
    for (const auto& kv : rule.obj) {
        bool known = false;
        for (const char* k : kKeys) known = known || kv.first == k;
        if (!known) return false;
    }
    const std::string file = rule.getString("file");
    if (file.empty() || (file[0] != '/' && file.compare(0, 2, "${") != 0) ||
        !knownPathVars(file))
        return false;
    const std::string format = rule.getString("format", "ini");
    const std::string mode = rule.getString("mode", "add");
    auto oneOf = [](const std::string& v, std::initializer_list<const char*> list) {
        for (const char* x : list)
            if (v == x) return true;
        return false;
    };
    if (!oneOf(format, {"ini", "retroarch_cfg", "flycast_mapping", "xml_prefs",
                        "melonds_mapper", "json_keys", "ini_section", "json_players",
                        "json_slots"}))
        return false;
    if (!oneOf(mode, {"add", "append", "ifUnset", "set", "once", "onceIfDefault"})) return false;
    // Format/mode combinations that mean something; anything else is a
    // profile bug and is refused rather than guessed at.
    if (format == "ini_section" || format == "json_players" || format == "json_slots") {
        if (mode != "onceIfDefault") return false;
    } else if (format == "json_keys") {
        if (mode != "once" && mode != "onceIfDefault") return false;
    } else if (format == "flycast_mapping" || format == "melonds_mapper") {
        if (mode != "add") return false;
    }
    if (const njson::Value* v = rule.find("values")) {
        if (!v->isObject()) return false;
        for (const auto& kv : v->obj)
            if (!kv.second.isString() && !kv.second.isNumber() && !kv.second.isBool()) return false;
    } else if (format != "flycast_mapping" && format != "melonds_mapper" &&
               format != "json_players" && format != "json_slots" && !rule.getBool("onceFile")) {
        return false;
    }
    if (mode == "onceIfDefault" && format != "ini_section" && format != "json_players" &&
        format != "json_slots") {
        const njson::Value* defaults = rule.find("defaults");
        const njson::Value* values = rule.find("values");
        if (!defaults || !defaults->isObject() || !values) return false;
        for (const auto& kv : values->obj) {
            const njson::Value* listed = defaults->find(kv.first);
            if (!listed || !listed->isArray()) return false;
            for (const auto& d : listed->arr)
                if (!d.isString() && !d.isNumber() && !d.isBool()) return false;
        }
        for (const auto& kv : defaults->obj)
            if (!values->find(kv.first)) return false;
    }
    if (format == "ini_section") {
        if (rule.getString("section").empty()) return false;
        const njson::Value* values = rule.find("values");
        if (!values || !values->isObject() || values->obj.empty()) return false;
    }
    if (format == "json_players") {
        const njson::Value* players = rule.find("players");
        if (!players || !players->isArray() || players->arr.empty() || players->arr.size() > 16)
            return false;
        for (const auto& pl : players->arr) {
            if (!pl.isObject() || pl.getString("descriptor").empty() || pl.getString("name").empty())
                return false;
            for (const auto& kv : pl.obj)
                if (kv.first != "descriptor" && kv.first != "name" && kv.first != "buttons" &&
                    kv.first != "stick")
                    return false;
            if (const njson::Value* buttons = pl.find("buttons")) {
                if (!buttons->isObject() || buttons->obj.empty()) return false;
                for (const auto& kv : buttons->obj)
                    if (!kv.second.isString() || kv.second.str.empty()) return false;
            }
            if (pl.find("stick") && pl.getString("stick").empty()) return false;
        }
        // No template: a controls file Nano invented would lack Joey64's
        // button defaults (the first-run hook writes the complete file;
        // this rule only migrates a file Joey64 or the hook already made).
        if (!rule.getString("template").empty() || rule.find("mkdir")) return false;
    }
    if (format == "json_slots") {
        const njson::Value* slots = rule.find("slots");
        if (!slots || !slots->isArray() || slots->arr.empty() || slots->arr.size() > 16)
            return false;
        for (const auto& sl : slots->arr)
            if (!sl.isObject() || sl.getString("mode").empty() || sl.getString("key").empty() ||
                sl.getString("name").empty())
                return false;
    }
    if (const njson::Value* o = rule.find("onlyDefaults"))
        if (!o->isBool() || mode != "onceIfDefault" || format != "ini") return false;
    if (const njson::Value* t = rule.find("template"))
        if (!t->isString()) return false;
    if (const njson::Value* m = rule.find("mkdir")) {
        if (!m->isBool() && !m->isNumber()) return false;
        if (rule.getString("template").empty()) return false;  // folders only for a file
    }
    if (const njson::Value* r = rule.find("requires")) {
        if (!r->isObject() || !knownPathVars(r->getString("file"))) return false;
        // Never met: the rule would wait for good and nothing would say so.
        if (r->getString("file").empty() || (trim(r->getString("line")).empty() && r->getString("contains").empty()))
            return false;
    }
    if (const njson::Value* w = rule.find("while")) {
        const njson::Value* values = w->isObject() ? w->find("values") : nullptr;
        const std::string name = w->isObject() ? w->getString("file") : std::string();
        if (!rule.getBool("stickClicks") || name.empty() || name.find('/') != std::string::npos || !values ||
            !values->isObject() || values->obj.empty())
            return false;
        for (const auto& kv : values->obj)
            if (!kv.second.isNumber()) return false;
    }
    // The type is the entry's tag: with one Android does not know, the app loses every setting in the file.
    if (format == "xml_prefs" && !oneOf(rule.getString("type", "string"), {"string", "int", "long", "boolean", "set"}))
        return false;
    return true;
}

// A player-binding rule (padmerge56 section 15): the onceIfDefault rules and
// the section/player/slot formats, plus YabaSanshiro 2's player-1 descriptor
// (mode "once": it overrides the app's arbitrary first-run pick once, then a
// re-pick stands) and M64Plus FZ's player map ("once" too: the map an earlier
// build wrote, replaced by this one's). scripts/check_player_provisioning.py's is_player_rule is
// the same set; keep the two in step. With Controller Enable off these write
// and record nothing (ProvisionState::controllerEnable).
bool playerRule(const njson::Value& rule) {
    const std::string format = rule.getString("format", "ini");
    const njson::Value* values = rule.find("values");
    if (values && values->isObject() && values->find(hkcombo::kRaComboKey)) return false;
    if (rule.getString("mode", "add") == "onceIfDefault" || format == "ini_section" ||
        format == "json_players" || format == "json_slots")
        return true;
    return format == "xml_prefs" && values && values->isObject() &&
           (values->find("pref_player1_inputdevice") != nullptr || values->find("playerMap") != nullptr);
}

std::string bindCode(const std::string& v) {
    for (const auto& part : split(v, ","))
        if (part.compare(0, 5, "code:") == 0) return trim(part.substr(5));
    return std::string();
}

bool valueTakenElsewhere(const std::vector<std::string>& lines, const njson::Value* unique, const std::string& name,
                         const std::string& value) {
    if (!unique || !unique->isArray()) return false;
    for (const auto& l : lines) {
        const size_t n = l.find("name=\"");
        const size_t ne = n == std::string::npos ? n : l.find('"', n + 6);
        if (ne == std::string::npos) continue;
        const std::string other = l.substr(n + 6, ne - n - 6);
        if (other == name) continue;
        const bool listed = std::any_of(unique->arr.begin(), unique->arr.end(), [&](const njson::Value& p) {
            const std::string pre = p.asString();
            return !pre.empty() && other.compare(0, pre.size(), pre) == 0;
        });
        const size_t v = listed ? l.find("value=\"", ne) : std::string::npos;
        const size_t ve = v == std::string::npos ? v : l.find('"', v + 7);
        if (ve != std::string::npos && l.compare(v + 7, ve - v - 7, value) == 0) return true;
    }
    return false;
}

static bool applyLines(Target& t, const njson::Value& rule, const RuleState& st) {
    std::string text;
    if (!readTarget(t, &text)) return false;
    const std::string format = rule.getString("format", "ini");
    const bool quoted = format == "retroarch_cfg";
    const std::string section = quoted ? "" : rule.getString("section");
    const std::string mode = rule.getString("mode", "add");
    const std::string sep = rule.getString("separator", ",");
    const std::string assign = rule.getString("assign", " = ");
    const njson::Value* values = rule.find("values");
    if (!values || !values->isObject()) return false;
    const bool sticks = rule.getBool("stickClicks");
    const bool freeKey = rule.getBool("freeKey");
    const bool once = mode == "once" || mode == "onceIfDefault";
    const std::set<std::string> done = once ? onceDone(st, t.path) : std::set<std::string>();
    std::set<std::string> newly;
    std::map<std::string, std::string> owned = sticks ? stickOwned(st, t.path) : std::map<std::string, std::string>();
    const std::map<std::string, std::string> ownedBefore = owned;

    // A byte order mark (PPSSPP writes one) is kept, but not matched as part of the first line.
    const bool bom = text.compare(0, 3, kBom) == 0;
    std::vector<std::string> lines = toLines(bom ? text.substr(3) : text);
    // The section's lines: [begin, end). With no section, the lines before the first one.
    size_t begin = 0, end = lines.size();
    bool found = section.empty();
    for (size_t i = 0; i < lines.size(); i++) {
        const std::string t = trim(lines[i]);
        if (t.size() < 2 || t.front() != '[' || t.back() != ']') continue;
        if (found) { end = i; break; }
        if (t.substr(1, t.size() - 2) == section) { found = true; begin = i + 1; }
    }
    if (!found) {
        if (rule.getBool("onlyDefaults")) return true;   // the emulator writes the whole section
        if (sticks && st.comboOnSticks) {   // nothing of Nano's to take off
            if (!owned.empty()) stickRecord(st, t.path, {});
            return true;
        }
        lines.push_back("[" + section + "]");
        begin = end = lines.size();
    }
    bool changed = !found;
    for (const auto& kv : values->obj) {
        const std::string want = valueText(kv.second);
        bool present = false;
        size_t at = 0;
        std::string cur;
        for (size_t i = begin; i < end; i++) {
            size_t eq = lines[i].find('=');
            if (eq == std::string::npos || trim(lines[i].substr(0, eq)) != kv.first) continue;
            present = true; at = i;
            cur = trim(lines[i].substr(eq + 1));
            if (quoted && cur.size() >= 2 && cur.front() == '"' && cur.back() == '"') cur = cur.substr(1, cur.size() - 2);
            if (quoted && cur == "nul") cur.clear();   // RetroArch writes an unbound key as "nul"
            break;
        }
        // Whether another key of the section has this keycode (a 3DS button or another hotkey: the user's).
        auto takenElsewhere = [&](const std::string& code) {
            for (size_t i = begin; i < end && !code.empty(); i++) {
                const size_t eq = lines[i].find('=');
                if (eq == std::string::npos || trim(lines[i].substr(0, eq)) == kv.first) continue;
                if (bindCode(trim(lines[i].substr(eq + 1))) == code) return true;
            }
            return false;
        };
        if (sticks) {
            auto o = owned.find(kv.first);
            if (o != owned.end() && !(present && cur == o->second)) owned.erase(o);   // changed since: the user's
            // freeKey after the bind: the user put one of their own controls on the same button since
            // Nano bound it (Azahar keeps both, and its hotkey then swallows the button). Nano's comes off.
            if (!st.comboOnSticks && freeKey && present && owned.count(kv.first) && cur == want
                && takenElsewhere(bindCode(want))) {
                ALOGI("hotkeys: %s: %s taken off: keycode %s is now bound to something else", t.path.c_str(),
                      kv.first.c_str(), bindCode(want).c_str());
                lines[at] = kv.first + assign + (quoted ? "\"\"" : "");
                owned.erase(kv.first);
                changed = true;
                continue;
            }
            if (st.comboOnSticks) {
                // Nano's own bind, still as Nano made it: taken off while the combo is on the sticks.
                if (present && owned.count(kv.first) && cur == want) {
                    lines[at] = kv.first + assign + (quoted ? "\"\"" : "");
                    owned.erase(kv.first);
                    changed = true;
                }
                continue;
            }
        }
        if (freeKey && (!present || cur.empty())) {
            const std::string code = bindCode(want);
            if (takenElsewhere(code)) {
                ALOGI("hotkeys: %s: %s left unbound: keycode %s is bound to something else", t.path.c_str(),
                      kv.first.c_str(), code.c_str());
                continue;
            }
        }
        std::string v;
        const bool decided =
            mode == "onceIfDefault"
                ? onceIfDefaultValue(st, done, rule, kv.first, present, cur, want, &newly, &v)
                : once ? onceValue(st, done, recordKeyFor(rule, kv.first), present, cur, want,
                                   &newly, &v)
                       : wantValue(mode, sep, present, cur, want, &v);
        if (!decided) continue;
        if (sticks) owned[kv.first] = v;
        const std::string line = kv.first + assign + (quoted ? "\"" + v + "\"" : v);
        if (present) {
            lines[at] = line;
        } else {
            // After the section's last setting, so a blank line before the next section stays.
            size_t ins = end;
            while (ins > begin && trim(lines[ins - 1]).empty()) ins--;
            lines.insert(lines.begin() + ins, line);
            end++;
        }
        changed = true;
    }
    // A "once" setting is recorded before it is written: one that cannot be recorded is not written, so it
    // is never forced again run after run over the user's later pick (review: an unreadable or full sidecar).
    if (once && !newly.empty() && !onceRecordAll(st, t.path, done, newly)) return false;
    bool ok = true;
    if (changed) {
        if (bom) { if (lines.empty()) lines.push_back(""); lines[0] = kBom + lines[0]; }
        ok = writeLines(t, lines);
    }
    if (once && !newly.empty() && !ok) onceRestore(st, t.path, done);
    if (sticks && ok && owned != ownedBefore) stickRecord(st, t.path, owned);
    return ok;
}


// Flycast controller mappings: "bindN = <keycode>:<action>" lines under [digital], numbered from 0
// without gaps. Each wanted binding not there yet goes on the next number.
static bool applyFlycast(Target& t, const njson::Value& rule) {
    std::string text;
    if (!readTarget(t, &text)) return false;
    std::vector<std::string> lines = toLines(text);
    const njson::Value* binds = rule.find("binds");
    if (!binds || !binds->isArray()) return false;
    size_t sec = lines.size(), end = lines.size();
    for (size_t i = 0; i < lines.size(); i++) {
        const std::string t = trim(lines[i]);
        if (t == "[digital]") sec = i;
        else if (sec < lines.size() && i > sec && !t.empty() && t.front() == '[') { end = i; break; }
    }
    if (sec == lines.size()) { lines.push_back("[digital]"); sec = lines.size() - 1; end = lines.size(); }
    std::vector<std::string> have;
    int next = 0;
    for (size_t i = sec + 1; i < end; i++) {
        size_t eq = lines[i].find('=');
        const std::string k = eq == std::string::npos ? "" : trim(lines[i].substr(0, eq));
        if (k.compare(0, 4, "bind") != 0) continue;
        have.push_back(trim(lines[i].substr(eq + 1)));
        next = std::max(next, atoi(k.c_str() + 4) + 1);
    }
    bool changed = false;
    for (const auto& b : binds->arr) {
        const std::string want = valueText(b);
        // The keycode is already bound (to this action or to another one the user chose): leave it.
        const std::string kc = want.substr(0, want.find(':') + 1);
        if (std::any_of(have.begin(), have.end(), [&](const std::string& h) { return h.compare(0, kc.size(), kc) == 0; }))
            continue;
        size_t ins = end;
        while (ins > sec + 1 && trim(lines[ins - 1]).empty()) ins--;
        lines.insert(lines.begin() + ins, "bind" + std::to_string(next++) + " = " + want);
        end++;
        have.push_back(want);
        changed = true;
    }
    return !changed || writeLines(t, lines);
}

enum class XmlFind { kNone, kFound, kBroken };

// The entry with `nameAttr` in a SharedPreferences file: its lines, first to last (a text can hold line ends),
// and its value as the file has it. kBroken: it does not end, or is not written as Android writes one.
static XmlFind findXmlEntry(const std::vector<std::string>& lines, const std::string& nameAttr, size_t* first,
                            size_t* last, std::string* value) {
    value->clear();
    for (size_t i = 0; i < lines.size(); i++) {
        const std::string& l = lines[i];
        const size_t name = l.find(nameAttr);
        if (name == std::string::npos) continue;
        const size_t lt = l.rfind('<', name), gt = l.find('>', name);
        if (lt == std::string::npos || gt == std::string::npos) return XmlFind::kBroken;
        *first = *last = i;
        const size_t v = l.find("value=\"", lt);
        const bool attr = v != std::string::npos && v < gt;
        if (attr) *value = l.substr(v + 7, l.find('"', v + 7) - v - 7);
        if (l[gt - 1] == '/') return XmlFind::kFound;
        const std::string close = "</" + l.substr(lt + 1, l.find_first_of(" \t", lt) - lt - 1) + ">";
        std::string text = l.substr(gt + 1);
        size_t end = text.find(close);
        while (end == std::string::npos) {
            if (++*last >= lines.size()) return XmlFind::kBroken;
            const size_t from = text.size();
            text += "\n" + lines[*last];
            end = text.find(close, from);
        }
        if (!attr) *value = text.substr(0, end);
        return XmlFind::kFound;
    }
    return XmlFind::kNone;
}

// Android SharedPreferences XML: <int name="k" value="v" /> entries ("type": int, long, boolean)
// or <string name="k">v</string>.
static bool applyXmlPrefs(Target& t, const njson::Value& rule, const RuleState& st) {
    std::string text;
    if (!readTarget(t, &text)) return false;
    const std::string type = rule.getString("type", "string");
    const std::string mode = rule.getString("mode", "add");
    const bool once = (mode == "once" || mode == "onceIfDefault") && type != "set";
    const std::set<std::string> done = once ? onceDone(st, t.path) : std::set<std::string>();
    std::set<std::string> newly;
    const njson::Value* values = rule.find("values");
    const njson::Value* unique = rule.find("unique");
    if (!values || !values->isObject()) return false;
    const bool sticks = rule.getBool("stickClicks");
    std::map<std::string, std::string> owned = sticks ? stickOwned(st, t.path) : std::map<std::string, std::string>();
    const std::map<std::string, std::string> ownedBefore = owned;
    std::vector<std::string> lines = toLines(text);
    for (auto& l : lines)
        if (trim(l) == "<map />" || trim(l) == "<map/>") {   // how Android writes a file with no settings
            l = "<map>";
            lines.push_back("</map>");
            break;
        }
    bool changed = false;
    for (const auto& kv : values->obj) {
        const std::string want = xmlEscape(valueText(kv.second));
        const std::string nameAttr = "name=\"" + xmlEscape(kv.first) + "\"";
        size_t at = 0, last = 0;
        std::string cur;
        const XmlFind found = findXmlEntry(lines, nameAttr, &at, &last, &cur);
        if (found == XmlFind::kBroken) {
            ALOGW("provision: %s: %s is not written as Android writes it; left alone", t.path.c_str(), kv.first.c_str());
            return false;
        }
        const bool present = found == XmlFind::kFound;
        if (sticks) {
            auto o = owned.find(kv.first);
            if (o != owned.end() && !(present && cur == o->second)) owned.erase(o);   // changed since: the user's
            if (st.comboOnSticks) {
                // Nano's own bind, still as Nano made it: its entry goes, which is how these apps unbind.
                if (present && owned.count(kv.first) && cur == want) {
                    lines.erase(lines.begin() + at, lines.begin() + last + 1);
                    owned.erase(kv.first);
                    changed = true;
                }
                continue;
            }
        }
        // An int keycode of 0 (KEYCODE_UNKNOWN) is unbound. A string set is only ever added.
        if (present && type == "int" && cur == "0") cur.clear();
        std::string v;
        if (type == "set") {
            if (present) continue;
            v = want;
        } else if (mode == "onceIfDefault"
                       ? !onceIfDefaultValue(st, done, rule, kv.first, present, cur, want,
                                             &newly, &v)
                       : once ? !onceValue(st, done, recordKeyFor(rule, kv.first), present, cur,
                                           want, &newly, &v)
                              : !wantValue(mode, ",", present, cur, want, &v)) {
            continue;
        }
        if (valueTakenElsewhere(lines, unique, xmlEscape(kv.first), v)) {
            ALOGI("hotkeys: %s: %s left unset, its key %s is already bound to something else", t.path.c_str(),
                  kv.first.c_str(), v.c_str());
            newly.erase(recordKeyFor(rule, kv.first));  // not written: not recorded, tried again
            continue;
        }
        const std::string line = type == "string" ? "    <string " + nameAttr + ">" + v + "</string>"
            : type == "set" ? "    <set " + nameAttr + "><string>" + v + "</string></set>"
            : "    <" + type + " " + nameAttr + " value=\"" + v + "\" />";
        if (present) {
            lines[at] = line;
            lines.erase(lines.begin() + at + 1, lines.begin() + last + 1);
        } else {
            size_t end = lines.size();
            for (size_t i = 0; i < lines.size(); i++) if (lines[i].find("</map>") != std::string::npos) { end = i; break; }
            if (end == lines.size()) return false;
            lines.insert(lines.begin() + end, line);
        }
        if (sticks) owned[kv.first] = v;
        changed = true;
    }
    if (once && !newly.empty() && !onceRecordAll(st, t.path, done, newly)) return false;
    const bool ok = !changed || writeLines(t, lines);
    if (once && !newly.empty() && !ok) onceRestore(st, t.path, done);
    if (sticks && ok && owned != ownedBefore) stickRecord(st, t.path, owned);
    return ok;
}

// A JSON object's top-level string keys ("format": "json_keys"): "once"
// (Joey64's files/video/all.json "shader") or "onceIfDefault" (its
// connecting.json "ask": Never only where it still says Every, or is
// missing/empty). A file that is not a JSON object is left alone and
// nothing is recorded, so a file the app later writes properly is still
// done; the rest of it is kept. A non-string value is the user's: recorded,
// never replaced.
static bool applyJsonKeys(Target& t, const njson::Value& rule, const RuleState& st) {
    std::string text;
    njson::Value root;
    const std::string mode = rule.getString("mode");
    if (mode != "once" && mode != "onceIfDefault") return false;
    if (!readTarget(t, &text) || !njson::parse(text, &root) || !root.isObject()) return false;
    const njson::Value* values = rule.find("values");
    if (!values || !values->isObject()) return false;
    const std::set<std::string> done = onceDone(st, t.path);
    std::set<std::string> newly;
    bool changed = false;
    for (const auto& kv : values->obj) {
        const std::string want = valueText(kv.second);
        const njson::Value* cur = root.find(kv.first);
        const bool present = cur && cur->isString();
        std::string v;
        const bool decided =
            mode == "onceIfDefault"
                ? onceIfDefaultValue(st, done, rule, kv.first, present,
                                     present ? cur->str : std::string(), want, &newly, &v)
                : onceValue(st, done, recordKeyFor(rule, kv.first), present,
                            present ? cur->str : std::string(), want, &newly, &v);
        if (!decided) continue;
        if (cur && !cur->isString()) continue;  // recorded above, value stands
        root.set(kv.first) = njson::Value::makeString(v);
        changed = true;
    }
    if (!newly.empty() && !onceRecordAll(st, t.path, done, newly)) return false;
    const bool ok = !changed || writeLines(t, {njson::serialize(root, true)});
    if (!newly.empty() && !ok) onceRestore(st, t.path, done);
    return ok;
}

// A whole ini section ("format": "ini_section", mode "onceIfDefault":
// Dolphin's [GCPadN] / [WiimoteN], padmerge56 section 15.3). Written once,
// and only where the section is missing, already equals the wanted section,
// or is Dolphin's own default section: nothing but Device/Source/Rumble
// lines, with Source still None (0) or the wanted value and Rumble/Motor
// still Dolphin's LoadDefaults value (the Device Sensors motor, as a used
// install's [GCPad1] is saved) or the wanted value. Anything else -- bind
// keys, a Real Wii Remote Source, a rumble the user chose -- is the user's:
// recorded and left exactly as it is, in particular only its Device line
// is NOT migrated here (that is the slots56 migration's job). Other
// sections are kept.
static bool applyIniSection(Target& t, const njson::Value& rule, const RuleState& st) {
    std::string text;
    if (!readTarget(t, &text)) return false;
    const std::string section = rule.getString("section");
    const njson::Value* values = rule.find("values");
    if (section.empty() || !values || !values->isObject() || values->obj.empty()) return false;
    const std::set<std::string> done = onceDone(st, t.path);
    const std::string rec = recordKeyFor(rule, "@section");
    if (st.sidecar.empty() || done.count(rec)) return true;   // nothing to do, as for every "once" rule
    const bool bom = text.compare(0, 3, kBom) == 0;
    std::vector<std::string> lines = toLines(bom ? text.substr(3) : text);
    size_t begin = lines.size(), end = lines.size();
    for (size_t i = 0; i < lines.size(); i++) {
        const std::string tr = trim(lines[i]);
        if (tr.size() < 2 || tr.front() != '[' || tr.back() != ']') continue;
        if (begin != lines.size()) { end = i; break; }
        if (tr.substr(1, tr.size() - 2) == section) begin = i;
    }
    bool write = begin == lines.size();  // missing section
    if (!write) {
        write = true;
        std::map<std::string, std::string> have;
        for (size_t i = begin + 1; i < end; i++) {
            const std::string tr = trim(lines[i]);
            if (tr.empty() || tr[0] == ';' || tr[0] == '#') continue;
            const size_t eq = tr.find('=');
            if (eq == std::string::npos) { write = false; break; }
            have[trim(tr.substr(0, eq))] = trim(tr.substr(eq + 1));
        }
        if (write) {
            bool defaultSection = true;
            bool equals = have.size() == values->obj.size();
            for (const auto& kv : have) {
                const njson::Value* want = values->find(kv.first);
                const std::string wantText = want ? valueText(*want) : std::string();
                if (!want || wantText != kv.second) equals = false;
                if (kv.first == "Device") continue;
                if (kv.first == "Source" && (kv.second == "0" || kv.second == wantText)) continue;
                if (kv.first == "Rumble/Motor" &&
                    (kv.second == "`Android/0/Device Sensors:Motor 0`" || kv.second == wantText))
                    continue;
                defaultSection = false;
            }
            write = defaultSection && !equals;
            if (equals) write = false;  // already ours: record, no rewrite
        }
    }
    std::set<std::string> newly{rec};
    if (!onceRecordAll(st, t.path, done, newly)) return false;
    if (!write) return true;
    std::vector<std::string> sectionLines;
    sectionLines.push_back("[" + section + "]");
    for (const auto& kv : values->obj)
        sectionLines.push_back(kv.first + " = " + valueText(kv.second));
    std::vector<std::string> out;
    if (begin == lines.size()) {
        out = lines;
        if (!out.empty() && !trim(out.back()).empty()) out.push_back("");
        out.insert(out.end(), sectionLines.begin(), sectionLines.end());
    } else {
        out.insert(out.end(), lines.begin(), lines.begin() + begin);
        out.insert(out.end(), sectionLines.begin(), sectionLines.end());
        out.insert(out.end(), lines.begin() + end, lines.end());
    }
    if (bom) {
        if (out.empty()) out.push_back("");
        out[0] = kBom + out[0];
    }
    const bool ok = writeLines(t, out);
    if (!ok) onceRestore(st, t.path, done);
    return ok;
}

// Joey64's files/controls/all.json ("format": "json_players", mode
// "onceIfDefault", padmerge56 section 15.7): each player still on the
// built-in pad (player 1) or on none (players 2-4), or missing from the
// list, is bound to its Thimsy Player slot by descriptor; a player the
// user set to another pad keeps it. A bound player also gets the rule's
// full button map and stick for whatever it does not already name, so an
// appended player is complete in the file itself and does not rest on
// Joey64 filling its defaults in (it does today, ControlsModel.fromJson's
// fallback, but the file should not need it; PR #145 review, thread 25).
// Buttons the file names -- a cleared one ("") included -- the stick it
// names and unknown fields are preserved. Recorded per player either
// way. A missing or unparsable file is left alone and nothing recorded
// (no template: see validRule).
static bool applyJsonPlayers(Target& t, const njson::Value& rule, const RuleState& st) {
    std::string text;
    njson::Value root;
    if (!readTarget(t, &text) || !njson::parse(text, &root) || !root.isObject()) return false;
    const njson::Value* players = rule.find("players");
    if (!players || !players->isArray()) return false;
    njson::Value* list = nullptr;
    for (auto& kv : root.obj)
        if (kv.first == "players") list = &kv.second;
    if (!list) {
        root.set("players") = njson::Value::makeArray();
        for (auto& kv : root.obj)
            if (kv.first == "players") list = &kv.second;
    }
    if (!list || !list->isArray()) return false;
    const std::set<std::string> done = onceDone(st, t.path);
    std::set<std::string> newly;
    bool changed = false;
    for (size_t i = 0; i < players->arr.size(); ++i) {
        const std::string rec = recordKeyFor(rule, "player" + std::to_string(i + 1));
        if (st.sidecar.empty() || done.count(rec)) continue;
        newly.insert(rec);
        while (list->arr.size() <= i) list->arr.push_back(njson::Value::makeObject());
        njson::Value& entry = list->arr[i];
        if (!entry.isObject()) continue;  // recorded, left as the user/app made it
        const njson::Value* dev = entry.find("device");
        std::string kind, descriptor;
        if (dev && dev->isObject()) {
            kind = dev->getString("kind");
            descriptor = dev->getString("descriptor");
        } else if (dev && dev->isString()) {
            kind = dev->str;
        }
        const bool fillable = !dev || dev->isNull() || kind == "none" ||
                              (i == 0 && kind == "builtin") ||
                              (kind == "pad" && descriptor.empty());
        if (!fillable) continue;
        njson::Value device = njson::Value::makeObject();
        device.set("kind") = njson::Value::makeString("pad");
        device.set("descriptor") = njson::Value::makeString(players->arr[i].getString("descriptor"));
        device.set("name") = njson::Value::makeString(players->arr[i].getString("name"));
        entry.set("device") = device;
        if (const njson::Value* want = players->arr[i].find("buttons")) {
            njson::Value* buttons = nullptr;
            for (auto& kv : entry.obj)
                if (kv.first == "buttons") buttons = &kv.second;
            if (!buttons || !buttons->isObject()) {
                entry.set("buttons") = njson::Value::makeObject();
                for (auto& kv : entry.obj)
                    if (kv.first == "buttons") buttons = &kv.second;
            }
            for (const auto& kv : want->obj)
                if (!buttons->find(kv.first)) buttons->set(kv.first) = kv.second;
        }
        const std::string stick = players->arr[i].getString("stick");
        if (!stick.empty() && !entry.find("stick"))
            entry.set("stick") = njson::Value::makeString(stick);
        changed = true;
    }
    if (!newly.empty() && !onceRecordAll(st, t.path, done, newly)) return false;
    const bool ok = !changed || writeLines(t, {njson::serialize(root, true)});
    if (!newly.empty() && !ok) onceRestore(st, t.path, done);
    return ok;
}

// hakuX's files/controllers.json ("format": "json_slots", mode
// "onceIfDefault", padmerge56 section 15.8): each slot still in "auto"
// mode (or missing) is bound to its Thimsy Player slot; "device" and
// "off" slots, and unknown fields, stay. The rule's template is the
// complete four-slot file, made by provisionFile when the file is missing;
// an existing unparsable file is left alone and nothing recorded.
// Recorded per slot either way.
static bool applyJsonSlots(Target& t, const njson::Value& rule, const RuleState& st) {
    std::string text;
    njson::Value root;
    if (!readTarget(t, &text) || !njson::parse(text, &root) || !root.isObject()) return false;
    const njson::Value* slots = rule.find("slots");
    if (!slots || !slots->isArray()) return false;
    njson::Value* list = nullptr;
    for (auto& kv : root.obj)
        if (kv.first == "slots") list = &kv.second;
    if (!list) {
        root.set("slots") = njson::Value::makeArray();
        for (auto& kv : root.obj)
            if (kv.first == "slots") list = &kv.second;
    }
    if (!list || !list->isArray()) return false;
    const std::set<std::string> done = onceDone(st, t.path);
    std::set<std::string> newly;
    bool changed = false;
    for (size_t i = 0; i < slots->arr.size(); ++i) {
        const std::string rec = recordKeyFor(rule, "slot" + std::to_string(i + 1));
        if (st.sidecar.empty() || done.count(rec)) continue;
        newly.insert(rec);
        while (list->arr.size() <= i) list->arr.push_back(njson::Value::makeObject());
        njson::Value& entry = list->arr[i];
        if (!entry.isObject()) continue;
        const std::string mode = entry.getString("mode");
        if (!mode.empty() && mode != "auto") continue;  // device/off: the user's
        entry.set("mode") = njson::Value::makeString(slots->arr[i].getString("mode"));
        entry.set("key") = njson::Value::makeString(slots->arr[i].getString("key"));
        entry.set("name") = njson::Value::makeString(slots->arr[i].getString("name"));
        changed = true;
    }
    if (!newly.empty() && !onceRecordAll(st, t.path, done, newly)) return false;
    const bool ok = !changed || writeLines(t, {njson::serialize(root, true)});
    if (!newly.empty() && !ok) onceRestore(st, t.path, done);
    return ok;
}

// melonDS for Android (WatermelonDS) controller_config.json: {"inputMapper": [{"input": NAME,
// "assignment": {...}}]}. Each wanted input with no assignment gets its key, unless the key is
// already bound to something else.
static bool applyMelonds(Target& t, const njson::Value& rule, const RuleState& st) {
    std::string text;
    njson::Value root;
    if (!readTarget(t, &text) || !njson::parse(text, &root) || !root.isObject()) return false;
    const njson::Value* binds = rule.find("binds");
    njson::Value* mapper = nullptr;
    for (auto& kv : root.obj) if (kv.first == "inputMapper") mapper = &kv.second;
    if (!binds || !binds->isObject() || !mapper || !mapper->isArray()) return false;
    // A key is taken when an input has it as its assignment or its alternate one, as a key or in a
    // chord (its key or the key held with it; InputConfigDto: "key", "chord" with modifierKeyCode,
    // and a type-less entry with a keyCode reads as a key).
    auto usesKey = [](const njson::Value& e, int kc) {
        for (const char* which : {"assignment", "altAssignment"}) {
            const njson::Value* a = e.find(which);
            if (!a || !a->isObject()) continue;
            const std::string type = a->getString("type", a->find("keyCode") ? "key" : "none");
            if ((type == "key" || type == "chord") && a->getInt("keyCode", -1) == kc) return true;
            if (type == "chord" && a->getInt("modifierKeyCode", -1) == kc) return true;
        }
        return false;
    };
    // The plain key of an input's assignment or alternate one (-1 none): Nano's own "stickClicks" binds
    // are recognised by it.
    auto keyIn = [](const njson::Value& e, const char* field) {
        const njson::Value* a = e.find(field);
        return a && a->isObject() && a->getString("type") == "key" ? a->getInt("keyCode", -1) : -1;
    };
    const bool sticks = rule.getBool("stickClicks");
    std::map<std::string, std::string> owned = sticks ? stickOwned(st, t.path) : std::map<std::string, std::string>();
    const std::map<std::string, std::string> ownedBefore = owned;
    bool changed = false;
    for (const auto& kv : binds->obj) {
        const int kc = atoi(valueText(kv.second).c_str());
        njson::Value* entry = nullptr;
        for (auto& e : mapper->arr) if (e.getString("input") == kv.first) entry = &e;
        if (sticks) {
            // Nano's bind as Nano makes it: this key, from any controller (no deviceId).
            const njson::Value* dev = entry ? entry->find("assignment") : nullptr;
            dev = dev && dev->isObject() ? dev->find("deviceId") : nullptr;
            const bool asNanos = entry && keyIn(*entry, "assignment") == kc && (!dev || dev->isNull());
            auto o = owned.find(kv.first);
            if (o != owned.end() && !(asNanos && o->second == std::to_string(kc))) owned.erase(o);   // the user's now
            // The user put another input on the same key since Nano bound it (WatermelonDS's keyToInput
            // takes one input per key; a chord with it as either key too): Nano's comes off, so the key
            // does what the user chose.
            if (!st.comboOnSticks && asNanos && owned.count(kv.first)
                && std::any_of(mapper->arr.begin(), mapper->arr.end(), [&](const njson::Value& e) {
                       return &e != entry && usesKey(e, kc);
                   })) {
                ALOGI("hotkeys: %s: %s taken off: key %d is now bound to something else", t.path.c_str(),
                      kv.first.c_str(), kc);
                njson::Value none = njson::Value::makeObject();
                none.set("type") = njson::Value::makeString("none");
                entry->set("assignment") = none;
                owned.erase(kv.first);
                changed = true;
                continue;
            }
            if (st.comboOnSticks) {
                if (asNanos && owned.count(kv.first)) {
                    njson::Value none = njson::Value::makeObject();
                    none.set("type") = njson::Value::makeString("none");
                    entry->set("assignment") = none;
                    owned.erase(kv.first);
                    changed = true;
                }
                continue;
            }
        }
        if (std::any_of(mapper->arr.begin(), mapper->arr.end(), [&](const njson::Value& e) { return usesKey(e, kc); }))
            continue;
        if (entry) {
            const njson::Value* a = entry->find("assignment");
            if (a && a->getString("type", "none") != "none") continue;
        } else {
            mapper->arr.push_back(njson::Value::makeObject());
            entry = &mapper->arr.back();
            entry->set("input") = njson::Value::makeString(kv.first);
            njson::Value& alt = entry->set("altAssignment");
            alt = njson::Value::makeObject();
            alt.set("type") = njson::Value::makeString("none");
        }
        njson::Value a = njson::Value::makeObject();
        a.set("type") = njson::Value::makeString("key");
        a.set("deviceId") = njson::Value();
        a.set("keyCode") = njson::Value::makeNumber(kc);
        entry->set("assignment") = a;
        if (sticks) owned[kv.first] = std::to_string(kc);
        changed = true;
    }
    const bool ok = !changed || writeLines(t, {njson::serialize(root, false)});
    if (sticks && ok && owned != ownedBefore) stickRecord(st, t.path, owned);
    return ok;
}


bool isAppDataRoot(const std::string& dir) {
    std::string d;   // as openTarget walks it: no empty or "." parts
    for (size_t from = 0; from < dir.size();) {
        const size_t to = std::min(dir.find('/', from), dir.size());
        const std::string part = dir.substr(from, to - from);
        if (!part.empty() && part != ".") d += "/" + part;
        from = to + 1;
    }
    if (d.empty() || d == "/data" || d == "/data/data" || d == "/data/user" || d == "/data/user_de") return true;
    for (const char* top : {"/data/user/", "/data/user_de/"}) {
        const size_t n = strlen(top);
        if (d.compare(0, n, top) == 0 && d.size() > n && d.find_first_not_of("0123456789", n) == std::string::npos)
            return true;
    }
    return false;
}

bool makeLastFolder(const std::string& path) {
    Target parent;   // the folder to make, as a "file" in its parent
    if (!openTarget(path, &parent)) return false;
    struct stat st;
    if (fstatat(parent.dfd, parent.name.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0) return false;   // a link or other
    if (errno != ENOENT || mkdirat(parent.dfd, parent.name.c_str(), 0700) != 0) return false;
    const int fd = openat(parent.dfd, parent.name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    bool ok = fd >= 0;
    if (ok && fchown(fd, parent.dirSt.st_uid, parent.dirSt.st_gid) != 0) ok = false;
    if (ok && fchmod(fd, parent.dirSt.st_mode & 0777) != 0) ok = false;
    if (ok && !copyFolderLabel(parent.dfd, fd)) ok = false;
    if (fd >= 0) close(fd);
    if (!ok) {
        ALOGW("hotkeys: could not set up the folder %s; left for next time", path.c_str());
        unlinkat(parent.dfd, parent.name.c_str(), AT_REMOVEDIR);
        return false;
    }
    ALOGI("hotkeys: made the folder %s", path.c_str());
    return true;
}

int mkdirLevels(const njson::Value& rule) {
    const njson::Value* m = rule.find("mkdir");
    if (!m) return 0;
    if (m->isBool()) return m->b ? 1 : 0;
    return std::max(0, std::min(3, m->asInt(0)));
}

bool folderThere(const std::string& dir) {
    Target t;
    return openTarget(dir + "/x", &t);   // the folder of ".../x", opened as provisionFile opens it
}

bool makeFolders(const std::string& dir, int levels) {
    std::vector<std::string> missing;
    std::string d = dir;
    while (!folderThere(d)) {
        const size_t slash = d.rfind('/');
        if ((int)missing.size() >= levels || slash == std::string::npos || slash == 0) return false;
        if (isAppDataRoot(d) || isAppDataRoot(d.substr(0, slash))) {   // the app's own folder: Android's
            ALOGW("hotkeys: %s is an app's own folder or above it; not made", d.c_str());
            return false;
        }
        missing.push_back(d);
        d = d.substr(0, slash);
    }
    for (auto it = missing.rbegin(); it != missing.rend(); ++it)
        if (!makeLastFolder(*it)) return false;
    return true;
}

bool requirementMet(const njson::Value& rule, const RuleState& st) {
    const njson::Value* req = rule.find("requires");
    if (!req) return true;
    const std::string file = st.expandPath ? st.expandPath(req->getString("file")) : req->getString("file");
    const std::string want = trim(req->getString("line"));
    const std::string part = req->getString("contains");
    Target t;
    std::string text;
    if (file.empty() || (want.empty() && part.empty()) || !openTarget(file, &t) || !readTarget(t, &text)) return false;
    for (const auto& l : toLines(text))
        if (want.empty() ? l.find(part) != std::string::npos : trim(l) == want) return true;
    return false;
}

// Whether every value of the rule's "while" stands in its file (NanoProvisionFile.h).
static bool whileMet(const std::string& path, const njson::Value& rule) {
    const njson::Value* w = rule.find("while");
    const njson::Value* values = w ? w->find("values") : nullptr;
    if (!values) return true;
    Target t;
    std::string text;
    if (!openTarget(path.substr(0, path.rfind('/') + 1) + w->getString("file"), &t) || !readTarget(t, &text)) return true;
    const std::vector<std::string> lines = toLines(text);
    for (const auto& kv : values->obj) {
        size_t first = 0, last = 0;
        std::string cur;
        if (findXmlEntry(lines, "name=\"" + xmlEscape(kv.first) + "\"", &first, &last, &cur) == XmlFind::kFound
            && std::fabs(strtod(cur.c_str(), nullptr) - kv.second.num) > 1e-4)
            return false;
    }
    return true;
}

bool provisionFile(const std::string& path, const njson::Value& rule, const RuleState& given) {
    RuleState st = given;
    if (!whileMet(path, rule)) st.comboOnSticks = true;
    // No slot devices with Controller Enable off: a player rule neither writes nor records, so it
    // provisions when the setting goes on.
    if (!st.controllerEnable && playerRule(rule)) return true;
    const bool onceRule = ruleRecordsOnce(rule);
    // Done already: not even its "requires" file is read again (shared storage, at every launch). The record is
    // never cleared by a missing file (review round 3: at boot app data and storage are not mounted yet, and a
    // card can be out, so "missing" would re-force the setting over the user's pick): after a Clear Data or a
    // reinstall the app keeps its own default. The microSD settings sync putting an old copy in the file's
    // place is the one exception (nanohotkeys::restoreSettings).
    if (onceRule && onceSettled(st, path, rule)) return true;
    if (!requirementMet(rule, st)) return true;   // not yet: a later run applies it
    Target t;
    if (!openTarget(path, &t)) {
        const int levels = mkdirLevels(rule);
        if (levels == 0 || rule.getString("template").empty()) return false;
        const size_t slash = path.rfind('/');
        if (slash == std::string::npos || !makeFolders(path.substr(0, slash), levels) || !openTarget(path, &t))
            return false;
    }
    t.syncFolder = onceRule;
    struct stat stt;
    const std::string format = rule.getString("format", "ini");
    // An app stopped while it saved its preferences leaves "<file>.bak", which Android puts back over the file at
    // the app's next start: a setting written now would be lost, and a "once" one recorded for good. Next run.
    if (format == "xml_prefs" && fstatat(t.dfd, (t.name + ".bak").c_str(), &stt, AT_SYMLINK_NOFOLLOW) == 0) {
        ALOGI("provision: %s was being saved when its app stopped; left for next time", path.c_str());
        return false;
    }
    // A missing file is the emulator's to create, unless the rule brings a starting file (the emulator's
    // folder exists, so it has been set up). "onceFile" (owner54-6: RetroArch's global shader presets): the
    // starting file is made once, recorded as "@file" under "<file>#once", also when the file was there
    // already, so one the user deletes (RetroArch's way to remove a preset) stays gone.
    const bool onceFile = rule.getBool("onceFile");
    std::set<std::string> doneBefore;
    if (onceFile) {
        // Recorded first (also when the file is there already): a file that cannot be recorded is not made.
        if (st.sidecar.empty()) return true;   // no record, nothing made (by design)
        doneBefore = onceDone(st, path);
        if (doneBefore.count("@file")) return true;
        std::set<std::string> all = doneBefore;
        all.insert("@file");
        if (!onceRecord(st, path, all)) return false;
    }
    bool madeNow = false;
    if (fstatat(t.dfd, t.name.c_str(), &stt, AT_SYMLINK_NOFOLLOW) != 0) {
        const std::string tmpl = rule.getString("template");
        const bool missing = errno == ENOENT;
        // A player rule's template (Dolphin's GCPadNew.ini, "[GCPadN]") is only the section header that
        // the rule then fills: with no sidecar to record it in, the fill would not happen and the file
        // would be left holding an empty player section, so nothing is made (padmerge56 review 3, PE-3).
        if (!tmpl.empty() && missing && playerRule(rule) && st.sidecar.empty()) return true;
        if (tmpl.empty() || !missing || !writeLines(t, toLines(tmpl), true)) {
            if (onceFile) onceRestore(st, path, doneBefore);   // not made: tried again next run
            return false;
        }
        madeNow = true;
    }
    if (onceFile) return true;
    if (format == "ini" || format == "retroarch_cfg") return applyLines(t, rule, st);
    if (format == "ini_section") {
        // A file made from the template a moment ago that the section could not be written to (the
        // record or the write failed) is taken away again: Dolphin must not find an empty player
        // section, which it reads as an unplugged pad; the next run makes it again.
        if (applyIniSection(t, rule, st)) return true;
        if (madeNow) unlinkat(t.dfd, t.name.c_str(), 0);
        return false;
    }
    if (format == "flycast_mapping") return applyFlycast(t, rule);
    if (format == "xml_prefs") return applyXmlPrefs(t, rule, st);
    if (format == "melonds_mapper") return applyMelonds(t, rule, st);
    if (format == "json_keys") return applyJsonKeys(t, rule, st);
    if (format == "json_players") return applyJsonPlayers(t, rule, st);
    if (format == "json_slots") return applyJsonSlots(t, rule, st);
    ALOGW("provision: %s: unknown provision format %s", path.c_str(), format.c_str());
    return false;
}
bool provisionFile(const std::string& path, const njson::Value& rule) {
    return provisionFile(path, rule, RuleState());
}


njson::Value iniSetRule(const std::string& section,
                        const std::vector<std::pair<std::string, std::string>>& values) {
    njson::Value rule = njson::Value::makeObject();
    rule.set("format") = njson::Value::makeString("ini");
    rule.set("section") = njson::Value::makeString(section);
    rule.set("mode") = njson::Value::makeString("set");
    rule.set("template") = njson::Value::makeString("[" + section + "]");
    njson::Value v = njson::Value::makeObject();
    for (const auto& kv : values) v.set(kv.first) = njson::Value::makeString(kv.second);
    rule.set("values") = v;
    return rule;
}

bool provisionFileLocked(const std::string& lockPath, const std::string& path,
                         const std::vector<njson::Value>& rules, bool* locked) {
    if (locked) *locked = false;
    const int lock = open(lockPath.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (lock < 0) return false;
    if (flock(lock, LOCK_EX) != 0) {
        close(lock);
        return false;
    }
    if (locked) *locked = true;
    bool all = true;
    for (const njson::Value& rule : rules)
        if (!provisionFile(path, rule)) all = false;   // the rest are still tried, as before
    close(lock);   // releases the lock
    return all;
}

}  // namespace nanoprovision
}  // namespace android
