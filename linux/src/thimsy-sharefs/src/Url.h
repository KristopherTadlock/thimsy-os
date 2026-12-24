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

// Paths and URLs: a path in the mounted file system ("/", "/Games/a b.iso", as FUSE gives it) to the
// server's URL, the WebDAV hrefs back to names, and FTP's command paths. Pure.
//
// The share's folder (--path) is the root of the mount. Its segments and the mounted path's are
// percent-encoded one by one (only RFC 3986's unreserved characters stay as they are), so a name
// with a space, '#', '?' or '%' reaches the server as itself. FTP's URL paths are relative to the
// folder the server signs the user in to, as curl reads them, and so are its command paths.
#pragma once

#include <string>
#include <vector>

#include "Options.h"

namespace thimsysharefs {

struct Endpoint {
    std::string scheme;               // http, https, ftp (ftps for implicit TLS on port 990)
    std::string authority;            // host[:port]; an IPv6 address in brackets
    std::vector<std::string> base;    // the share's folder, as segments
};
Endpoint endpointFor(const Options& o);

// "/a/b" -> {"a", "b"}; empty segments and "." are dropped.
std::vector<std::string> splitPath(const std::string& path);
std::string parentPath(const std::string& path);     // "/a/b" -> "/a"; "/a" and "/" -> "/"
std::string baseName(const std::string& path);       // "/a/b" -> "b"; "/" -> ""
std::string childPath(const std::string& dir, const std::string& name);   // ("/", "x") -> "/x"
// Where new content for a file goes until it is whole: "/a/b" -> "/a/.b.thimsy-part".
std::string partPath(const std::string& path);

std::string percentEncodeSegment(const std::string& segment);
// %XX to its byte (either case); a '%' not followed by two hex digits stays as it is.
std::string percentDecode(const std::string& s);

// The URL of a mounted path; dir ends it with "/" (the share's own folder always does).
std::string urlOf(const Endpoint& ep, const std::string& path, bool dir);
// The decoded server path of a mounted path, "/" first, no "/" at the end (but "/" alone): what a
// WebDAV href is compared with.
std::string serverPathOf(const Endpoint& ep, const std::string& path);
// Whether a server path (serverPathOf) is Nextcloud's, ownCloud's or OpenCloud's, which put a whole file
// in place themselves and keep its older versions. Below /remote.php/ or, for a folder shared by a
// link, /public.php/; the newer ones also /dav/spaces/, /dav/public-files/ and /dav/files/<user>/ (that
// one only with the share's own user: a folder named so on another server is nothing special).
bool keepsVersions(const std::string& serverPath, const std::string& user);
// FTP: a command's argument (MKD, DELE, RMD, RNFR, RNTO) for a mounted path, decoded, relative to
// the sign-in folder; "." for that folder itself.
std::string ftpCommandPath(const Endpoint& ep, const std::string& path);

// An href (an absolute URL or an absolute path) as a decoded server path: no query or fragment,
// no doubled "/", no "/" at the end (but "/" alone).
std::string hrefPath(const std::string& href);
// The name of href's entry when it is directly inside the server folder collectionPath (a decoded
// path as hrefPath gives it), else "" (the folder itself, or anything else).
std::string childNameOf(const std::string& href, const std::string& collectionPath);

}  // namespace thimsysharefs
