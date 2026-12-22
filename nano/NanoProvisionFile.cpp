#include "NanoProvisionFile.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/xattr.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include <utils/Log.h>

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
    for (const auto& l : lines) fprintf(o, "%s\n", l.c_str());
    bool ok = fflush(o) == 0 && !ferror(o) && fsync(fileno(o)) == 0;
    struct stat mine;
    if (fstat(fileno(o), &mine) == 0) {
        if ((mine.st_uid != t.dirSt.st_uid || mine.st_gid != t.dirSt.st_gid)
            && fchown(fileno(o), t.dirSt.st_uid, t.dirSt.st_gid) != 0)
            ALOGW("provision: chown %s failed", t.path.c_str());
        const mode_t mode = haveBefore ? (t.readSt.st_mode & 0666) : 0660;
        if ((mine.st_mode & 07777) != mode) fchmod(fileno(o), mode);
    }
    if (!copyFolderLabel(t.dfd, fileno(o))) ALOGW("provision: label %s failed: %s", t.path.c_str(), strerror(errno));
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

static std::set<std::string> onceDone(const RuleState& st, const std::string& path) {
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
static void onceRestore(const RuleState& st, const std::string& path, const std::set<std::string>& done) {
    if (done.empty()) nanoowned::forgetFile(st.sidecar, onceRecordKey(path));
    else onceRecord(st, path, done);
}

// Every key of a "once" rule (or the file of an "onceFile" one) set once already: the rule has nothing left to do.
static bool onceSettled(const RuleState& st, const std::string& path, const njson::Value& rule) {
    if (st.sidecar.empty()) return false;
    const std::set<std::string> done = onceDone(st, path);
    if (rule.getBool("onceFile")) return done.count("@file") > 0;
    const njson::Value* values = rule.find("values");
    if (!values || !values->isObject() || values->obj.empty()) return false;
    for (const auto& kv : values->obj)
        if (!done.count(rule.getString("format") == "xml_prefs" ? xmlEscape(kv.first) : kv.first)) return false;
    return true;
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
    const bool once = mode == "once";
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
        if (once ? !onceValue(st, done, kv.first, present, cur, want, &newly, &v)
                 : !wantValue(mode, sep, present, cur, want, &v))
            continue;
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

// Android SharedPreferences XML: <int name="k" value="v" /> entries ("type": int, long, boolean)
// or <string name="k">v</string>.
static bool applyXmlPrefs(Target& t, const njson::Value& rule, const RuleState& st) {
    std::string text;
    if (!readTarget(t, &text)) return false;
    const std::string type = rule.getString("type", "string");
    const std::string mode = rule.getString("mode", "add");
    const bool once = mode == "once" && type != "set";
    const std::set<std::string> done = once ? onceDone(st, t.path) : std::set<std::string>();
    std::set<std::string> newly;
    const njson::Value* values = rule.find("values");
    const njson::Value* unique = rule.find("unique");
    if (!values || !values->isObject()) return false;
    std::vector<std::string> lines = toLines(text);
    bool changed = false;
    for (const auto& kv : values->obj) {
        const std::string want = xmlEscape(valueText(kv.second));
        const std::string nameAttr = "name=\"" + xmlEscape(kv.first) + "\"";
        bool present = false;
        size_t at = 0;
        std::string cur;
        for (size_t i = 0; i < lines.size(); i++) {
            if (lines[i].find(nameAttr) == std::string::npos) continue;
            present = true; at = i;
            size_t v = lines[i].find("value=\"");
            if (v != std::string::npos) {
                v += 7;
                cur = lines[i].substr(v, lines[i].find('"', v) - v);
            } else {
                size_t a = lines[i].find('>'), b = lines[i].find("</");
                if (a != std::string::npos && b != std::string::npos && b > a) cur = lines[i].substr(a + 1, b - a - 1);
            }
            break;
        }
        // An int keycode of 0 (KEYCODE_UNKNOWN) is unbound. A string set is only ever added.
        if (present && type == "int" && cur == "0") cur.clear();
        std::string v;
        if (type == "set") {
            if (present) continue;
            v = want;
        } else if (once ? !onceValue(st, done, xmlEscape(kv.first), present, cur, want, &newly, &v)
                        : !wantValue(mode, ",", present, cur, want, &v)) {
            continue;
        }
        if (valueTakenElsewhere(lines, unique, xmlEscape(kv.first), v)) {
            ALOGI("hotkeys: %s: %s left unset, its key %s is already bound to something else", t.path.c_str(),
                  kv.first.c_str(), v.c_str());
            continue;
        }
        const std::string line = type == "string" ? "    <string " + nameAttr + ">" + v + "</string>"
            : type == "set" ? "    <set " + nameAttr + "><string>" + v + "</string></set>"
            : "    <" + type + " " + nameAttr + " value=\"" + v + "\" />";
        if (present) {
            lines[at] = line;
        } else {
            size_t end = lines.size();
            for (size_t i = 0; i < lines.size(); i++) if (lines[i].find("</map>") != std::string::npos) { end = i; break; }
            if (end == lines.size()) return false;
            lines.insert(lines.begin() + end, line);
        }
        changed = true;
    }
    if (once && !newly.empty() && !onceRecordAll(st, t.path, done, newly)) return false;
    const bool ok = !changed || writeLines(t, lines);
    if (once && !newly.empty() && !ok) onceRestore(st, t.path, done);
    return ok;
}

// owner54-6: a JSON object's top-level string keys ("format": "json_keys"), only as "once" (Joey64's
// files/video/all.json "shader"). A file that is not a JSON object is left alone; the rest of it is kept.
static bool applyJsonKeys(Target& t, const njson::Value& rule, const RuleState& st) {
    std::string text;
    njson::Value root;
    if (rule.getString("mode") != "once") return false;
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
        if (!onceValue(st, done, kv.first, present, present ? cur->str : std::string(), want, &newly, &v)) continue;
        root.set(kv.first) = njson::Value::makeString(v);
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
    std::string d = dir;
    while (d.size() > 1 && d.back() == '/') d.pop_back();
    if (d.empty() || d == "/" || d == "/data" || d == "/data/data" || d == "/data/user" || d == "/data/user_de") return true;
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

bool provisionFile(const std::string& path, const njson::Value& rule, const RuleState& st) {
    const bool onceRule = rule.getString("mode") == "once" || rule.getBool("onceFile");
    // Done already: not even its "requires" file is read again (shared storage, at every launch). The record is
    // never cleared by a missing file (review round 3: at boot app data and storage are not mounted yet, and a
    // card can be out, so "missing" would re-force the setting over the user's pick): after a Clear Data or a
    // reinstall the app keeps its own default.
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
    struct stat stt;
    if (fstatat(t.dfd, t.name.c_str(), &stt, AT_SYMLINK_NOFOLLOW) != 0) {
        const std::string tmpl = rule.getString("template");
        const bool missing = errno == ENOENT;
        if (tmpl.empty() || !missing || !writeLines(t, toLines(tmpl), true)) {
            if (onceFile) onceRestore(st, path, doneBefore);   // not made: tried again next run
            return false;
        }
    }
    if (onceFile) return true;
    const std::string format = rule.getString("format", "ini");
    if (format == "ini" || format == "retroarch_cfg") return applyLines(t, rule, st);
    if (format == "flycast_mapping") return applyFlycast(t, rule);
    if (format == "xml_prefs") return applyXmlPrefs(t, rule, st);
    if (format == "melonds_mapper") return applyMelonds(t, rule, st);
    if (format == "json_keys") return applyJsonKeys(t, rule, st);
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
