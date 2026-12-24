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

#include "Url.h"

#include <ctype.h>

namespace thimsysharefs {

namespace {

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::vector<std::string> segmentsOf(const Endpoint& ep, const std::string& path) {
    std::vector<std::string> all = ep.base;
    for (const std::string& s : splitPath(path)) all.push_back(s);
    return all;
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return s;
}

}  // namespace

Endpoint endpointFor(const Options& o) {
    Endpoint ep;
    if (o.protocol == Protocol::Webdav) {
        ep.scheme = o.tls ? "https" : "http";
    } else {
        // FTP over TLS: AUTH TLS on the control port (explicit), except on 990, FTPS's own port,
        // where the connection is TLS from the start (implicit).
        ep.scheme = (o.tls && o.port == 990) ? "ftps" : "ftp";
    }
    std::string host = o.host;
    if (host.find(':') != std::string::npos && host[0] != '[') host = "[" + host + "]";
    ep.authority = host;
    if (o.port > 0) ep.authority += ":" + std::to_string(o.port);
    std::string path = o.path;
    for (char& c : path) {
        if (c == '\\') c = '/';
    }
    ep.base = splitPath(path);
    return ep;
}

std::vector<std::string> splitPath(const std::string& path) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i <= path.size()) {
        size_t j = path.find('/', i);
        if (j == std::string::npos) j = path.size();
        const std::string seg = path.substr(i, j - i);
        if (!seg.empty() && seg != ".") out.push_back(seg);
        i = j + 1;
    }
    return out;
}

std::string parentPath(const std::string& path) {
    const std::vector<std::string> segs = splitPath(path);
    if (segs.size() <= 1) return "/";
    std::string out;
    for (size_t i = 0; i + 1 < segs.size(); i++) out += "/" + segs[i];
    return out;
}

std::string baseName(const std::string& path) {
    const std::vector<std::string> segs = splitPath(path);
    return segs.empty() ? std::string() : segs.back();
}

std::string childPath(const std::string& dir, const std::string& name) {
    if (dir.empty() || dir == "/") return "/" + name;
    return dir + "/" + name;
}

std::string partPath(const std::string& path) {
    return childPath(parentPath(path), "." + baseName(path) + ".thimsy-part");
}

std::string percentEncodeSegment(const std::string& segment) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(segment.size());
    for (char ch : segment) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~') {
            out.push_back(ch);
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
}

std::string percentDecode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size()) {
            const int hi = hexDigit(s[i + 1]);
            const int lo = hexDigit(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

std::string urlOf(const Endpoint& ep, const std::string& path, bool dir) {
    std::string url = ep.scheme + "://" + ep.authority;
    const std::vector<std::string> segs = segmentsOf(ep, path);
    for (const std::string& s : segs) url += "/" + percentEncodeSegment(s);
    if (dir || splitPath(path).empty()) url += "/";
    return url;
}

std::string serverPathOf(const Endpoint& ep, const std::string& path) {
    std::string out;
    for (const std::string& s : segmentsOf(ep, path)) out += "/" + s;
    return out.empty() ? std::string("/") : out;
}

bool keepsVersions(const std::string& serverPath, const std::string& user) {
    const std::string p = serverPath + "/";
    if (p.find("/remote.php/") != std::string::npos || p.find("/public.php/") != std::string::npos) return true;
    if (p.compare(0, 12, "/dav/spaces/") == 0 || p.compare(0, 18, "/dav/public-files/") == 0) return true;
    const std::string own = "/dav/files/" + user + "/";
    return !user.empty() && p.compare(0, own.size(), own) == 0;
}

std::string ftpCommandPath(const Endpoint& ep, const std::string& path) {
    std::string out;
    for (const std::string& s : segmentsOf(ep, path)) {
        if (!out.empty()) out += "/";
        out += s;
    }
    return out.empty() ? std::string(".") : out;
}

std::string hrefPath(const std::string& href) {
    std::string p = href;
    const size_t scheme = p.find("://");
    if (scheme != std::string::npos && p.find('/') > scheme) {
        const size_t slash = p.find('/', scheme + 3);
        p = slash == std::string::npos ? std::string("/") : p.substr(slash);
    }
    const size_t q = p.find_first_of("?#");
    if (q != std::string::npos) p.erase(q);
    std::string out = "/";
    for (const std::string& s : splitPath(p)) {
        if (out.size() > 1) out += "/";
        out += percentDecode(s);
    }
    return out;
}

std::string childNameOf(const std::string& href, const std::string& collectionPath) {
    const std::string p = hrefPath(href);
    std::string c = collectionPath.empty() ? std::string("/") : collectionPath;
    if (c.size() > 1 && c.back() == '/') c.pop_back();
    const std::string prefix = c == "/" ? c : c + "/";
    std::string rest;
    if (p.size() > prefix.size() && p.compare(0, prefix.size(), prefix) == 0) {
        rest = p.substr(prefix.size());
    } else if (p.size() > prefix.size() && lower(p.substr(0, prefix.size())) == lower(prefix)) {
        // A server that is case-blind (IIS) may answer with another case than asked.
        rest = p.substr(prefix.size());
    } else {
        return std::string();
    }
    if (rest.find('/') != std::string::npos) return std::string();
    return rest;
}

}  // namespace thimsysharefs
