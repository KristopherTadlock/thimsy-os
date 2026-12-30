// NanoI18n - see NanoI18n.h. Reading a language's file, and which of its texts can be used, is Rust
// (rust/crates/nano-core/src/i18n.rs). What a text is looked up in stays here: the menu asks for each
// text of each frame, and keeps what it gets.
#include "NanoI18n.h"
#include "NanoFfiCall.h"
#include "NanoTextDirection.h"

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace android {

namespace {

// What the Rust gives of a file.
struct Language {
    std::vector<std::pair<std::string, std::string>> texts;   // the English one, and what it is here
    bool rtl = false;
};
template <class W>
void wire(W& w, Language& l) { w(l.texts, l.rtl); }

// One for each language, built once and never changed or freed: trDyn runs on worker threads too, and
// callers keep the pointers it returns, so a language change only swaps which one is current.
struct Texts {
    std::unordered_map<std::string, std::string> map;
    bool rtl = false;
};
std::mutex sLoadM;
std::map<std::string, std::unique_ptr<const Texts>> sLanguages;
std::vector<std::unique_ptr<const Texts>> sRetired;   // replaced by i18nLoadFromText
std::atomic<const Texts*> sCurrent{nullptr};

std::unique_ptr<const Texts> keep(Language language) {
    auto kept = std::make_unique<Texts>();
    kept->map.reserve(language.texts.size());
    for (auto& text : language.texts) kept->map.emplace(std::move(text));   // the first of two counts
    kept->rtl = language.rtl;
    return kept;
}

// Makes a language's texts the current ones (null or none: English), with the direction they read in.
void setCurrent(const Texts* texts) {
    if (texts && texts->map.empty()) texts = nullptr;
    sCurrent.store(texts);
    nanoSetLanguageRtl(texts && texts->rtl);
}

std::string codeOf(const char* localeCode) { return localeCode && localeCode[0] ? localeCode : "en"; }

}  // namespace

bool i18nReadFile(const char* path, std::string* out) {
    auto text = nanoffi::call<std::optional<std::string>>(nano_ffi_i18n_read_file, path ? path : "");
    if (text) *out = std::move(*text);
    return text.has_value();
}

bool i18nFormatSafe(const std::string& key, const std::string& value) {
    return nanoffi::call<bool>(nano_ffi_i18n_format_safe, key, value);
}

void i18nLoad(const char* localeCode) {
    const std::string code = codeOf(localeCode);
    // The code names a file: only a plain language code may through, never a path, whoever the caller is.
    if (code == "en" || !nanoffi::call<bool>(nano_ffi_i18n_is_code, code)) {
        setCurrent(nullptr);
        return;
    }
    std::lock_guard<std::mutex> lk(sLoadM);
    auto& slot = sLanguages[code];
    // nanoSetLocale runs every frame on the language picker's preview: read each file once
    if (!slot) slot = keep(nanoffi::call<Language>(nano_ffi_i18n_read, code));
    setCurrent(slot.get());
}

void i18nLoadFromText(const char* localeCode, const std::string& jsonText) {
    const std::string code = codeOf(localeCode);
    if (code == "en") {
        setCurrent(nullptr);
        return;
    }
    std::lock_guard<std::mutex> lk(sLoadM);
    auto& slot = sLanguages[code];
    if (slot) sRetired.push_back(std::move(slot));
    slot = keep(nanoffi::call<Language>(nano_ffi_i18n_parse, code, jsonText));
    setCurrent(slot.get());
}

const char* trDyn(const char* english) {
    const Texts* t = sCurrent.load();
    if (!english || !english[0] || !t) return english;
    const auto it = t->map.find(english);
    return it != t->map.end() ? it->second.c_str() : english;
}

} // namespace android
