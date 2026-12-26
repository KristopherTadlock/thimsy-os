/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "DavXml.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "Url.h"

namespace thimsysharefs {

namespace {

std::string trim(const std::string& s) {
    size_t a = 0;
    size_t b = s.size();
    while (a < b && isspace(static_cast<unsigned char>(s[a]))) a++;
    while (b > a && isspace(static_cast<unsigned char>(s[b - 1]))) b--;
    return s.substr(a, b - a);
}

// The element's name without its namespace prefix ("D:href" -> "href").
std::string localName(const std::string& qname) {
    const size_t colon = qname.rfind(':');
    return colon == std::string::npos ? qname : qname.substr(colon + 1);
}

void appendUtf8(std::string* out, unsigned long cp) {
    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
    if (cp < 0x80) {
        out->push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out->push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out->push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out->push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

// Character data with its references decoded; an unknown or broken reference stays as written.
std::string decodeText(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    size_t i = 0;
    while (i < raw.size()) {
        if (raw[i] != '&') {
            out.push_back(raw[i++]);
            continue;
        }
        size_t semi = i + 1;   // looked for no further than the longest reference
        while (semi < raw.size() && semi - i <= 12 && raw[semi] != ';') semi++;
        if (semi >= raw.size() || semi - i > 12) {
            out.push_back(raw[i++]);
            continue;
        }
        const std::string ref = raw.substr(i + 1, semi - i - 1);
        if (ref == "lt") {
            out.push_back('<');
        } else if (ref == "gt") {
            out.push_back('>');
        } else if (ref == "amp") {
            out.push_back('&');
        } else if (ref == "quot") {
            out.push_back('"');
        } else if (ref == "apos") {
            out.push_back('\'');
        } else if (ref.size() > 1 && ref[0] == '#') {
            const bool hex = ref[1] == 'x' || ref[1] == 'X';
            const std::string digits = ref.substr(hex ? 2 : 1);
            char* end = nullptr;
            errno = 0;
            const unsigned long cp = strtoul(digits.c_str(), &end, hex ? 16 : 10);
            if (digits.empty() || errno != 0 || end == nullptr || *end != '\0') {
                out.push_back(raw[i++]);
                continue;
            }
            appendUtf8(&out, cp);
        } else {
            out.push_back(raw[i++]);
            continue;
        }
        i = semi + 1;
    }
    return out;
}

// "HTTP/1.1 200 OK", or without the version. 0: not readable.
long statusCode(const std::string& statusLine) {
    const std::string s = trim(statusLine);
    const char* p = s.c_str();
    if (!isdigit(static_cast<unsigned char>(*p))) {
        const size_t sp = s.find(' ');
        if (sp == std::string::npos) return 0;
        p += sp + 1;
    }
    return strtol(p, nullptr, 10);
}

// Whether a server path (hrefPath) is below another.
bool inside(const std::string& path, const std::string& dir) {
    const std::string prefix = dir == "/" ? dir : dir + "/";
    return path.size() > prefix.size() && path.compare(0, prefix.size(), prefix) == 0;
}

// Elements in elements: a multistatus needs seven.
constexpr size_t kDeepest = 64;

bool parseU64(const std::string& s, uint64_t* out) {
    const std::string t = trim(s);
    if (t.empty() || !isdigit(static_cast<unsigned char>(t[0]))) return false;
    errno = 0;
    char* end = nullptr;
    const unsigned long long v = strtoull(t.c_str(), &end, 10);
    if (errno != 0 || end == nullptr || *end != '\0') return false;
    *out = static_cast<uint64_t>(v);
    return true;
}

// What one propstat says about its response.
struct Props {
    bool collection = false;
    bool hasLength = false;
    uint64_t length = 0;
    time_t mtime = 0;
    bool hasAvailable = false;
    uint64_t available = 0;
    bool hasUsed = false;
    uint64_t used = 0;
};

class Reader {
 public:
    Reader(std::vector<DavEntry>* out, DavQuota* quota) : out_(out), quota_(quota) {}

    bool run(const std::string& xml) {
        const size_t n = xml.size();
        size_t i = 0;
        while (i < n && !complete_ && !broken_) {
            if (xml[i] != '<') {
                size_t j = xml.find('<', i);
                if (j == std::string::npos) j = n;
                text_ += decodeText(xml.substr(i, j - i));
                i = j;
                continue;
            }
            if (xml.compare(i, 4, "<!--") == 0) {
                const size_t j = xml.find("-->", i + 4);
                i = j == std::string::npos ? n : j + 3;
                continue;
            }
            if (xml.compare(i, 9, "<![CDATA[") == 0) {
                const size_t j = xml.find("]]>", i + 9);
                const size_t stop = j == std::string::npos ? n : j;
                text_ += xml.substr(i + 9, stop - (i + 9));
                i = j == std::string::npos ? n : j + 3;
                continue;
            }
            if (xml.compare(i, 2, "<?") == 0) {
                const size_t j = xml.find("?>", i + 2);
                i = j == std::string::npos ? n : j + 2;
                continue;
            }
            if (xml.compare(i, 2, "<!") == 0) {
                const size_t j = xml.find('>', i + 2);
                i = j == std::string::npos ? n : j + 1;
                continue;
            }
            size_t j = i + 1;
            const bool closing = j < n && xml[j] == '/';
            if (closing) j++;
            size_t k = j;
            while (k < n && !isspace(static_cast<unsigned char>(xml[k])) && xml[k] != '>' && xml[k] != '/') k++;
            const std::string name = localName(xml.substr(j, k - j));
            // The tag's end, past any quoted attribute value.
            char quote = 0;
            size_t m = k;
            for (; m < n; m++) {
                const char c = xml[m];
                if (quote != 0) {
                    if (c == quote) quote = 0;
                } else if (c == '"' || c == '\'') {
                    quote = c;
                } else if (c == '>') {
                    break;
                }
            }
            if (m >= n) break;   // cut short
            const bool selfClosing = !closing && m > k && xml[m - 1] == '/';
            i = m + 1;
            if (name.empty()) continue;
            if (closing) {
                end(name);
            } else {
                start(name);
                if (selfClosing) end(name);
            }
        }
        return complete_;
    }

 private:
    const std::string& parent() const {
        static const std::string kNone;
        return stack_.size() >= 2 ? stack_[stack_.size() - 2] : kNone;
    }

    // Nothing counts before the multistatus (a script's warnings, on some web servers) or after it.
    void start(const std::string& name) {
        text_.clear();
        if (stack_.empty() && name != "multistatus") return;
        if (stack_.size() >= kDeepest) {
            broken_ = true;
            return;
        }
        stack_.push_back(name);
        if (name == "response" && parent() == "multistatus") {
            cur_ = DavEntry();
            inResponse_ = true;
        } else if (name == "propstat") {
            props_ = Props();
            propstatStatus_ = 0;
        } else if (name == "collection" && parent() == "resourcetype") {
            props_.collection = true;
        }
    }

    void end(const std::string& name) {
        if (stack_.empty()) return;
        if (stack_.back() != name) {
            broken_ = true;   // an entry without its end: what it held is not known
            return;
        }
        const std::string up = parent();
        if (inResponse_) {
            if (name == "href" && up == "response") {
                cur_.href = trim(text_);
            } else if (name == "status" && up == "propstat") {
                propstatStatus_ = statusCode(text_);
            } else if (name == "status" && up == "response") {
                cur_.status = statusCode(text_);
                cur_.ok = cur_.status >= 200 && cur_.status < 300;
            } else if (name == "getcontentlength") {
                props_.hasLength = parseU64(text_, &props_.length);
            } else if (name == "getlastmodified") {
                props_.mtime = parseHttpDate(trim(text_));
            } else if (name == "quota-available-bytes") {
                props_.hasAvailable = parseU64(text_, &props_.available);
            } else if (name == "quota-used-bytes") {
                props_.hasUsed = parseU64(text_, &props_.used);
            } else if (name == "propstat") {
                if (propstatStatus_ == 0 || (propstatStatus_ >= 200 && propstatStatus_ < 300)) merge();
            } else if (name == "response" && up == "multistatus") {
                out_->push_back(cur_);
                inResponse_ = false;
            }
        }
        stack_.pop_back();
        text_.clear();
        complete_ = stack_.empty();
    }

    void merge() {
        if (props_.collection) cur_.collection = true;
        if (props_.hasLength) {
            cur_.hasLength = true;
            cur_.length = props_.length;
        }
        if (props_.mtime != 0) cur_.mtime = props_.mtime;
        if (quota_ != nullptr && !quota_->known && props_.hasAvailable) {
            quota_->known = true;
            quota_->available = props_.available;
            quota_->used = props_.hasUsed ? props_.used : 0;
        }
    }

    std::vector<DavEntry>* out_;
    DavQuota* quota_;
    std::vector<std::string> stack_;
    std::string text_;
    bool complete_ = false;   // a multistatus, to its end
    bool broken_ = false;     // its elements do not close as they opened
    bool inResponse_ = false;
    DavEntry cur_;
    Props props_;
    long propstatStatus_ = 0;
};

}  // namespace

std::string propfindBody(bool quota) {
    if (quota) {
        return "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
               "<D:propfind xmlns:D=\"DAV:\"><D:prop>"
               "<D:quota-available-bytes/><D:quota-used-bytes/>"
               "</D:prop></D:propfind>\n";
    }
    return "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
           "<D:propfind xmlns:D=\"DAV:\"><D:prop>"
           "<D:resourcetype/><D:getcontentlength/><D:getlastmodified/>"
           "</D:prop></D:propfind>\n";
}

bool parseMultistatus(const std::string& xml, std::vector<DavEntry>* out, DavQuota* quota) {
    out->clear();
    if (quota != nullptr) *quota = DavQuota();
    Reader r(out, quota);
    return r.run(xml);
}

int davRefusal(long status) {
    switch (status) {
        case 401:
        case 403: return -EACCES;
        case 404:
        case 410: return -ENOENT;
        case 423: return -EBUSY;
        default: return -EIO;   // 507 too: here it is a listing the server cut short, not a full disk
    }
}

int davChildren(const std::vector<DavEntry>& entries, const std::string& collectionPath, std::vector<Entry>* out,
                bool* alone) {
    out->clear();
    *alone = false;
    if (entries.empty()) return -EIO;   // not even the folder itself
    std::string c = collectionPath.empty() ? std::string("/") : collectionPath;
    while (c.size() > 1 && c.back() == '/') c.pop_back();

    std::vector<std::string> paths;
    paths.reserve(entries.size());
    size_t top = 0;   // the shortest: the folder itself, if the others are all below it
    bool named = false;
    for (const DavEntry& e : entries) {
        if (e.href.empty()) return -EIO;   // something is there, but not what
        paths.push_back(hrefPath(e.href));
        if (paths.back().size() < paths[top].size()) top = paths.size() - 1;
        if (paths.back() == c) named = true;
    }
    if (!named) {
        bool allBelow = true;
        bool more = false;       // than top
        bool topIsIn = false;    // top reads as an entry of c
        bool othersAreIn = false;
        for (size_t i = 0; i < entries.size(); i++) {
            const bool in = !childNameOf(entries[i].href, c).empty();
            if (paths[i] == paths[top]) {
                topIsIn = topIsIn || in;
                continue;
            }
            more = true;
            othersAreIn = othersAreIn || in;
            allBelow = allBelow && inside(paths[i], paths[top]);
        }
        if (allBelow && !othersAreIn && (more || !topIsIn)) {
            c = paths[top];
            *alone = !more;
        } else if (!othersAreIn && !topIsIn) {
            return -EIO;   // another folder's, or none's
        }
    }

    bool self = false;
    bool unread = false;
    for (size_t i = 0; i < entries.size(); i++) {
        const DavEntry& e = entries[i];
        if (paths[i] == c) {
            if (!e.ok) return davRefusal(e.status);
            if (!e.collection) return -ENOTDIR;
            self = true;
            continue;
        }
        const int refused = e.ok ? 0 : davRefusal(e.status);
        if (refused == -ENOENT) continue;   // gone since the server read the folder
        const std::string name = childNameOf(e.href, c);
        if (name == "." || name == "..") continue;
        if (name.empty()) {
            if (refused == -EIO) return refused;   // the folder's own, perhaps, in another spelling
            unread = true;
            continue;
        }
        Entry x;
        x.name = name;
        x.dir = e.collection;
        x.size = (e.hasLength && !e.collection) ? e.length : 0;
        x.mtime = e.mtime;
        x.error = refused;
        out->push_back(x);
    }
    // Empty is what a folder is deleted on: only when the server named the folder and nothing else.
    return out->empty() && (unread || !self) ? -EIO : 0;
}

time_t parseHttpDate(const std::string& s) {
    char mon[4] = {};
    int day = 0;
    int year = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;
    const size_t comma = s.find(',');
    if (comma != std::string::npos) {
        const char* rest = s.c_str() + comma + 1;
        // RFC 1123
        if (sscanf(rest, " %d %3s %d %d:%d:%d", &day, mon, &year, &hour, &minute, &second) == 6)
            return utcTime(year, monthIndex(mon), day, hour, minute, second);
        // RFC 850, two-digit years
        if (sscanf(rest, " %d-%3s-%d %d:%d:%d", &day, mon, &year, &hour, &minute, &second) == 6) {
            if (year < 70) {
                year += 2000;
            } else if (year < 100) {
                year += 1900;
            }
            return utcTime(year, monthIndex(mon), day, hour, minute, second);
        }
        return 0;
    }
    // asctime
    char wday[4] = {};
    if (sscanf(s.c_str(), "%3s %3s %d %d:%d:%d %d", wday, mon, &day, &hour, &minute, &second, &year) == 7)
        return utcTime(year, monthIndex(mon), day, hour, minute, second);
    return 0;
}

}  // namespace thimsysharefs
