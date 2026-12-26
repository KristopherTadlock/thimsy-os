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

// WebDAV's PROPFIND (RFC 4918): the request body and the 207 Multi-Status answer, read with a small
// parser of its own (no XML library on the image for this). It knows elements by their local name,
// whatever prefix the server gives the DAV: namespace, decodes the five named entities, numeric
// character references and CDATA, and skips comments, processing instructions and declarations.
// A property counts only from a propstat whose status is 2xx (servers list the properties they lack
// under a 404 propstat). Pure.
#pragma once

#include <stdint.h>
#include <time.h>

#include <string>
#include <vector>

#include "ShareTypes.h"

namespace thimsysharefs {

struct DavEntry {
    std::string href;
    bool ok = true;             // false when the response's own status is not 2xx
    long status = 200;          // that status; 0: not readable
    bool collection = false;
    bool hasLength = false;
    uint64_t length = 0;
    time_t mtime = 0;           // 0: unknown
};

struct DavQuota {
    bool known = false;
    uint64_t available = 0;
    uint64_t used = 0;
};

// The PROPFIND body: resourcetype, getcontentlength and getlastmodified; with quota, RFC 4331's
// quota-available-bytes and quota-used-bytes instead.
std::string propfindBody(bool quota);

// False when xml is not a whole multistatus: no <multistatus> element, or one without its end or with
// an element in it that is not closed (a server that failed on the way), whose missing entries would
// read as files that are gone. quota may be null; it is taken from the first response that has it.
bool parseMultistatus(const std::string& xml, std::vector<DavEntry>* out, DavQuota* quota);

// What a response's own status (not a 2xx) means for what it names, as a negative errno: -ENOENT only
// for 404 and 410, else it is there, or may be.
int davRefusal(long status);

// The entries directly inside the server folder collectionPath (a decoded path, Url.h hrefPath), from
// the answer to a PROPFIND of it with Depth 1. An entry the server names but refuses to describe has
// its Entry::error. 0, or a negative errno when the answer does not tell what is in the folder: it
// never makes an empty folder of one that may hold something, as a WebDAV DELETE takes everything.
//
// Behind a proxy that rewrites the prefix no href has collectionPath: the folder itself, which RFC
// 4918 (9.1) has in every listing, is then the one all others are below. *alone: there is only one
// response, under another path, so that rests on the RFC alone; a Depth 0 answer has the same href
// when it is the folder.
int davChildren(const std::vector<DavEntry>& entries, const std::string& collectionPath, std::vector<Entry>* out,
                bool* alone);

// An HTTP date: RFC 1123 ("Sun, 06 Nov 1994 08:49:37 GMT"), RFC 850 ("Sunday, 06-Nov-94 08:49:37
// GMT") or asctime ("Sun Nov  6 08:49:37 1994"), always UTC. 0 when it is none of them.
time_t parseHttpDate(const std::string& s);

}  // namespace thimsysharefs
