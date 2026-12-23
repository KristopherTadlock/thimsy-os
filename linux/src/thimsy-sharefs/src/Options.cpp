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

#include "Options.h"

#include <errno.h>
#include <stdlib.h>

namespace thimsysharefs {

namespace {

bool toInt(const std::string& s, long lo, long hi, int* out) {
    if (s.empty()) return false;
    errno = 0;
    char* end = nullptr;
    const long v = strtol(s.c_str(), &end, 10);
    if (errno != 0 || end == nullptr || *end != '\0' || v < lo || v > hi) return false;
    *out = static_cast<int>(v);
    return true;
}

}  // namespace

bool parseOptions(const std::vector<std::string>& args, Options* o, std::string* err) {
    *o = Options();
    bool haveType = false;
    bool haveHost = false;
    for (size_t i = 0; i < args.size(); i++) {
        const std::string& a = args[i];
        if (a == "--tls") {
            o->tls = true;
            continue;
        }
        if (a == "--insecure") {
            o->insecure = true;
            continue;
        }
        if (a == "--read-only") {
            o->readOnly = true;
            continue;
        }
        if (a == "--probe-only") {
            o->probeOnly = true;
            continue;
        }
        if (a.size() < 3 || a.compare(0, 2, "--") != 0) {
            *err = "unexpected argument: " + a;
            return false;
        }
        if (i + 1 >= args.size()) {
            *err = a + " needs a value";
            return false;
        }
        const std::string& v = args[++i];
        int* fd = nullptr;
        if (a == "--slot") {
            if (!toInt(v, 0, 99, &o->slot)) {
                *err = "bad --slot: " + v;
                return false;
            }
        } else if (a == "--name") {
            o->name = v;
        } else if (a == "--type") {
            if (v == "webdav") {
                o->protocol = Protocol::Webdav;
            } else if (v == "ftp") {
                o->protocol = Protocol::Ftp;
            } else {
                *err = "bad --type (webdav or ftp): " + v;
                return false;
            }
            haveType = true;
        } else if (a == "--host") {
            o->host = v;
            haveHost = !v.empty();
        } else if (a == "--port") {
            if (!toInt(v, 0, 65535, &o->port)) {
                *err = "bad --port: " + v;
                return false;
            }
        } else if (a == "--path") {
            o->path = v;
        } else if (a == "--user") {
            o->user = v;
        } else if (a == "--spool-dir") {
            o->spoolDir = v;
        } else if (a == "--gid") {
            if (!toInt(v, 0, 65535, &o->gid)) {
                *err = "bad --gid: " + v;
                return false;
            }
        } else if (a == "--fuse-fd") {
            fd = &o->fuseFd;
        } else if (a == "--password-fd") {
            fd = &o->passwordFd;
        } else if (a == "--status-fd") {
            fd = &o->statusFd;
        } else if (a == "--go-fd") {
            fd = &o->goFd;
        } else {
            *err = "unknown option: " + a;
            return false;
        }
        if (fd != nullptr && !toInt(v, 0, 65535, fd)) {
            *err = "bad " + a + ": " + v;
            return false;
        }
    }
    if (!haveType) {
        *err = "--type is needed";
        return false;
    }
    if (!haveHost) {
        *err = "--host is needed";
        return false;
    }
    if (!o->tls) o->insecure = false;   // nothing to accept without TLS
    if (!o->probeOnly) {
        if (o->fuseFd < 0 || o->statusFd < 0 || o->goFd < 0) {
            *err = "--fuse-fd, --status-fd and --go-fd are needed (or --probe-only)";
            return false;
        }
        if (o->spoolDir.empty() && !o->readOnly) {
            *err = "--spool-dir is needed unless --read-only";
            return false;
        }
    }
    return true;
}

std::string usage() {
    return "usage: thimsy-sharefs --type webdav|ftp --host HOST [--port N] [--path DIR] [--user NAME]\n"
           "         [--password-fd FD] [--tls [--insecure]] [--read-only] [--slot N] [--name NAME] [--gid GID]\n"
           "         (--fuse-fd FD --status-fd FD --go-fd FD --spool-dir DIR | --probe-only)\n"
           "thimsy-session starts it for a WebDAV or FTP share (linux/src/thimsy-sharefs/README.md).\n";
}

}  // namespace thimsysharefs
