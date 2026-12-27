// NanoI18n - see NanoI18n.h.
#include "NanoI18n.h"
#include "NanoJson.h"
#include "NanoTextDirection.h"

#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace android {

using I18nMap = std::unordered_map<std::string, std::string>;
// One map per language, built once and never changed or freed: trDyn runs on worker threads too,
// and callers keep the pointers it returns, so a language change only swaps which map is current.
static std::mutex sI18nLoadM;
static std::map<std::string, std::unique_ptr<const I18nMap>> sI18nMaps;
static std::vector<std::unique_ptr<const I18nMap>> sI18nRetired;   // replaced by i18nLoadFromText
static std::atomic<const I18nMap*> sI18nCur{nullptr};

// A translation file past this is not one: the largest shipped is under
// half of it, and the rescue holds what it reads in locked memory.
constexpr size_t kMaxTranslationBytes = 1 << 20;

bool i18nReadFile(const char* path, std::string* out) {
    // Never through a link, and never waiting on a FIFO: on Linux the
    // /data override lives in Nano's own tree, where anything running as
    // nano (a game included) can plant either, and thimsy-rescue reads
    // this at startup, before mlockall and "ready" -- a blocking fopen
    // there would keep the CPU Quick Menu from ever appearing, which is
    // the failure the rescue exists to survive. A planted name is simply
    // not a translation file, and the shipped one is read instead.
    const int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
              st.st_size >= 0 && (uint64_t)st.st_size <= kMaxTranslationBytes;
    std::string text;
    char buf[8192];
    while (ok) {
        const ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) ok = false;
        else if (n == 0) break;
        else {
            text.append(buf, (size_t)n);
            // It grew while it was read.
            if (text.size() > kMaxTranslationBytes) ok = false;
        }
    }
    close(fd);
    if (!ok) return false;
    *out = std::move(text);
    return true;
}

// The printf conversions of a string, in order ("%-5.2lf" -> "lf"). Translations are used as
// formats, so one whose conversions differ from its English key's is dropped.
static std::string conversions(const std::string& s, bool spaceFlag) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != '%') continue;
        if (i + 1 < s.size() && s[i + 1] == '%') { i++; continue; }
        size_t j = i + 1;
        while (j < s.size() && isdigit((unsigned char)s[j])) j++;
        if (j < s.size() && s[j] == '$') j++; else j = i + 1;      // %1$s
        while (j < s.size() && (strchr("-+#0'", s[j]) || (spaceFlag && s[j] == ' '))) j++;
        if (j < s.size() && s[j] == '*') j++; else while (j < s.size() && isdigit((unsigned char)s[j])) j++;
        if (j < s.size() && s[j] == '.') {
            j++;
            if (j < s.size() && s[j] == '*') j++; else while (j < s.size() && isdigit((unsigned char)s[j])) j++;
        }
        while (j < s.size() && strchr("hlLqjzt", s[j])) j++;
        if (j >= s.size() || !strchr("diouxXeEfFgGaAcspn", s[j])) continue;   // a literal '%'
        out.append(s, i, j + 1 - i);
        out += ' ';
        i = j;
    }
    return out;
}

// conversions() of a format whose every conversion is numbered ("%2$s"), in sorted order, so a
// translation may give them in its own order; any other list as it is.
static std::string orderFree(const std::string& conv) {
    std::vector<std::string> parts;
    for (size_t i = 0; i < conv.size();) {
        const size_t sp = conv.find(' ', i);
        parts.push_back(conv.substr(i, sp - i));
        i = sp == std::string::npos ? conv.size() : sp + 1;
    }
    for (const auto& p : parts) {
        size_t j = 1;
        while (j < p.size() && isdigit((unsigned char)p[j])) j++;
        if (j == 1 || j >= p.size() || p[j] != '$') return conv;
    }
    std::sort(parts.begin(), parts.end());
    std::string out;
    for (const auto& p : parts) out += p + ' ';
    return out;
}

// A translation of a format (a key with conversions) must have exactly its conversions, the
// space-flag kind ("% d") counted too, in the same order unless every one is numbered; a key
// without any is plain text, where "50 % de" is literal.
bool i18nFormatSafe(const std::string& key, const std::string& value) {
    const std::string k = orderFree(conversions(key, false));
    if (k != orderFree(conversions(value, false))) return false;
    return k.empty() || orderFree(conversions(key, true)) == orderFree(conversions(value, true));
}

// Makes a language's texts the current ones (null: English), with the direction they read in.
static void setCurrent(const std::string& code, const I18nMap* map) {
    if (map && map->empty()) map = nullptr;
    sI18nCur.store(map);
    nanoSetLanguageRtl(map && (code == "ar" || code == "he"));
}

static std::unique_ptr<const I18nMap> buildMap(const std::string& text) {
    auto m = std::make_unique<I18nMap>();
    njson::Value v;
    if (!text.empty() && njson::parse(text, &v) && v.isObject()) {
        m->reserve(v.obj.size());
        for (const auto& kv : v.obj) {
            if (kv.second.isString() && !kv.second.str.empty() && i18nFormatSafe(kv.first, kv.second.str))
                m->emplace(kv.first, kv.second.str);
        }
    }
    return m;
}

void i18nLoad(const char* localeCode) {
    const std::string code = (localeCode && localeCode[0]) ? localeCode : "en";
    // The code names a file under the two folders below: only a plain
    // language code may through, never a path, whoever the caller is.
    if (code.size() > 16 || code.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") != std::string::npos) {
        setCurrent(code, nullptr);
        return;
    }
    if (code == "en") { setCurrent(code, nullptr); return; }   // English: passthrough
    std::lock_guard<std::mutex> lk(sI18nLoadM);
    auto& slot = sI18nMaps[code];
    if (!slot) {   // nanoSetLocale runs every frame on the language picker's preview: read each file once
        char path[256];
        std::string text;
        // /data override first (user/OTA editable), then the shipped resource.
        snprintf(path, sizeof(path), "/data/system/nano_i18n/%s.json", code.c_str());
        if (!i18nReadFile(path, &text)) {
            text.clear();
            snprintf(path, sizeof(path), "/system/etc/gammaos-nano/i18n/%s.json", code.c_str());
            if (!i18nReadFile(path, &text)) text.clear();
        }
        slot = buildMap(text);
    }
    setCurrent(code, slot.get());
}

void i18nLoadFromText(const char* localeCode, const std::string& jsonText) {
    const std::string code = (localeCode && localeCode[0]) ? localeCode : "en";
    if (code == "en") { setCurrent(code, nullptr); return; }
    std::lock_guard<std::mutex> lk(sI18nLoadM);
    auto& slot = sI18nMaps[code];
    if (slot) sI18nRetired.push_back(std::move(slot));
    slot = buildMap(jsonText);
    setCurrent(code, slot.get());
}

const char* trDyn(const char* english) {
    const I18nMap* m = sI18nCur.load();
    if (!english || !english[0] || !m) return english;
    auto it = m->find(english);
    return (it != m->end()) ? it->second.c_str() : english;
}

} // namespace android
