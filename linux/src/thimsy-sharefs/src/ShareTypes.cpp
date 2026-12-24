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

#include "ShareTypes.h"

#include <ctype.h>
#include <errno.h>
#include <string.h>
#include <strings.h>

namespace thimsysharefs {

const char* errorKey(Error e) {
    switch (e) {
        case Error::None: return "";
        case Error::Unreachable: return "unreachable";
        case Error::SignIn: return "signin";
        case Error::NotFound: return "notfound";
        case Error::Denied: return "denied";
        case Error::Certificate: return "certificate";
        case Error::Tls: return "tls";
        case Error::Protocol: return "protocol";
        case Error::Failed: return "failed";
    }
    return "failed";
}

int exitCodeFor(Error e) {
    if (e == Error::None) return 0;
    return 20 + static_cast<int>(e);
}

Error classifyHttpStatus(long status) {
    if (status >= 200 && status < 300) return Error::None;
    switch (status) {
        case 401: return Error::SignIn;
        case 403: return Error::Denied;
        case 404:
        case 409:
        case 410: return Error::NotFound;
        case 400:   // a plain HTTP request to a TLS port, among others
        case 405:   // a web server without WebDAV refuses PROPFIND
        case 501: return Error::Protocol;
        default: break;
    }
    if (status >= 300 && status < 400) return Error::Protocol;   // a redirect it did not follow
    return Error::Failed;
}

int errnoForHttpStatus(long status) {
    if (status >= 200 && status < 300) return 0;
    switch (status) {
        case 401:
        case 403: return EACCES;
        case 404:
        case 409:
        case 410: return ENOENT;
        case 405: return EPERM;
        case 412: return EEXIST;
        case 413: return EFBIG;
        case 423: return EBUSY;
        case 507: return ENOSPC;
        default: return EIO;
    }
}

bool ftpRefusesName(long reply) {
    return reply >= 500 && reply < 600 && reply != 552;
}

bool ftpSaysFull(const std::string& replies) {
    const size_t end = replies.find_last_not_of("\r\n");
    if (end == std::string::npos) return false;
    const size_t before = replies.find_last_of("\r\n", end);
    const size_t start = before == std::string::npos ? 0 : before + 1;
    std::string line = replies.substr(start, end + 1 - start);
    for (char& c : line) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    for (const char* phrase : {"no space left", "not enough space", "insufficient disk space", "disk full",
                               "disk is full", "quota exceeded", "exceeded quota", "over quota"}) {
        if (line.find(phrase) != std::string::npos) return true;
    }
    return false;
}

bool httpMayRefuseName(long status) {
    if (httpNotNow(status)) return false;
    return (status >= 400 && status < 500 && status != 413) || status == 500 || status == 501;
}

bool httpNotNow(long status) {
    return status == 408 || status == 423 || status == 429 || status == 503 || status == 504;
}

int monthIndex(const char* name) {
    static const char* const kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                          "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    for (int i = 0; i < 12; i++) {
        if (strcasecmp(name, kMonths[i]) == 0) return i;
    }
    return -1;
}

time_t utcTime(int year, int month, int day, int hour, int minute, int second) {
    if (month < 0 || month > 11 || day < 1 || day > 31 || hour < 0 || hour > 23 || minute < 0 || minute > 59 ||
        second < 0 || second > 60 || year < 1970) {
        return 0;
    }
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    tm.tm_year = year - 1900;
    tm.tm_mon = month;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = minute;
    tm.tm_sec = second;
    const time_t t = timegm(&tm);
    return t < 0 ? 0 : t;
}

}  // namespace thimsysharefs
