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

// thimsy-sharefs's command line (README.md, "Command line"). thimsy-session's Shares module writes
// it from a share slot's keys (core/ShareMounts.cpp fuseClient); the password never is in it: it
// comes through --password-fd, read to its end.
#pragma once

#include <stdint.h>

#include <string>
#include <vector>

namespace thimsysharefs {

enum class Protocol { Webdav, Ftp };

struct Options {
    int slot = 0;               // 1..4, for the log
    std::string name;           // the share's name, for the log
    Protocol protocol = Protocol::Webdav;
    std::string host;           // a name, an IPv4 address, or an IPv6 address with or without brackets
    int port = 0;               // 0: the protocol's (80, 443, 21; 990 is FTP over implicit TLS)
    std::string path;           // the folder on the server ("" or "/": its own)
    std::string user;           // "": anonymous (FTP) or no sign-in (WebDAV)
    std::string password;       // read from passwordFd
    bool tls = false;           // https; FTP: AUTH TLS (explicit) on any port but 990, implicit on 990
    bool insecure = false;      // with tls: accept a certificate that is self-signed or for another name
    bool readOnly = false;
    int fuseFd = -1;            // the opened /dev/fuse the session mounts with
    int passwordFd = -1;
    int statusFd = -1;          // "probed\n" once the server answered
    int goFd = -1;              // "go\n" once the session mounted
    std::string spoolDir;       // where a file being written is kept until it is sent
    int gid = -1;               // the group the share's files show (-1: this process's own)
    bool probeOnly = false;     // reach the server, print "ok" or the error, exit (by hand)
    // Not on the command line; the tests make them small. A transfer that moves nothing for quietS
    // seconds is ended. Once a WebDAV upload is out, its answer may take a second more for each
    // quietStep bytes: a proxy hands the file on only then, or the server moves it to another disk.
    int quietS = 30;
    uint64_t quietStep = 16u << 20;
};

// args: argv without the program. False with *err for an unknown option, a missing value, a bad
// number, no --type or --host, or (unless --probe-only) a missing descriptor or spool folder.
bool parseOptions(const std::vector<std::string>& args, Options* out, std::string* err);
std::string usage();

}  // namespace thimsysharefs
