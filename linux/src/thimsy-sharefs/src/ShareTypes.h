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

// thimsy-sharefs's shared vocabulary (README.md; docs/linux/DECISIONS.md CU-WEBDAV): the reasons a
// share cannot be reached, as Nano names them, the exit codes that carry them to thimsy-session, a
// remote file's attributes, and the error mapping from HTTP and FTP answers. Pure: no libcurl, no
// libfuse, so the host tests build without either.
//
// The error names and their order are Nano's (nano/NanoShareConfig.h ShareError, the same on
// Android): the session writes the name into sys.gammaos.share.<n>.error, and Nano's list and editor
// turn it into "Sign-in refused", "Certificate not trusted" ... The exit code is 20 + the error's
// number, the contract thimsy-session's Shares module reads (linux/docs/session.md, "Network
// shares"). It is restated here as numbers, not shared code: the session is MIT, this program
// Apache-2.0 (I5).
#pragma once

#include <stdint.h>
#include <time.h>

#include <string>

namespace thimsysharefs {

enum class Error { None = 0, Unreachable, SignIn, NotFound, Denied, Certificate, Tls, Protocol, Failed };

// As stored: "" for None, then unreachable, signin, notfound, denied, certificate, tls, protocol,
// failed.
const char* errorKey(Error e);
// 0 for None, else 20 + the error's number (21 unreachable ... 28 failed).
int exitCodeFor(Error e);

// A remote file or folder.
struct Entry {
    std::string name;      // one path segment (empty for the share's own folder)
    bool dir = false;
    uint64_t size = 0;     // files only
    time_t mtime = 0;      // 0: unknown
    bool link = false;     // FTP: a link on the server; the rest is what it points to
    int error = 0;         // WebDAV: not 0 for one that is there but that the server refuses to describe,
                           // the negative errno for whoever asks for it
};

// What an HTTP status means while reaching the share (the probe): 2xx None, 401 SignIn, 403 Denied,
// 404, 409 and 410 NotFound, 400, 405, 501 and an unfollowed 3xx Protocol (something answered, but
// not as a WebDAV server), anything else Failed.
Error classifyHttpStatus(long status);
// What an HTTP status means for one operation, as an errno (0 for 2xx): 401 and 403 EACCES, 404 and
// 410 ENOENT, 409 ENOENT (a missing parent), 405 EPERM, 412 EEXIST, 413 EFBIG, 423 EBUSY, 507 ENOSPC,
// anything else EIO.
int errnoForHttpStatus(long status);

// Whether a server that refused to store a file under a name of the mount's own (partPath) may take
// the one the program chose, so that storing over the old file is worth its risk. FTP: a refusal for
// good; a 4xx is for now ("cannot open the data connection", "busy") and is tried again with the old
// file still whole. HTTP: servers use the same statuses for the name and for content they could not
// write, so the caller still has to look whether something was stored, and whether the name is refused
// for an empty file too. Never for a full disk.
bool ftpRefusesName(long reply);
// Whether the last of an FTP server's reply lines says that the disk or the quota is full: some say so
// with the reply of a refused name (550). Known by whole phrases, as a reply names the file too.
bool ftpSaysFull(const std::string& replies);
bool httpMayRefuseName(long status);
// Whether an HTTP server only said "not now" (408, 423 locked, 429, 503), or a proxy gave up waiting for
// it (504): what was asked for may still be done, or work later.
bool httpNotNow(long status);

// Dates in listings: a month's three-letter English name (any case) as 0..11, -1 for none; and a UTC
// time from its parts (month 0..11), 0 when a part is out of range or before 1970.
int monthIndex(const char* name);
time_t utcTime(int year, int month, int day, int hour, int minute, int second);

}  // namespace thimsysharefs
