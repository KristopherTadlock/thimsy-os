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

// libcurl's functions that Nano calls (HttpCurl.h, NanoScraper.cpp), found at their first use (LazyLib.h).

#include "LazyLib.h"

#ifdef NANO_LAZY_SONAME_CURL

#include <stdarg.h>

#include <curl/curl.h>

NANO_LAZY1(curl, curl_easy_cleanup, void())
NANO_LAZY3(curl, curl_easy_escape, nullptr)
NANO_LAZY0(curl, curl_easy_init, nullptr)
NANO_LAZY1(curl, curl_easy_perform, CURLE_FAILED_INIT)
NANO_LAZY1(curl, curl_easy_reset, void())
NANO_LAZY1(curl, curl_free, void())
NANO_LAZY1(curl, curl_global_init, CURLE_FAILED_INIT)
NANO_LAZY2(curl, curl_slist_append, nullptr)
NANO_LAZY1(curl, curl_slist_free_all, void())
NANO_LAZY1(curl, curl_version_info, nullptr)
NANO_LAZY_OWN(curl, curl_easy_setopt)
NANO_LAZY_OWN(curl, curl_easy_getinfo)

// One value follows the option, and the option's number says of which kind (curl.h, CURLOPTTYPE_*).
extern "C" CURLcode __wrap_curl_easy_setopt(CURL* h, CURLoption option, ...) {
    NANO_LAZY_GET(curl, curl_easy_setopt);
    if (real == nullptr) return CURLE_FAILED_INIT;
    va_list ap;
    va_start(ap, option);
    CURLcode rc;
    if (option < CURLOPTTYPE_OBJECTPOINT) rc = real(h, option, va_arg(ap, long));
    else if (option >= CURLOPTTYPE_OFF_T && option < CURLOPTTYPE_BLOB) rc = real(h, option, va_arg(ap, curl_off_t));
    else if (option >= CURLOPTTYPE_FUNCTIONPOINT && option < CURLOPTTYPE_OFF_T) rc = real(h, option, va_arg(ap, void (*)()));
    else rc = real(h, option, va_arg(ap, void*));
    va_end(ap);
    return rc;
}

// What follows is always a pointer to where the answer goes.
extern "C" CURLcode __wrap_curl_easy_getinfo(CURL* h, CURLINFO info, ...) {
    NANO_LAZY_GET(curl, curl_easy_getinfo);
    if (real == nullptr) return CURLE_FAILED_INIT;
    va_list ap;
    va_start(ap, info);
    const CURLcode rc = real(h, info, va_arg(ap, void*));
    va_end(ap);
    return rc;
}

#endif
