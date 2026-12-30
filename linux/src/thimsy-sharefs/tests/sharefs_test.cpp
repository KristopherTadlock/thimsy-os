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

// thimsy-sharefs's cores (DECISIONS.md CU-WEBDAV): the command line, the error names and exit codes
// the session reads, URLs and hrefs, PROPFIND's multistatus, FTP listings, the attribute cache, how new
// content takes a file's place, and the file system over a fake server (reads ahead, writes kept and
// sent whole, a temporary file renamed over the old one, folders that are not empty, read-only
// shares). No libcurl or libfuse.

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "AttrCache.h"
#include "Backend.h"
#include "DavXml.h"
#include "FsCore.h"
#include "FtpLinks.h"
#include "FtpList.h"
#include "Options.h"
#include "ShareTypes.h"
#include "StoreBeside.h"
#include "Url.h"
#include "gtest/gtest.h"

using namespace thimsysharefs;

namespace {

std::vector<std::string> sessionArgs() {
    // As thimsy-session's ShareMounts.cpp fuseClient writes them.
    return {"--slot", "3", "--name", "Dav", "--type", "webdav", "--host", "nas", "--port", "5006",
            "--path", "/dav/Games", "--user", "kris", "--fuse-fd", "3", "--password-fd", "4",
            "--status-fd", "5", "--go-fd", "6", "--spool-dir", "/storage/.cache/thimsy-sharefs/3", "--gid", "1003",
            "--tls", "--insecure", "--read-only"};
}

}  // namespace

// ---- The command line and the session's contract ------------------------------------------------

TEST(SharefsOptions, TheSessionsCommandLine) {
    Options o;
    std::string err;
    ASSERT_TRUE(parseOptions(sessionArgs(), &o, &err)) << err;
    EXPECT_EQ(o.slot, 3);
    EXPECT_EQ(o.name, "Dav");
    EXPECT_TRUE(o.protocol == Protocol::Webdav);
    EXPECT_EQ(o.host, "nas");
    EXPECT_EQ(o.port, 5006);
    EXPECT_EQ(o.path, "/dav/Games");
    EXPECT_EQ(o.user, "kris");
    EXPECT_EQ(o.fuseFd, 3);
    EXPECT_EQ(o.passwordFd, 4);
    EXPECT_EQ(o.statusFd, 5);
    EXPECT_EQ(o.goFd, 6);
    EXPECT_EQ(o.spoolDir, "/storage/.cache/thimsy-sharefs/3");
    EXPECT_EQ(o.gid, 1003);   // group library: games and apps write the share too (ROOT-ORDERS-1)
    EXPECT_TRUE(o.tls);
    EXPECT_TRUE(o.insecure);
    EXPECT_TRUE(o.readOnly);
    EXPECT_FALSE(o.probeOnly);
    EXPECT_TRUE(o.password.empty());   // never on the command line
}

TEST(SharefsOptions, Refusals) {
    Options o;
    std::string err;
    EXPECT_FALSE(parseOptions({"--host", "nas", "--probe-only"}, &o, &err));   // no type
    EXPECT_FALSE(parseOptions({"--type", "smb", "--host", "nas", "--probe-only"}, &o, &err));
    EXPECT_FALSE(parseOptions({"--type", "ftp", "--probe-only"}, &o, &err));   // no host
    EXPECT_FALSE(parseOptions({"--type", "ftp", "--host", "nas", "--port", "70000", "--probe-only"}, &o, &err));
    EXPECT_FALSE(parseOptions({"--type", "ftp", "--host", "nas", "--port", "21x", "--probe-only"}, &o, &err));
    EXPECT_FALSE(parseOptions({"--type", "ftp", "--host", "nas", "--bogus", "1", "--probe-only"}, &o, &err));
    EXPECT_FALSE(parseOptions({"--type", "ftp", "--host", "nas", "--user"}, &o, &err));
    EXPECT_FALSE(parseOptions({"--type", "ftp", "--host", "nas"}, &o, &err));   // no descriptors
    EXPECT_NE(err.find("--probe-only"), std::string::npos);
    std::vector<std::string> noSpool = sessionArgs();
    noSpool.pop_back();   // not read-only, and
    noSpool.erase(noSpool.begin() + 22, noSpool.begin() + 24);   // no spool folder
    EXPECT_FALSE(parseOptions(noSpool, &o, &err));
    // By hand: probing needs no descriptors; --insecure means nothing without --tls.
    ASSERT_TRUE(parseOptions({"--type", "ftp", "--host", "nas", "--insecure", "--probe-only"}, &o, &err)) << err;
    EXPECT_TRUE(o.protocol == Protocol::Ftp);
    EXPECT_FALSE(o.insecure);
    EXPECT_EQ(o.port, 0);
    EXPECT_EQ(o.gid, -1);   // the process's own
    EXPECT_FALSE(parseOptions({"--type", "ftp", "--host", "nas", "--gid", "library", "--probe-only"}, &o, &err));
    EXPECT_FALSE(parseOptions({"--type", "ftp", "--host", "nas", "--gid", "-1", "--probe-only"}, &o, &err));
}

TEST(SharefsErrors, NamesAndExitCodesAsTheSessionReadsThem) {
    // Nano's names in its order; the session reads 20 + the number (ShareMounts.cpp resultFromExitCode).
    const char* names[] = {"", "unreachable", "signin", "notfound", "denied", "certificate", "tls", "protocol", "failed"};
    for (int i = 0; i <= 8; i++) {
        const Error e = static_cast<Error>(i);
        EXPECT_STREQ(errorKey(e), names[i]);
        EXPECT_EQ(exitCodeFor(e), i == 0 ? 0 : 20 + i);
    }
    EXPECT_EQ(exitCodeFor(Error::SignIn), 22);
    EXPECT_EQ(exitCodeFor(Error::Failed), 28);
}

TEST(SharefsErrors, HttpStatuses) {
    EXPECT_TRUE(classifyHttpStatus(207) == Error::None);
    EXPECT_TRUE(classifyHttpStatus(401) == Error::SignIn);
    EXPECT_TRUE(classifyHttpStatus(403) == Error::Denied);
    EXPECT_TRUE(classifyHttpStatus(404) == Error::NotFound);
    EXPECT_TRUE(classifyHttpStatus(405) == Error::Protocol);   // a web server without WebDAV
    EXPECT_TRUE(classifyHttpStatus(400) == Error::Protocol);
    EXPECT_TRUE(classifyHttpStatus(301) == Error::Protocol);
    EXPECT_TRUE(classifyHttpStatus(500) == Error::Failed);
    EXPECT_EQ(errnoForHttpStatus(201), 0);
    EXPECT_EQ(errnoForHttpStatus(403), EACCES);
    EXPECT_EQ(errnoForHttpStatus(404), ENOENT);
    EXPECT_EQ(errnoForHttpStatus(409), ENOENT);
    EXPECT_EQ(errnoForHttpStatus(412), EEXIST);
    EXPECT_EQ(errnoForHttpStatus(507), ENOSPC);
    EXPECT_EQ(errnoForHttpStatus(502), EIO);
}

// Where a wrong yes stores over the old save, and a wrong no never saves at all.
TEST(SharefsErrors, WhatARefusedNameLooksLike) {
    for (long reply : {500L, 501L, 550L, 553L}) EXPECT_TRUE(ftpRefusesName(reply)) << reply;
    // Not now, or no room.
    for (long reply : {0L, 226L, 421L, 425L, 450L, 451L, 452L, 552L}) EXPECT_FALSE(ftpRefusesName(reply)) << reply;
    for (long status : {403L, 404L, 405L, 409L, 500L, 501L}) EXPECT_TRUE(httpMayRefuseName(status)) << status;
    for (long status : {0L, 201L, 408L, 413L, 423L, 429L, 502L, 503L, 504L, 507L}) {
        EXPECT_FALSE(httpMayRefuseName(status)) << status;
    }
}

// After these a MOVE may still be done: storing over the old name then could empty the new file.
TEST(SharefsErrors, WhatIsOnlyNotNow) {
    for (long status : {408L, 423L, 429L, 503L, 504L}) EXPECT_TRUE(httpNotNow(status)) << status;
    // A proxy's 502 is its answer to every MOVE.
    for (long status : {0L, 201L, 403L, 404L, 405L, 409L, 500L, 501L, 502L, 507L}) {
        EXPECT_FALSE(httpNotNow(status)) << status;
    }
}

// Some servers refuse a name with the same reply (ProFTPD's 550) when the disk is full.
TEST(SharefsErrors, AnFtpServerThatSaysItIsFull) {
    EXPECT_TRUE(ftpSaysFull("550 .state.thimsy-part: No space left on device\r\n"));
    EXPECT_TRUE(ftpSaysFull("550 x: Disk quota exceeded\r\n"));
    EXPECT_TRUE(ftpSaysFull("150 go\r\n550 There is not enough space on the disk.\r\n"));
    EXPECT_FALSE(ftpSaysFull("550 .Space Quota.sav.thimsy-part: Permission denied\r\n"));
    EXPECT_FALSE(ftpSaysFull("230 Quota exceeded soon, no space left\r\n550 Not allowed\r\n"));   // a welcome
    EXPECT_FALSE(ftpSaysFull(""));
    EXPECT_FALSE(ftpSaysFull("\r\n"));
}

// ---- URLs ------------------------------------------------------------------------------------------

TEST(SharefsUrl, PathsAndEncoding) {
    EXPECT_EQ(splitPath("//a/./b/"), (std::vector<std::string>{"a", "b"}));
    EXPECT_EQ(parentPath("/a/b"), "/a");
    EXPECT_EQ(parentPath("/a"), "/");
    EXPECT_EQ(parentPath("/"), "/");
    EXPECT_EQ(baseName("/a/b c"), "b c");
    EXPECT_EQ(baseName("/"), "");
    EXPECT_EQ(childPath("/", "x"), "/x");
    EXPECT_EQ(childPath("/a", "x"), "/a/x");
    EXPECT_EQ(partPath("/a/b c.srm"), "/a/.b c.srm.thimsy-part");
    EXPECT_EQ(partPath("/x"), "/.x.thimsy-part");
    EXPECT_EQ(percentEncodeSegment("a b#?%&+~._-Z9"), "a%20b%23%3F%25%26%2B~._-Z9");
    EXPECT_EQ(percentEncodeSegment("\xc3\xa9"), "%C3%A9");
    EXPECT_EQ(percentDecode("a%20b%c3%A9%2"), "a b\xc3\xa9%2");
    EXPECT_EQ(percentDecode("100%zz"), "100%zz");
}

TEST(SharefsUrl, Endpoints) {
    Options o;
    o.protocol = Protocol::Webdav;
    o.host = "nas";
    o.port = 5006;
    o.tls = true;
    o.path = "/dav/My Games/";
    Endpoint ep = endpointFor(o);
    EXPECT_EQ(urlOf(ep, "/", true), "https://nas:5006/dav/My%20Games/");
    EXPECT_EQ(urlOf(ep, "/", false), "https://nas:5006/dav/My%20Games/");   // the share's folder ends in "/"
    EXPECT_EQ(urlOf(ep, "/PS1/a#b.cue", false), "https://nas:5006/dav/My%20Games/PS1/a%23b.cue");
    EXPECT_EQ(urlOf(ep, "/PS1", true), "https://nas:5006/dav/My%20Games/PS1/");
    EXPECT_EQ(serverPathOf(ep, "/PS1"), "/dav/My Games/PS1");
    EXPECT_EQ(serverPathOf(ep, "/"), "/dav/My Games");
    o.path.clear();
    o.port = 0;
    o.tls = false;
    o.host = "fd00::5";
    ep = endpointFor(o);
    EXPECT_EQ(urlOf(ep, "/", true), "http://[fd00::5]/");
    EXPECT_EQ(serverPathOf(ep, "/"), "/");
    // FTP: explicit TLS on 21, implicit on 990; commands relative to the sign-in folder.
    o.protocol = Protocol::Ftp;
    o.host = "[fd00::5]";
    o.tls = true;
    o.path = "games\\psx";
    ep = endpointFor(o);
    EXPECT_EQ(ep.scheme, "ftp");
    EXPECT_EQ(urlOf(ep, "/a b", false), "ftp://[fd00::5]/games/psx/a%20b");
    EXPECT_EQ(ftpCommandPath(ep, "/a b"), "games/psx/a b");
    o.path.clear();
    o.port = 990;
    ep = endpointFor(o);
    EXPECT_EQ(ep.scheme, "ftps");
    EXPECT_EQ(urlOf(ep, "/", true), "ftps://[fd00::5]:990/");
    EXPECT_EQ(ftpCommandPath(ep, "/"), ".");
    EXPECT_EQ(ftpCommandPath(ep, "/x"), "x");
}

// Where a file is stored in place, as the server keeps its older versions; elsewhere that risks the old.
TEST(SharefsUrl, ServersThatKeepVersions) {
    for (const char* p : {"/remote.php/dav/files/kris/Saves", "/cloud/remote.php/webdav", "/public.php/webdav",
                          "/public.php/dav/files/Tok3n", "/dav/files/kris", "/dav/files/kris/Saves",
                          "/dav/spaces/some-id", "/dav/public-files/Tok3n"}) {
        EXPECT_TRUE(keepsVersions(p, "kris")) << p;
    }
    for (const char* p : {"/", "/dav", "/dav/files", "/dav/files/games", "/dav/files/kristin", "/nas/dav/spaces",
                          "/my remote.php"}) {
        EXPECT_FALSE(keepsVersions(p, "kris")) << p;
    }
    EXPECT_FALSE(keepsVersions("/dav/files/kris", ""));
}

TEST(SharefsUrl, Hrefs) {
    EXPECT_EQ(hrefPath("https://nas:5006/dav/My%20Games/?x#y"), "/dav/My Games");
    EXPECT_EQ(hrefPath("/dav//a/"), "/dav/a");
    EXPECT_EQ(hrefPath("http://nas"), "/");
    EXPECT_EQ(childNameOf("/dav/My%20Games/PS1/", "/dav/My Games"), "PS1");
    EXPECT_EQ(childNameOf("https://nas/dav/My%20Games/a%25b.iso", "/dav/My Games"), "a%b.iso");
    EXPECT_EQ(childNameOf("/dav/My%20Games/", "/dav/My Games"), "");   // the folder itself
    EXPECT_EQ(childNameOf("/dav/My%20Games/a/b", "/dav/My Games"), "");   // deeper
    EXPECT_EQ(childNameOf("/dav/My%20Games/a%2Fb.iso", "/dav/My Games"), "");   // no name can hold a "/"
    EXPECT_EQ(childNameOf("/other/x", "/dav/My Games"), "");
    EXPECT_EQ(childNameOf("/DAV/my%20games/X", "/dav/My Games"), "X");   // a case-blind server
    EXPECT_EQ(childNameOf("/x", "/"), "x");
}

// ---- WebDAV ----------------------------------------------------------------------------------------

namespace {

const char kListing[] =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<!-- a comment -->\n"
    "<d:multistatus xmlns:d=\"DAV:\" xmlns:s=\"http://sabredav.org/ns\">\n"
    " <d:response><d:href>/dav/My%20Games/</d:href>\n"
    "  <d:propstat><d:prop><d:resourcetype><d:collection/></d:resourcetype>"
    "<d:getlastmodified>Sun, 06 Nov 1994 08:49:37 GMT</d:getlastmodified></d:prop>"
    "<d:status>HTTP/1.1 200 OK</d:status></d:propstat>\n"
    "  <d:propstat><d:prop><d:getcontentlength/></d:prop><d:status>HTTP/1.1 404 Not Found</d:status></d:propstat>\n"
    " </d:response>\n"
    " <d:response><d:href>/dav/My%20Games/Tom%20&amp;%20Jerry.zip</d:href>\n"
    "  <d:propstat><d:prop><d:resourcetype/><d:getcontentlength>123456789012</d:getcontentlength>"
    "<d:getlastmodified>Mon, 01 Jan 2024 00:00:00 GMT</d:getlastmodified></d:prop>"
    "<d:status>HTTP/1.1 200 OK</d:status></d:propstat>\n"
    " </d:response>\n"
    " <D:response xmlns:D=\"DAV:\"><D:href>https://nas:5006/dav/My%20Games/PS1/</D:href>\n"
    "  <D:propstat><D:prop><D:resourcetype><D:collection></D:collection></D:resourcetype></D:prop>"
    "<D:status>HTTP/1.1 200 OK</D:status></D:propstat>\n"
    " </D:response>\n"
    " <d:response><d:href>/dav/My%20Games/gone</d:href><d:status>HTTP/1.1 404 Not Found</d:status></d:response>\n"
    " <d:response><d:href><![CDATA[/dav/My%20Games/caf%C3%A9.txt]]></d:href>\n"
    "  <d:propstat><d:prop><d:getcontentlength> 5 </d:getcontentlength></d:prop></d:propstat>\n"
    " </d:response>\n"
    "</d:multistatus>\n";

}  // namespace

TEST(SharefsDav, Multistatus) {
    std::vector<DavEntry> entries;
    DavQuota quota;
    ASSERT_TRUE(parseMultistatus(kListing, &entries, &quota));
    ASSERT_EQ(entries.size(), 5u);
    EXPECT_EQ(entries[0].href, "/dav/My%20Games/");
    EXPECT_TRUE(entries[0].collection);
    EXPECT_FALSE(entries[0].hasLength);   // listed under the 404 propstat only
    EXPECT_EQ(entries[0].mtime, static_cast<time_t>(784111777));
    EXPECT_EQ(entries[1].href, "/dav/My%20Games/Tom%20&%20Jerry.zip");
    EXPECT_FALSE(entries[1].collection);
    EXPECT_EQ(entries[1].length, 123456789012ULL);
    EXPECT_TRUE(entries[2].collection);
    EXPECT_FALSE(entries[3].ok);
    EXPECT_EQ(entries[4].length, 5u);
    EXPECT_FALSE(quota.known);

    std::vector<Entry> children;
    bool alone = true;
    ASSERT_EQ(davChildren(entries, "/dav/My Games", &children, &alone), 0);
    EXPECT_FALSE(alone);
    ASSERT_EQ(children.size(), 3u);
    EXPECT_EQ(children[0].name, "Tom & Jerry.zip");
    EXPECT_EQ(children[0].size, 123456789012ULL);
    EXPECT_EQ(children[0].mtime, static_cast<time_t>(1704067200));
    EXPECT_EQ(children[1].name, "PS1");
    EXPECT_TRUE(children[1].dir);
    EXPECT_EQ(children[1].size, 0u);
    EXPECT_EQ(children[2].name, "caf\xc3\xa9.txt");

    // A proxy that rewrote the prefix: the folder is the one the others are below.
    std::vector<Entry> proxied;
    ASSERT_EQ(davChildren(entries, "/remote.php/webdav/Games", &proxied, &alone), 0);
    EXPECT_FALSE(alone);
    EXPECT_EQ(proxied.size(), 3u);

    EXPECT_FALSE(parseMultistatus("<html><body>It works</body></html>", &entries, nullptr));
    EXPECT_FALSE(parseMultistatus("", &entries, nullptr));
    // Cut short: an error, not a folder with fewer files.
    std::string cut = kListing;
    cut.resize(cut.rfind("</d:multistatus>"));
    EXPECT_FALSE(parseMultistatus(cut, &entries, nullptr));
}

namespace {

constexpr char kFolder[] = "<propstat><prop><resourcetype><collection/></resourcetype></prop>"
                           "<status>HTTP/1.1 200 OK</status></propstat>";
constexpr char kFile[] = "<propstat><prop><resourcetype/><getcontentlength>7</getcontentlength></prop>"
                         "<status>HTTP/1.1 200 OK</status></propstat>";

std::string response(const std::string& href, const std::string& rest) {
    return "<response><href>" + href + "</href>" + rest + "</response>";
}

std::string status(const std::string& line) { return "<status>" + line + "</status>"; }

std::string multistatus(const std::string& inner) {
    return "<multistatus xmlns=\"DAV:\">" + inner + "</multistatus>";
}

// What a listing of the folder `asked` gives: the names, or the errno. "alone " in front when all rests
// on one path that is not the folder's.
std::string listed(const std::string& responses, const std::string& asked = "/dav/roms") {
    std::vector<DavEntry> entries;
    if (!parseMultistatus(multistatus(responses), &entries, nullptr)) return "broken";
    std::vector<Entry> out;
    bool alone = false;
    const int r = davChildren(entries, asked, &out, &alone);
    if (r != 0) return "errno " + std::to_string(-r);
    std::string s = alone ? "alone " : "";
    for (const Entry& e : out) s += e.name + (e.dir ? "/" : "") + (e.error != 0 ? "!" : "") + " ";
    return s;
}

std::string failed(int e) { return "errno " + std::to_string(e); }

}  // namespace

TEST(SharefsDav, ABrokenListingIsAnError) {
    std::vector<DavEntry> entries;
    const std::string dir = response("/dav/roms/", kFolder);
    // Cut inside an entry, and ended as if it were whole: b.zip would be missing.
    EXPECT_FALSE(parseMultistatus(multistatus(dir + "<response><href>/dav/roms/b.zip</href><propstat><prop>"),
                                  &entries, nullptr));
    // The same between two entries is not to be told from a whole one, but without its end it is.
    EXPECT_FALSE(parseMultistatus("<multistatus>" + dir, &entries, nullptr));
    // A page about an error in the place of the rest.
    EXPECT_FALSE(parseMultistatus("<multistatus>" + dir + "<html><body><p>502</body></html>", &entries, nullptr));
    // An entry outside the multistatus is none of the folder's.
    ASSERT_TRUE(parseMultistatus(response("/dav/roms/x", kFile) + multistatus(dir) + response("/y", kFile),
                                 &entries, nullptr));
    EXPECT_EQ(entries.size(), 1u);
    // A script's warning before the XML, with elements that do not close, does no harm.
    ASSERT_TRUE(parseMultistatus("<br>\n<b>Warning</b>: old function<br>\n<?xml version=\"1.0\"?>" +
                                     multistatus(dir), &entries, nullptr));
    EXPECT_EQ(entries.size(), 1u);
}

TEST(SharefsDav, AHostileAnswerIsReadInAMoment) {
    std::vector<DavEntry> entries;
    std::string nested = "<multistatus>";
    for (int i = 0; i < 200000; i++) nested += "<a>";
    for (int i = 0; i < 200000; i++) nested += "</b>";
    EXPECT_FALSE(parseMultistatus(nested, &entries, nullptr));
    const std::string ands(1000000, '&');   // took half a minute when each looked for its ";" to the end
    ASSERT_TRUE(parseMultistatus(multistatus(response("/" + ands, kFile)), &entries, nullptr));
    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries[0].href.size(), ands.size() + 1);
}

TEST(SharefsDav, StatusLinesWithAndWithoutTheVersion) {
    std::vector<DavEntry> entries;
    const std::string prop = "<prop><resourcetype><collection/></resourcetype>"
                             "<getcontentlength>7</getcontentlength></prop>";
    ASSERT_TRUE(parseMultistatus(
        multistatus(response("/a", "<propstat>" + prop + status("404 Not Found") + "</propstat>") +
                    response("/b", "<propstat>" + prop + status("200 OK") + "</propstat>") +
                    response("/c", status("HTTP/1.1 423 Locked")) + response("/d", status("507"))),
        &entries, nullptr));
    ASSERT_EQ(entries.size(), 4u);
    EXPECT_FALSE(entries[0].collection);
    EXPECT_FALSE(entries[0].hasLength);
    EXPECT_TRUE(entries[1].collection);
    EXPECT_TRUE(entries[1].ok);
    EXPECT_FALSE(entries[2].ok);
    EXPECT_EQ(entries[2].status, 423);
    EXPECT_EQ(entries[3].status, 507);
}

// rmdir sends a DELETE that takes everything when a folder reads as empty.
TEST(SharefsDav, OnlyAFolderTheServerNamedIsEmpty) {
    const std::string dir = response("/dav/roms/", kFolder);
    EXPECT_EQ(listed(dir), "");
    EXPECT_EQ(listed(response("https://nas:5006/dav/roms", kFolder)), "");
    EXPECT_EQ(listed(response("/dav/%72oms/", kFolder)), "");
    EXPECT_EQ(listed(dir + response("/dav/roms/gone", status("HTTP/1.1 404 Not Found"))), "");
    EXPECT_EQ(listed(""), failed(EIO));
    EXPECT_EQ(listed("<response>" + std::string(kFolder) + "</response>"), failed(EIO));
    EXPECT_EQ(listed(dir + "<response>" + kFile + "</response>"), failed(EIO));
    // Something is in it, under a name that cannot be shown.
    EXPECT_EQ(listed(dir + response("/dav/roms/a%2Fb.zip", kFile)), failed(EIO));
    // Nothing but what is gone, and not a word of the folder.
    EXPECT_EQ(listed(response("/dav/roms/gone", status("HTTP/1.1 404 Not Found"))), failed(EIO));
    EXPECT_EQ(listed(response("/dav/roms", kFile)), failed(ENOTDIR));
}

TEST(SharefsDav, AFolderOrFileTheServerRefuses) {
    const std::string dir = response("/dav/roms/", kFolder);
    const std::string a = response("/dav/roms/a.zip", kFile);
    EXPECT_EQ(listed(dir + a + response("/dav/roms/b.sav", status("HTTP/1.1 423 Locked"))), "a.zip b.sav! ");
    EXPECT_EQ(listed(dir + response("/dav/roms/private", status("HTTP/1.1 403 Forbidden"))), "private! ");
    // The server stopped before the end, and says so of the folder: also in another spelling of it.
    const std::string full = status("HTTP/1.1 507 Insufficient Storage");
    EXPECT_EQ(listed(dir + a + response("/dav/roms/", full)), failed(EIO));
    EXPECT_EQ(listed(response("/Dav/Roms/", full) + response("/Dav/Roms/a.zip", kFile)), failed(EIO));
    EXPECT_EQ(listed(response("/dav/roms/", status("HTTP/1.1 403 Forbidden"))), failed(EACCES));
    EXPECT_EQ(davRefusal(410), -ENOENT);
    EXPECT_EQ(davRefusal(423), -EBUSY);
    EXPECT_EQ(davRefusal(507), -EIO);
    EXPECT_EQ(davRefusal(0), -EIO);
}

TEST(SharefsDav, AFolderUnderAnotherPath) {
    // Without an entry of its own, the files are still the folder's.
    EXPECT_EQ(listed(response("/dav/roms/a.zip", kFile)), "a.zip ");
    EXPECT_EQ(listed(response("/dav/roms/a.zip", kFile) + response("/dav/roms/psx/", kFolder)), "a.zip psx/ ");
    // A server that does not tell capitals apart.
    EXPECT_EQ(listed(response("/Dav/Roms/", kFolder) + response("/Dav/Roms/a.zip", kFile)), "a.zip ");
    // Behind a proxy that rewrites the path, in whatever order.
    EXPECT_EQ(listed(response("/roms/", kFolder) + response("/roms/a.zip", kFile)), "a.zip ");
    EXPECT_EQ(listed(response("/roms/a.zip", kFile) + response("/roms/", kFolder)), "a.zip ");
    EXPECT_EQ(listed(response("/srv/", kFolder) + response("/srv/a.zip", kFile), "/"), "a.zip ");
    // Files of a folder that is not named, and is not the one asked for: they looked like an empty one.
    EXPECT_EQ(listed(response("/roms/a.zip", kFile) + response("/roms/b.zip", kFile)), failed(EIO));
    // One path alone may be the empty folder, or the only folder in it: the backend asks.
    EXPECT_EQ(listed(response("/roms/", kFolder)), "alone ");
    EXPECT_EQ(listed(response("/Dav/Roms/", kFolder)), "alone ");
}

TEST(SharefsDav, QuotaEntitiesAndBodies) {
    const std::string xml =
        "<multistatus xmlns=\"DAV:\"><response><href>/</href><propstat><prop>"
        "<quota-available-bytes>1000</quota-available-bytes><quota-used-bytes>24</quota-used-bytes>"
        "<displayname>a &lt;b&gt; &#233;&#x41; &bogus; &</displayname>"
        "</prop><status>HTTP/1.1 200 OK</status></propstat></response></multistatus>";
    std::vector<DavEntry> entries;
    DavQuota quota;
    ASSERT_TRUE(parseMultistatus(xml, &entries, &quota));
    EXPECT_TRUE(quota.known);
    EXPECT_EQ(quota.available, 1000u);
    EXPECT_EQ(quota.used, 24u);
    EXPECT_NE(propfindBody(false).find("getcontentlength"), std::string::npos);
    EXPECT_NE(propfindBody(true).find("quota-available-bytes"), std::string::npos);
}

TEST(SharefsDav, Dates) {
    EXPECT_EQ(parseHttpDate("Sun, 06 Nov 1994 08:49:37 GMT"), static_cast<time_t>(784111777));
    EXPECT_EQ(parseHttpDate("Sunday, 06-Nov-94 08:49:37 GMT"), static_cast<time_t>(784111777));
    EXPECT_EQ(parseHttpDate("Sun Nov  6 08:49:37 1994"), static_cast<time_t>(784111777));
    EXPECT_EQ(parseHttpDate("tomorrow"), static_cast<time_t>(0));
    EXPECT_EQ(parseHttpDate("Sun, 06 Foo 1994 08:49:37 GMT"), static_cast<time_t>(0));
}

// ---- FTP -------------------------------------------------------------------------------------------

TEST(SharefsFtp, Mlsd) {
    const std::string listing =
        "type=cdir;modify=20260101120000; .\r\n"
        "type=pdir;modify=20260101120000; ..\r\n"
        "type=dir;modify=20260102030405;UNIX.mode=0755; PS1\r\n"
        "Type=File;Size=1024;Modify=20260102030405.123; Crash Bandicoot (USA).chd\r\n"
        "type=OS.unix=slink:/x;size=4;modify=20260102030405; link\r\n"
        "type=OS.unix=symlink;size=4; another link\r\n"
        "type=OS.unix=chr-1/3; null\r\n"
        "type=weird; skipped\r\n"
        "no facts here\r\n";
    const std::vector<Entry> e = parseListing(listing, true, 0);
    ASSERT_EQ(e.size(), 4u);
    EXPECT_EQ(e[0].name, "PS1");
    EXPECT_TRUE(e[0].dir);
    EXPECT_EQ(e[0].mtime, static_cast<time_t>(1767323045));
    EXPECT_EQ(e[1].name, "Crash Bandicoot (USA).chd");
    EXPECT_EQ(e[1].size, 1024u);
    EXPECT_FALSE(e[1].dir);
    EXPECT_FALSE(e[1].link);
    EXPECT_EQ(e[2].name, "link");
    EXPECT_TRUE(e[2].link);
    EXPECT_EQ(e[2].size, 0u);
    EXPECT_EQ(e[3].name, "another link");
    EXPECT_TRUE(e[3].link);
}

TEST(SharefsFtp, UnixAndDosList) {
    const time_t now = 1767323045;   // 2026-01-02 03:04:05 UTC
    const std::string listing =
        "total 12\r\n"
        "drwxr-xr-x    2 ftp      ftp          4096 Dec 31 23:00 PS1\r\n"
        "-rw-r--r--    1 ftp      ftp      12345678 Jan  1 12:00 Final Fantasy VII (Disc 1).chd\r\n"
        "-rw-r--r--    1 ftp      ftp           100 Jan  1  2020 old.txt\r\n"
        "lrwxrwxrwx    1 ftp      ftp             3 Jan  1  2020 roms -> /mnt/roms\r\n"
        "-rw-r--r--    1 owner          7 Feb  3  2021 onegroup.txt\r\n"
        "crw-r--r--    1 root     root       1,   3 Jan  1  2020 null\r\n"
        "drwxr-xr-x    2 ftp      ftp          4096 Jan  1 12:00 .\r\n"
        "01-15-26  03:45PM       <DIR>          Saturn\r\n"
        "01-15-26  03:45AM                 1234 bios file.bin\r\n"
        "2026-01-15  15:45                    7 iso.txt\r\n";
    const std::vector<Entry> e = parseListing(listing, false, now);
    ASSERT_EQ(e.size(), 8u);
    EXPECT_EQ(e[0].name, "PS1");
    EXPECT_TRUE(e[0].dir);
    // "Dec 31 23:00" read in January is last December's.
    EXPECT_EQ(e[0].mtime, static_cast<time_t>(1767222000));
    EXPECT_EQ(e[1].name, "Final Fantasy VII (Disc 1).chd");
    EXPECT_EQ(e[1].size, 12345678u);
    EXPECT_EQ(e[1].mtime, static_cast<time_t>(1767268800));
    EXPECT_EQ(e[2].mtime, static_cast<time_t>(1577836800));
    EXPECT_EQ(e[3].name, "roms");
    EXPECT_FALSE(e[3].dir);
    EXPECT_TRUE(e[3].link);
    EXPECT_FALSE(e[2].link);
    EXPECT_EQ(e[4].name, "onegroup.txt");
    EXPECT_EQ(e[4].size, 7u);
    EXPECT_EQ(e[5].name, "Saturn");
    EXPECT_TRUE(e[5].dir);
    EXPECT_EQ(e[5].mtime, static_cast<time_t>(1768491900));
    EXPECT_EQ(e[6].name, "bios file.bin");
    EXPECT_EQ(e[6].size, 1234u);
    EXPECT_EQ(e[6].mtime, static_cast<time_t>(1768448700));
    EXPECT_EQ(e[7].name, "iso.txt");
    EXPECT_EQ(e[7].mtime, static_cast<time_t>(1768491900));
}

// One blank parts the date from the name (" Aladdin.zip", a name made to sort first, keeps its own).
TEST(SharefsFtp, UnixListKeepsANamesOwnBlanks) {
    const time_t now = 1767323045;
    std::vector<Entry> e = parseListing(
        "-rw-r--r--    1 ftp      ftp             7 Jan  1 12:00  Aladdin.zip\r\n"
        "-rw-r--r--    1 ftp      ftp             8 Jan  1 12:00 Aladdin.zip\r\n"
        "drwxr-xr-x    2 ftp      ftp          4096 Jan  1  2020   PS1\r\n"
        "lrwxrwxrwx    1 ftp      ftp             3 Jan  1  2020  roms -> /mnt/roms\r\n"
        "-rw-r--r--    1 ftp      ftp             9 Jan  1 12:00 \r\n"
        "01-15-26  03:45PM       <DIR>          Saturn\r\n",
        false, now);
    ASSERT_EQ(e.size(), 5u);
    EXPECT_EQ(e[0].name, " Aladdin.zip");
    EXPECT_EQ(e[0].size, 7u);
    EXPECT_EQ(e[1].name, "Aladdin.zip");
    EXPECT_EQ(e[1].size, 8u);
    EXPECT_EQ(e[2].name, "  PS1");
    EXPECT_TRUE(e[2].dir);
    EXPECT_EQ(e[3].name, " roms");
    EXPECT_TRUE(e[3].link);
    EXPECT_EQ(e[4].name, "Saturn");   // the DOS layout is padded
}

// A server that pads the name column: the blanks every line has are no part of the names.
TEST(SharefsFtp, UnixListWithAPaddedNameColumn) {
    const time_t now = 1767323045;
    std::vector<Entry> e = parseListing(
        "drwxr-xr-x    2 ftp      ftp          4096 Jan  1 12:00   .\r\n"
        "drwxr-xr-x    2 ftp      ftp          4096 Jan  1 12:00   ..\r\n"
        "-rw-r--r--    1 ftp      ftp             7 Jan  1 12:00   Sonic.zip\r\n"
        "lrwxrwxrwx    1 ftp      ftp             3 Jan  1  2020   roms -> /mnt/roms\r\n"
        "-rw-r--r--    1 ftp      ftp             8 Jan  1  2020    Aladdin.zip\r\n",
        false, now);
    ASSERT_EQ(e.size(), 3u);
    EXPECT_EQ(e[0].name, "Sonic.zip");
    EXPECT_EQ(e[1].name, "roms");
    EXPECT_EQ(e[2].name, " Aladdin.zip");
    // "." names no file but shows that nothing is padded: the one file's blank is its own.
    e = parseListing(
        "drwxr-xr-x    2 ftp      ftp          4096 Jan  1 12:00 .\r\n"
        "-rw-r--r--    1 ftp      ftp             7 Jan  1 12:00  Aladdin.zip\r\n",
        false, now);
    ASSERT_EQ(e.size(), 1u);
    EXPECT_EQ(e[0].name, " Aladdin.zip");
}

// A folder whose every name starts with a blank, and no "." line: the server's other listings show that
// the blank is the name's own.
TEST(SharefsFtp, UnixListPaddingIsTheServersNotTheFolders) {
    const time_t now = 1767323045;
    const std::string blankOnly = "-rw-r--r--    1 ftp      ftp             7 Jan  1 12:00  Aladdin.zip\r\n";
    size_t padding = std::string::npos;
    std::vector<Entry> e = parseListing(
        "drwxr-xr-x    2 ftp      ftp          4096 Jan  1 12:00 snes\r\n", false, now, &padding);
    ASSERT_EQ(e.size(), 1u);
    EXPECT_EQ(e[0].name, "snes");
    EXPECT_TRUE(parseListing("", false, now, &padding).empty());
    e = parseListing(blankOnly, false, now, &padding);
    ASSERT_EQ(e.size(), 1u);
    EXPECT_EQ(e[0].name, " Aladdin.zip");
    // A server that pads every line of every listing.
    padding = std::string::npos;
    e = parseListing("drwxr-xr-x    2 ftp      ftp          4096 Jan  1 12:00  snes\r\n", false, now, &padding);
    ASSERT_EQ(e.size(), 1u);
    EXPECT_EQ(e[0].name, "snes");
    e = parseListing(blankOnly, false, now, &padding);
    ASSERT_EQ(e.size(), 1u);
    EXPECT_EQ(e[0].name, "Aladdin.zip");
}

TEST(SharefsFtp, Replies) {
    // What a rename the server refused looks like: the old name taken, the new one not.
    const std::string refused = "250 CWD ok\r\n350 File exists, ready for destination\r\n550 x 350 : denied\r\n";
    EXPECT_TRUE(hasReply(refused, 350));
    EXPECT_TRUE(hasReply(refused, 250));
    EXPECT_TRUE(hasReply(refused, 550));
    EXPECT_FALSE(hasReply("250 CWD ok\r\n550 x 350 : no such file\r\n", 350));
    EXPECT_FALSE(hasReply("", 350));
}

TEST(SharefsFtp, WhereAFolderIs) {
    // The sign-in's own PWD, then the one asked for.
    const std::string replies = "230 ok\r\n257 \"/home\" is here\r\n250 ok\r\n257 \"/disk/my roms\" is here\r\n";
    EXPECT_EQ(pwdFolder(replies), "/disk/my roms");
    EXPECT_EQ(pwdFolder("257 \"/a \"\"b\"\" c\"\r\n"), "/a \"b\" c");
    EXPECT_EQ(pwdFolder("257 \"/\"\r\n"), "/");
    EXPECT_EQ(pwdFolder("250 257 \"/x\"\r\n"), "");
    EXPECT_EQ(pwdFolder("257 /x\r\n"), "");
}

TEST(SharefsFtp, LinkedFoldersNeverLeadRoundInACircle) {
    FtpLinks l;
    EXPECT_FALSE(l.follow("/", "roms", "/disk/roms"));   // nothing to judge it by yet
    l.setBase("/srv/share");
    EXPECT_TRUE(l.follow("/", "roms", "/disk/roms"));
    EXPECT_EQ(l.placeOf("/roms/PS1"), "/disk/roms/PS1");
    EXPECT_EQ(l.placeOf("/saves"), "/srv/share/saves");
    EXPECT_TRUE(l.follow("/", "roms2", "/disk/roms"));      // the same folder twice is no circle
    EXPECT_FALSE(l.follow("/", "self", "/srv/share"));      // the folder it is in
    EXPECT_FALSE(l.follow("/", "up", "/srv"));              // one above it
    EXPECT_FALSE(l.follow("/", "all", "/"));
    EXPECT_FALSE(l.follow("/roms/PS1", "back", "/disk/roms"));
    EXPECT_FALSE(l.follow("/roms", "home", "/srv/share"));  // round through the share's own folder
    EXPECT_TRUE(l.follow("/", "near", "/srv/share2"));      // a longer name, not a folder inside
    // Two folders with a link to each other.
    EXPECT_TRUE(l.follow("/a", "to b", "/srv/share/b"));
    EXPECT_FALSE(l.follow("/a/to b", "to a", "/srv/share/a"));
    // Listed again with the link gone.
    l.forgetIn("/");
    EXPECT_EQ(l.placeOf("/roms/PS1"), "/srv/share/roms/PS1");
    EXPECT_EQ(l.placeOf("/a/to b"), "/srv/share/b");
    // A server that only repeats the way it was asked for: one link deep.
    EXPECT_TRUE(l.follow("/", "x", "/srv/share/x"));
    EXPECT_FALSE(l.follow("/x", "x", "/srv/share/x/x"));
}

// ---- The attribute cache -------------------------------------------------------------------------

namespace {

Entry file(const std::string& name, uint64_t size) {
    Entry e;
    e.name = name;
    e.size = size;
    return e;
}

Entry folder(const std::string& name) {
    Entry e;
    e.name = name;
    e.dir = true;
    return e;
}

}  // namespace

TEST(SharefsCache, ListingsAnswerLookups) {
    AttrCache c(10000, 100);
    Entry e;
    EXPECT_TRUE(c.lookup("/a/x", 0, &e) == AttrCache::Lookup::Unknown);
    c.putListing("/a", {file("x", 1), folder("d")}, 0);
    EXPECT_TRUE(c.lookup("/a/x", 5000, &e) == AttrCache::Lookup::Found);
    EXPECT_EQ(e.size, 1u);
    EXPECT_TRUE(c.lookup("/a/nope", 5000, &e) == AttrCache::Lookup::Missing);
    std::vector<Entry> l;
    EXPECT_TRUE(c.listing("/a", 9999, &l));
    EXPECT_EQ(l.size(), 2u);
    EXPECT_FALSE(c.listing("/a", 10000, &l));   // expired
    EXPECT_TRUE(c.lookup("/a/nope", 10000, &e) == AttrCache::Lookup::Unknown);
    EXPECT_TRUE(c.lookup("/", 0, &e) == AttrCache::Lookup::Unknown);
}

TEST(SharefsCache, ForgetTakesThePathItsInsideAndItsFolder) {
    AttrCache c(10000, 100);
    c.putListing("/", {folder("a"), folder("a b")}, 0);
    c.putListing("/a", {file("x", 1)}, 0);
    c.putListing("/a b", {file("y", 2)}, 0);
    c.forget("/a");
    Entry e;
    EXPECT_TRUE(c.lookup("/a/x", 1, &e) == AttrCache::Lookup::Unknown);
    std::vector<Entry> l;
    EXPECT_FALSE(c.listing("/a", 1, &l));
    EXPECT_FALSE(c.listing("/", 1, &l));                                   // its folder changed
    EXPECT_TRUE(c.lookup("/a b/y", 1, &e) == AttrCache::Lookup::Found);   // a neighbour is kept
    EXPECT_TRUE(c.listing("/a b", 1, &l));
}

TEST(SharefsCache, TooManyEntries) {
    AttrCache c(1000, 4);
    c.putListing("/old", {file("1", 1), file("2", 1)}, 0);
    c.putListing("/new", {file("3", 1), file("4", 1)}, 2000);
    c.put("/new/5", file("5", 1), 2000);   // 5 > 4: the expired ones go
    EXPECT_EQ(c.size(), 3u);
    Entry e;
    EXPECT_TRUE(c.lookup("/new/3", 2001, &e) == AttrCache::Lookup::Found);
    c.putListing("/more", {file("6", 1), file("7", 1)}, 2001);   // still too many: the others go
    EXPECT_EQ(c.size(), 2u);
    EXPECT_TRUE(c.lookup("/more/6", 2001, &e) == AttrCache::Lookup::Found);
    // A folder with more files than fit is kept whole, or every look at a file in it would list it.
    std::vector<Entry> big;
    for (int i = 0; i < 6; i++) big.push_back(file("rom" + std::to_string(i), 1));
    c.putListing("/big", big, 2001);
    EXPECT_EQ(c.size(), 6u);
    EXPECT_TRUE(c.lookup("/big/rom0", 2001, &e) == AttrCache::Lookup::Found);
    EXPECT_TRUE(c.lookup("/big/rom5", 2001, &e) == AttrCache::Lookup::Found);
    EXPECT_TRUE(c.lookup("/big/rom6", 2001, &e) == AttrCache::Lookup::Missing);
}

// ---- How new content takes a file's place ----------------------------------------------------------

namespace {

bool isPart(const std::string& path) {
    return path.find(".thimsy-part") != std::string::npos;
}

// A server's folder and what it allows. The part of /x.sav is /.x.sav.thimsy-part.
class FakeSteps : public StoreSteps {
 public:
    Answer put(const std::string& path, const Upload& u) override {
        const bool part = isPart(path);
        ++(part ? partPuts : inPlacePuts);
        if (away) return {Step::Failed, -EHOSTUNREACH};
        if (part && refusesParts) return {Step::Refused, -EACCES};
        if (locked.count(path) != 0) return {Step::Refused, -EACCES};
        std::string& f = files[path];   // emptied first
        f.clear();
        uint64_t others = 0;
        for (const auto& x : files) others += x.second.size();
        const uint64_t room = disk - std::min(disk, others);
        const uint64_t stops = part && !breaksPartAt.empty() ? breaksPartAt.front() : UINT64_MAX;
        if (part && !breaksPartAt.empty()) breaksPartAt.erase(breaksPartAt.begin());
        f.assign(static_cast<size_t>(std::min({u.size, room, stops})), static_cast<char>('a' + u.content));
        if (!part && breaksInPlace) {
            f.resize(f.size() / 2);
            return {Step::Failed, -EIO};
        }
        if (f.size() == u.size) {
            if (part && scansParts) locked.insert(path);
            return {Step::Done, 0};
        }
        if (tidiesUp) {
            files.erase(path);
            return {Step::Refused, -EIO};
        }
        if (saysFull) return {Step::NoRoom, -ENOSPC};
        return {Step::CutShort, -EIO};
    }
    Answer moveOver(const std::string& from, const std::string& to) override {
        ++moves;
        if (renamesNothing) return {Step::Refused, -EACCES};
        if (files.count(from) == 0 || locked.count(from) != 0) return {Step::Refused, -EACCES};
        if (losesTheOldOne) {   // DELE done, then no answer to what follows
            files.erase(to);
            return {Step::Failed, -EIO};
        }
        files[to] = files[from];
        files.erase(from);
        if (answerLost) return {Step::Failed, -EIO};
        return {Step::Done, 0};
    }
    Answer drop(const std::string& path) override {
        if (deletesLater) return {Step::Failed, -EBUSY};
        if (deletesNothing || locked.count(path) != 0) return {Step::Refused, -EACCES};
        return files.erase(path) != 0 ? Answer{Step::Done, 0} : Answer{Step::Refused, -EACCES};
    }
    int look(const std::string& path, uint64_t* size) override {
        if (lookError != 0) return lookError;
        const auto it = files.find(path);
        if (it == files.end()) return -ENOENT;
        *size = it->second.size();
        return 0;
    }

    std::map<std::string, std::string> files;
    std::set<std::string> locked;            // in use on the server
    std::vector<uint64_t> breaksPartAt;      // the next stores of a part end after so many bytes
    uint64_t disk = 1 << 20;                 // bytes for all files
    bool saysFull = false;
    bool tidiesUp = false;                   // takes away what it had no room for, and says only "500"
    bool scansParts = false;                 // a virus scanner opens each part that was stored (locked)
    bool away = false;
    bool refusesParts = false;
    bool renamesNothing = false;
    bool deletesNothing = false;
    bool deletesLater = false;
    bool losesTheOldOne = false;
    bool answerLost = false;
    bool breaksInPlace = false;
    int lookError = 0;
    int partPuts = 0;
    int inPlacePuts = 0;
    int moves = 0;
};

const char kPart[] = "/.x.sav.thimsy-part";

class SharefsBeside : public testing::Test {
 protected:
    void SetUp() override { server.files["/x.sav"] = "old save"; }

    // Content number c is so many of the letter c after 'a'.
    int store(uint64_t content, uint64_t size, const std::string& path = "/x.sav") {
        Upload u;
        u.size = size;
        u.keepOld = true;
        u.content = content;
        return beside.store(path, u);
    }

    FakeSteps server;
    StoreBeside beside{server};
};

}  // namespace

TEST_F(SharefsBeside, TheNewContentTakesTheNameWhenItIsWhole) {
    EXPECT_EQ(store(1, 12), 0);
    EXPECT_EQ(server.files["/x.sav"], std::string(12, 'b'));
    EXPECT_EQ(server.files.size(), 1u);
    EXPECT_EQ(server.inPlacePuts, 0);
    server.away = true;
    EXPECT_EQ(store(2, 5), -EHOSTUNREACH);
    EXPECT_EQ(server.files["/x.sav"], std::string(12, 'b'));
}

// Windows' FTP and WebDAV servers, while the connection that broke is still open to them.
TEST_F(SharefsBeside, APartInUseIsBusyAndTheOldFileStays) {
    server.files[kPart] = "ha";
    server.locked = {kPart};
    EXPECT_EQ(store(1, 5), -EBUSY);
    EXPECT_EQ(server.inPlacePuts, 0);
    server.lookError = -EIO;   // not known what is there
    EXPECT_EQ(store(1, 5), -EIO);
    EXPECT_EQ(server.inPlacePuts, 0);
    EXPECT_EQ(server.files["/x.sav"], "old save");
    server.lookError = 0;
    server.locked.clear();
    EXPECT_EQ(store(1, 5), 0);
    EXPECT_EQ(server.files["/x.sav"], "bbbbb");
}

TEST_F(SharefsBeside, AServerThatTakesNoOtherNameIsWrittenToInPlace) {
    server.refusesParts = true;
    EXPECT_EQ(store(1, 12), 0);
    EXPECT_EQ(server.files["/x.sav"], std::string(12, 'b'));
    // One left from another day is taken away first.
    server.files[kPart] = "ha";
    EXPECT_EQ(store(2, 5), 0);
    EXPECT_EQ(server.files["/x.sav"], "ccccc");
    EXPECT_EQ(server.files.count(kPart), 0u);
}

// The old file taken away for the rename, and the Wi-Fi gone before the rename.
TEST_F(SharefsBeside, ATryAgainKeepsTheOnlyWholeCopy) {
    server.losesTheOldOne = true;
    EXPECT_EQ(store(1, 12), -EIO);
    EXPECT_EQ(server.files.count("/x.sav"), 0u);
    server.lookError = -EHOSTUNREACH;
    EXPECT_EQ(store(1, 12), -EHOSTUNREACH);
    server.lookError = 0;
    server.losesTheOldOne = false;
    EXPECT_EQ(store(1, 12), 0);
    EXPECT_EQ(server.partPuts, 1);
    EXPECT_EQ(server.files["/x.sav"], std::string(12, 'b'));
    EXPECT_EQ(server.files.size(), 1u);
}

// The same, and by the next try the program has saved something else, and that breaks too.
TEST_F(SharefsBeside, TheOnlyWholeCopyGetsItsNameBeforeNewerContentIsStored) {
    server.losesTheOldOne = true;
    EXPECT_EQ(store(1, 12), -EIO);
    EXPECT_EQ(server.files.count("/x.sav"), 0u);
    server.losesTheOldOne = false;
    server.breaksPartAt = {2};
    EXPECT_EQ(store(2, 5), -EIO);
    EXPECT_EQ(server.files["/x.sav"], std::string(12, 'b'));
    EXPECT_EQ(store(2, 5), 0);
    EXPECT_EQ(server.files["/x.sav"], "ccccc");
    EXPECT_EQ(server.files.size(), 1u);
    EXPECT_EQ(server.inPlacePuts, 0);
}

TEST_F(SharefsBeside, AnotherFilesStoreDoesNotMakeItForgetTheOnlyWholeCopy) {
    server.losesTheOldOne = true;
    EXPECT_EQ(store(1, 12), -EIO);
    server.losesTheOldOne = false;
    EXPECT_EQ(store(2, 5, "/y.sav"), 0);
    EXPECT_EQ(server.partPuts, 2);
    EXPECT_EQ(store(1, 12), 0);
    EXPECT_EQ(server.partPuts, 2);
    EXPECT_EQ(server.files["/x.sav"], std::string(12, 'b'));
    EXPECT_EQ(server.files["/y.sav"], "ccccc");
}

// Renames nothing, and the store in place breaks.
TEST_F(SharefsBeside, ATryAgainInPlaceLeavesTheWholePartAlone) {
    server.renamesNothing = true;
    server.breaksInPlace = true;
    for (int i = 0; i < 2; i++) {
        EXPECT_EQ(store(1, 12), -EIO);
        EXPECT_EQ(server.files[kPart], std::string(12, 'b'));
    }
    EXPECT_EQ(server.partPuts, 1);
    // Something else to save by now.
    server.breaksInPlace = false;
    EXPECT_EQ(store(2, 12), 0);
    EXPECT_EQ(server.partPuts, 2);
    EXPECT_EQ(server.files["/x.sav"], std::string(12, 'c'));
    EXPECT_EQ(server.files.size(), 1u);
}

TEST_F(SharefsBeside, ARenameWhoseAnswerWasLostIsDoneAgainFromTheContent) {
    server.answerLost = true;
    EXPECT_EQ(store(1, 12), -EIO);
    server.answerLost = false;
    EXPECT_EQ(store(1, 12), 0);
    EXPECT_EQ(server.partPuts, 2);
    EXPECT_EQ(server.inPlacePuts, 0);
    EXPECT_EQ(server.files["/x.sav"], std::string(12, 'b'));
    EXPECT_EQ(server.files.size(), 1u);
}

// 3 bytes free beside an old file of 8. Also where the new content is no longer than the old: on a
// server with snapshots the emptied file would give no room back.
TEST_F(SharefsBeside, AFullServerKeepsTheOldFile) {
    server.disk = 11;
    for (const bool says : {true, false}) {
        server.saysFull = says;
        for (const uint64_t size : {uint64_t{9}, uint64_t{8}}) {
            EXPECT_EQ(store(size, size), says ? -ENOSPC : -EIO);
            EXPECT_EQ(server.files["/x.sav"], "old save");
            EXPECT_EQ(server.files.count(kPart), 0u);   // it would take the last room
        }
    }
    EXPECT_EQ(server.inPlacePuts, 0);
}

// A WebDAV server's 500 is for a name it does not take, or for what it could not finish.
TEST_F(SharefsBeside, AFullServerThatTidiesUpIsNotOneThatRefusesTheName) {
    server.tidiesUp = true;
    server.disk = 11;
    EXPECT_EQ(store(1, 10), -EIO);
    EXPECT_EQ(server.inPlacePuts, 0);
    EXPECT_EQ(server.files["/x.sav"], "old save");
    EXPECT_EQ(server.files.size(), 1u);
}

// 11 bytes free beside an old file of 8: enough for the part, not for the content twice.
TEST_F(SharefsBeside, WhereNothingIsRenamedThePartMakesRoomForTheContent) {
    server.renamesNothing = true;
    server.saysFull = true;
    server.disk = 19;
    EXPECT_EQ(store(1, 10), 0);
    EXPECT_EQ(server.files["/x.sav"], std::string(10, 'b'));
    EXPECT_EQ(server.files.size(), 1u);
}

TEST_F(SharefsBeside, AStoreThatBreaksLeavesNoPart) {
    server.breaksPartAt = {4};
    EXPECT_EQ(store(1, 8), -EIO);
    EXPECT_EQ(server.files["/x.sav"], "old save");
    EXPECT_EQ(server.files.size(), 1u);
    EXPECT_EQ(store(1, 8), 0);
    EXPECT_EQ(server.inPlacePuts, 0);
    EXPECT_EQ(server.files["/x.sav"], std::string(8, 'b'));
}

// Files may be written there, but neither renamed nor deleted.
TEST_F(SharefsBeside, NoMorePartsAreLeftWhereNothingCanBeDeleted) {
    server.renamesNothing = true;
    server.deletesNothing = true;
    EXPECT_EQ(store(1, 12), 0);
    EXPECT_EQ(store(2, 5), 0);
    EXPECT_EQ(server.partPuts, 2);
    EXPECT_EQ(store(3, 6), 0);
    EXPECT_EQ(store(4, 7, "/y.sav"), 0);
    EXPECT_EQ(server.partPuts, 2);
    EXPECT_EQ(server.files["/x.sav"], "dddddd");
    EXPECT_EQ(server.files["/y.sav"], "eeeeeee");
    EXPECT_EQ(server.files.size(), 3u);
}

// Two saves at once, each part opened by a virus scanner that lets go a moment later.
TEST_F(SharefsBeside, APartThatWasInUseForAMomentDoesNotEndTheSafeWay) {
    server.scansParts = true;
    EXPECT_EQ(store(1, 12), 0);
    EXPECT_EQ(store(2, 5, "/y.sav"), 0);
    EXPECT_EQ(server.inPlacePuts, 2);
    server.scansParts = false;
    server.locked.clear();
    EXPECT_EQ(store(3, 6), 0);
    EXPECT_EQ(server.inPlacePuts, 2);
    EXPECT_EQ(server.files["/x.sav"], "dddddd");
    EXPECT_EQ(server.files["/y.sav"], "ccccc");
    EXPECT_EQ(server.files.size(), 2u);
}

// The same on a server that renames but deletes nothing: a rename in between shows that it does.
TEST_F(SharefsBeside, ARenameThatWorksClearsWhatWasInUseBefore) {
    server.deletesNothing = true;
    for (const uint64_t content : {uint64_t{1}, uint64_t{3}}) {
        server.scansParts = true;
        EXPECT_EQ(store(content, 12), 0);
        server.scansParts = false;
        server.locked.clear();
        EXPECT_EQ(store(content + 1, 5), 0);
        EXPECT_EQ(server.files.size(), 1u);
    }
    EXPECT_EQ(server.inPlacePuts, 2);
    EXPECT_EQ(server.partPuts, 4);
}

// "Not now" to every DELETE says nothing about the folder, however often.
TEST_F(SharefsBeside, ADeleteForLaterDoesNotEndTheSafeWay) {
    server.renamesNothing = true;
    server.deletesLater = true;
    for (uint64_t content = 1; content <= 4; content++) EXPECT_EQ(store(content, 5), 0);
    EXPECT_EQ(server.partPuts, 4);
    EXPECT_EQ(server.files["/x.sav"], "eeeee");
}

// ---- The file system over a fake server ----------------------------------------------------------

namespace {

class FakeBackend : public Backend {
 public:
    struct Node {
        bool dir = false;
        std::string data;
    };

    FakeBackend() { nodes["/"] = Node{true, ""}; }

    Error probe(std::string*) override { return Error::None; }
    int stat(const std::string& path, Entry* out) override {
        ++stats;
        auto it = nodes.find(path);
        if (it == nodes.end()) return -ENOENT;
        *out = entryOf(path, it->second);
        return 0;
    }
    int list(const std::string& dir, std::vector<Entry>* out) override {
        ++lists;
        auto it = nodes.find(dir);
        if (it == nodes.end()) return -ENOENT;
        if (!it->second.dir) return -ENOTDIR;
        out->clear();
        for (const auto& n : nodes) {
            if (n.first == "/" || parentPath(n.first) != dir || n.first == unlisted) continue;
            out->push_back(entryOf(n.first, n.second));
            out->back().link = links.count(n.first) != 0;
            out->back().error = refused.count(n.first) != 0 ? -EACCES : 0;
        }
        if (onList) onList();
        return 0;
    }
    int read(const std::string& path, uint64_t off, size_t len, std::string* out) override {
        ++reads;
        auto it = nodes.find(path);
        if (it == nodes.end()) return -ENOENT;
        if (endless) {
            out->assign(len, 'e');
            return 0;
        }
        const std::string& d = it->second.data;
        const size_t end = std::min(d.size(), stopsAt);
        *out = off >= end ? std::string()
                          : d.substr(static_cast<size_t>(off),
                                     std::min({len, mostPerRead, end - static_cast<size_t>(off)}));
        return 0;
    }
    int upload(const std::string& path, const Upload& u) override {
        ++uploads;
        last = u;
        if (onUpload) onUpload();
        if (failUploads) {
            if (leavesPart) nodes[path] = Node{false, "ha"};
            return uploadError;
        }
        std::string d(static_cast<size_t>(u.size), '\0');
        if (u.size > 0 && pread(u.fd, &d[0], d.size(), 0) != static_cast<ssize_t>(u.size)) return -EIO;
        nodes[path] = Node{false, d};
        return 0;
    }
    int makeDir(const std::string& path) override {
        if (nodes.count(path) != 0) return -EEXIST;
        nodes[path] = Node{true, ""};
        return 0;
    }
    int removeFile(const std::string& path) override {
        return nodes.erase(path) != 0 ? 0 : -ENOENT;
    }
    int removeDir(const std::string& path) override {
        ++dirRemovals;
        return nodes.erase(path) != 0 ? 0 : -ENOENT;
    }
    int rename(const std::string& from, const std::string& to, bool, bool replace) override {
        if (caseBlind && from != to && strcasecmp(from.c_str(), to.c_str()) == 0) {
            if (replace) nodes.erase(from);   // what is there under the new name goes first
            return replace ? -ENOENT : -EEXIST;
        }
        for (auto it = nodes.begin(); caseBlind && it != nodes.end(); ++it) {
            if (it->first == to || strcasecmp(it->first.c_str(), to.c_str()) != 0) continue;
            if (!replace) return -EEXIST;
            nodes.erase(it);
            break;
        }
        mayReplace = replace;
        if (!replace && nodes.count(to) != 0) return -EEXIST;
        std::map<std::string, Node> moved;
        for (auto it = nodes.begin(); it != nodes.end();) {
            if (it->first == from || it->first.compare(0, from.size() + 1, from + "/") == 0) {
                moved[to + it->first.substr(from.size())] = it->second;
                it = nodes.erase(it);
            } else {
                ++it;
            }
        }
        if (moved.empty()) return -ENOENT;
        for (auto& m : moved) nodes[m.first] = m.second;
        return 0;
    }
    int space(uint64_t* total, uint64_t* available) override {
        if (spaceTotal == 0) return -ENOSYS;
        *total = spaceTotal;
        *available = spaceFree;
        return 0;
    }

    static Entry entryOf(const std::string& path, const Node& n) {
        Entry e;
        e.name = baseName(path);
        e.dir = n.dir;
        e.size = n.data.size();
        return e;
    }

    std::map<std::string, Node> nodes;
    std::set<std::string> links;     // the nodes that are links, shown as what they point to
    std::set<std::string> refused;   // the nodes that are named but not described
    int stats = 0;
    int lists = 0;
    int reads = 0;
    int uploads = 0;
    int dirRemovals = 0;
    bool failUploads = false;
    int uploadError = -EIO;          // of a failed upload
    bool leavesPart = false;         // of a failed upload, as FTP
    Upload last;                     // what the last upload asked for
    bool mayReplace = false;         // what the last rename asked for
    bool endless = false;            // sends as much as it is asked for, wherever
    bool caseBlind = false;          // for a rename
    std::string unlisted;            // a file no listing has
    uint64_t spaceTotal = 0;         // 0: does not say
    uint64_t spaceFree = 0;
    size_t mostPerRead = SIZE_MAX;   // sends no more than this for one request
    size_t stopsAt = SIZE_MAX;       // sends nothing from here on, whatever the file's size
    std::function<void()> onList;    // as a listing is answered
    std::function<void()> onUpload;  // as an upload begins
};

class SharefsFs : public testing::Test {
 protected:
    void SetUp() override {
        const char* t = getenv("TMPDIR");
        std::string base = std::string(t != nullptr && *t != '\0' ? t : "/tmp") + "/thimsy-sharefs-test-XXXXXX";
        std::vector<char> buf(base.begin(), base.end());
        buf.push_back('\0');
        ASSERT_NE(mkdtemp(buf.data()), nullptr);
        spool = buf.data();
        server.nodes["/games"] = FakeBackend::Node{true, ""};
        server.nodes["/games/a.bin"] = FakeBackend::Node{false, std::string(600 * 1024, 'a')};
        server.nodes["/es_settings.xml"] = FakeBackend::Node{false, "old"};
    }
    void TearDown() override { rmdir(spool.c_str()); }

    FsCore make(bool readOnly = false) {
        FsOptions o;
        o.readOnly = readOnly;
        o.spoolDir = spool;
        o.uid = 1000;
        o.gid = 1003;
        o.pause = [this](int64_t) {
            ++pauses;
            if (onPause) onPause();
        };
        o.spoolFree = [this](uint64_t* total) { *total = spoolTotal; return spoolFree; };
        return FsCore(server, o, [this] { return clock; });
    }

    FakeBackend server;
    std::string spool;
    int64_t clock = 0;
    uint64_t spoolFree = 1ULL << 40;
    uint64_t spoolTotal = 1ULL << 40;
    int pauses = 0;
    std::function<void()> onPause;
};

}  // namespace

TEST_F(SharefsFs, AttributesComeAFolderAtATime) {
    FsCore fs = make();
    struct stat st;
    ASSERT_EQ(fs.getattr("/", 0, &st), 0);
    EXPECT_TRUE(S_ISDIR(st.st_mode));
    EXPECT_EQ(st.st_mode & 07777, 0775u);
    EXPECT_EQ(st.st_uid, 1000u);
    ASSERT_EQ(fs.getattr("/games/a.bin", 0, &st), 0);
    EXPECT_TRUE(S_ISREG(st.st_mode));
    EXPECT_EQ(st.st_mode & 07777, 0664u);
    EXPECT_EQ(st.st_size, 600 * 1024);
    EXPECT_EQ(server.lists, 1);
    EXPECT_EQ(fs.getattr("/games/missing", 0, &st), -ENOENT);
    EXPECT_EQ(server.lists, 1);   // the listing answered
    std::vector<Entry> l;
    ASSERT_EQ(fs.readdir("/games", &l), 0);
    EXPECT_EQ(l.size(), 1u);
    EXPECT_EQ(server.lists, 1);
    EXPECT_EQ(fs.readdir("/es_settings.xml", &l), -ENOTDIR);
    clock += 10000;   // expired: asked again
    ASSERT_EQ(fs.getattr("/games/a.bin", 0, &st), 0);
    EXPECT_EQ(server.lists, 3);   // "/" for es_settings.xml's folder before, "/games" now
}

TEST_F(SharefsFs, ReadsAhead) {
    FsCore fs = make();
    uint64_t fh = 0;
    ASSERT_EQ(fs.open("/games/a.bin", O_RDONLY, &fh), 0);
    std::vector<char> buf(128 * 1024);
    for (int i = 0; i < 4; i++) {
        ASSERT_EQ(fs.read(fh, buf.data(), buf.size(), static_cast<uint64_t>(i) * buf.size()), 128 * 1024);
    }
    EXPECT_EQ(server.reads, 2);   // 256 KiB at a time
    ASSERT_EQ(fs.read(fh, buf.data(), buf.size(), 512 * 1024), 88 * 1024);   // the end
    EXPECT_EQ(fs.read(fh, buf.data(), buf.size(), 600 * 1024), 0);
    EXPECT_EQ(server.reads, 3);
    EXPECT_EQ(buf[0], 'a');
    EXPECT_EQ(fs.release(fh), 0);
    EXPECT_EQ(fs.read(fh, buf.data(), 1, 0), -EBADF);
    EXPECT_EQ(fs.open("/games", O_RDONLY, &fh), -EISDIR);
}

TEST_F(SharefsFs, AServerThatSendsLessThanAskedEndsNoFileEarly) {
    std::string content;
    for (int i = 0; i < 600 * 1024; i++) content.push_back(static_cast<char>('a' + i % 23));
    server.nodes["/games/a.bin"].data = content;
    server.mostPerRead = 100 * 1024;
    FsCore fs = make();
    uint64_t fh = 0;
    ASSERT_EQ(fs.open("/games/a.bin", O_RDONLY, &fh), 0);
    std::vector<char> buf(128 * 1024);
    std::string got;
    for (;;) {
        const int n = fs.read(fh, buf.data(), buf.size(), got.size());
        ASSERT_GE(n, 0);
        if (n == 0) break;
        got.append(buf.data(), static_cast<size_t>(n));
    }
    EXPECT_TRUE(got == content);
    ASSERT_EQ(fs.release(fh), 0);
    // Changed in place (a memory card): the whole file goes back, not its first part.
    ASSERT_EQ(fs.open("/games/a.bin", O_RDWR, &fh), 0);
    ASSERT_EQ(fs.write(fh, "X", 1, 0), 1);
    ASSERT_EQ(fs.release(fh), 0);
    content[0] = 'X';
    EXPECT_TRUE(server.nodes["/games/a.bin"].data == content);
}

TEST_F(SharefsFs, AServerThatStopsBeforeTheEndIsAnError) {
    server.stopsAt = 300 * 1024;   // of 600
    FsCore fs = make();
    uint64_t fh = 0;
    ASSERT_EQ(fs.open("/games/a.bin", O_RDONLY, &fh), 0);
    std::vector<char> buf(128 * 1024);
    EXPECT_EQ(fs.read(fh, buf.data(), buf.size(), 0), 128 * 1024);
    EXPECT_EQ(fs.read(fh, buf.data(), buf.size(), 256 * 1024), -EIO);
    ASSERT_EQ(fs.release(fh), 0);
    // Nothing is sent back from half a file.
    EXPECT_EQ(fs.open("/games/a.bin", O_RDWR, &fh), -EIO);
    EXPECT_EQ(fs.truncate("/games/a.bin", 400 * 1024, 0), -EIO);
    EXPECT_EQ(fs.openHandles(), 0u);
    EXPECT_EQ(server.uploads, 0);
}

TEST_F(SharefsFs, AFileMadeShorterOnTheServerEndsWhereItEndsNow) {
    FsCore fs = make();
    uint64_t fh = 0;
    ASSERT_EQ(fs.open("/games/a.bin", O_RDONLY, &fh), 0);
    server.nodes["/games/a.bin"].data = "short";
    char buf[16] = {};
    EXPECT_EQ(fs.read(fh, buf, sizeof buf, 0), 5);
    EXPECT_EQ(fs.read(fh, buf, sizeof buf, 5), 0);
    struct stat st;
    ASSERT_EQ(fs.getattr("/games/a.bin", 0, &st), 0);
    EXPECT_EQ(st.st_size, 5);
    EXPECT_EQ(fs.release(fh), 0);
}

TEST_F(SharefsFs, ASlowListingIsKeptFromWhenItCame) {
    server.onList = [this] { clock += 12000; };   // longer than a listing is kept
    FsCore fs = make();
    std::vector<Entry> l;
    ASSERT_EQ(fs.readdir("/games", &l), 0);
    EXPECT_EQ(server.lists, 2);   // "/" for the folder itself, then its own
    struct stat st;
    EXPECT_EQ(fs.getattr("/games/a.bin", 0, &st), 0);
    EXPECT_EQ(fs.getattr("/games/missing", 0, &st), -ENOENT);
    EXPECT_EQ(server.lists, 2);
}

TEST_F(SharefsFs, AFileRemovedWhileItIsOpen) {
    // libfuse gives no path for such a file (FuseGlue.cpp makes it empty), only the handle.
    FsCore fs = make();
    uint64_t reader = 0;
    ASSERT_EQ(fs.open("/games/a.bin", O_RDONLY, &reader), 0);
    ASSERT_EQ(fs.unlink("/games/a.bin"), 0);
    char c = 0;
    struct stat st;
    EXPECT_EQ(fs.read(reader, &c, 1, 0), -ENOENT);
    EXPECT_EQ(server.reads, 0);   // an empty path is the share's folder: never asked for
    EXPECT_EQ(fs.getattr("", reader, &st), -ENOENT);
    EXPECT_EQ(fs.release(reader), 0);
    // Two new files, removed before they were ever sent: each handle keeps its own content.
    uint64_t one = 0;
    uint64_t two = 0;
    ASSERT_EQ(fs.create("/one", &one), 0);
    ASSERT_EQ(fs.create("/two", &two), 0);
    ASSERT_EQ(fs.write(one, "1", 1, 0), 1);
    ASSERT_EQ(fs.write(two, "22", 2, 0), 2);
    EXPECT_EQ(fs.unlink("/one"), 0);
    EXPECT_EQ(fs.unlink("/two"), 0);
    ASSERT_EQ(fs.getattr("", two, &st), 0);
    EXPECT_EQ(st.st_size, 2);
    EXPECT_EQ(fs.getattr("/two", 0, &st), -ENOENT);
    EXPECT_EQ(fs.release(one), 0);
    EXPECT_EQ(fs.release(two), 0);
    EXPECT_EQ(server.uploads, 0);
}

TEST_F(SharefsFs, ATemporaryFileRenamedOverTheOldOne) {
    // ES-DE and Nano save a settings file this way.
    FsCore fs = make();
    uint64_t fh = 0;
    ASSERT_EQ(fs.create("/es_settings.xml.tmp", &fh), 0);
    struct stat st;
    ASSERT_EQ(fs.getattr("/es_settings.xml.tmp", 0, &st), 0);   // there before it is sent
    std::vector<Entry> l;
    ASSERT_EQ(fs.readdir("/", &l), 0);
    bool listed = false;
    for (const Entry& e : l) listed = listed || e.name == "es_settings.xml.tmp";
    EXPECT_TRUE(listed);
    ASSERT_EQ(fs.write(fh, "new settings", 12, 0), 12);
    ASSERT_EQ(fs.getattr("/es_settings.xml.tmp", fh, &st), 0);
    EXPECT_EQ(st.st_size, 12);
    EXPECT_EQ(server.uploads, 0);
    ASSERT_EQ(fs.flush(fh), 0);   // close()
    EXPECT_EQ(server.uploads, 1);
    EXPECT_EQ(server.nodes["/es_settings.xml.tmp"].data, "new settings");
    ASSERT_EQ(fs.release(fh), 0);
    EXPECT_EQ(server.uploads, 1);   // nothing changed since
    ASSERT_EQ(fs.rename("/es_settings.xml.tmp", "/es_settings.xml", 0), 0);
    EXPECT_EQ(server.nodes["/es_settings.xml"].data, "new settings");
    EXPECT_EQ(server.nodes.count("/es_settings.xml.tmp"), 0u);
    ASSERT_EQ(fs.getattr("/es_settings.xml", 0, &st), 0);
    EXPECT_EQ(st.st_size, 12);
    EXPECT_EQ(fs.getattr("/es_settings.xml.tmp", 0, &st), -ENOENT);
}

TEST_F(SharefsFs, ARenameOfAFileStillBeingWrittenSendsItFirst) {
    FsCore fs = make();
    uint64_t fh = 0;
    ASSERT_EQ(fs.create("/new.txt", &fh), 0);
    ASSERT_EQ(fs.write(fh, "abc", 3, 0), 3);
    ASSERT_EQ(fs.rename("/new.txt", "/moved.txt", 0), 0);
    EXPECT_EQ(server.nodes["/moved.txt"].data, "abc");
    ASSERT_EQ(fs.write(fh, "d", 1, 3), 1);
    ASSERT_EQ(fs.release(fh), 0);   // the handle followed the rename
    EXPECT_EQ(server.nodes["/moved.txt"].data, "abcd");
    EXPECT_EQ(server.nodes.count("/new.txt"), 0u);
}

TEST_F(SharefsFs, OpeningAFileStillBeingWrittenSendsItFirst) {
    // CU-WEBDAV-15: a new file not sent yet is only in its writer's spool; once its attributes
    // left the cache, a second open still finds it, reading or writing.
    FsCore fs = make();
    uint64_t writer = 0;
    ASSERT_EQ(fs.create("/new.txt", &writer), 0);
    ASSERT_EQ(fs.write(writer, "abc", 3, 0), 3);
    clock += 10000;   // the attribute create() put has expired
    uint64_t reader = 0;
    ASSERT_EQ(fs.open("/new.txt", O_RDONLY, &reader), 0);
    EXPECT_EQ(server.uploads, 1);
    EXPECT_EQ(server.nodes["/new.txt"].data, "abc");
    char buf[8] = {};
    ASSERT_EQ(fs.read(reader, buf, sizeof buf, 0), 3);
    EXPECT_EQ(std::string(buf, 3), "abc");
    ASSERT_EQ(fs.release(reader), 0);
    ASSERT_EQ(fs.write(writer, "d", 1, 3), 1);
    clock += 10000;
    uint64_t second = 0;
    ASSERT_EQ(fs.open("/new.txt", O_RDWR, &second), 0);   // starts from what the first one had
    EXPECT_EQ(server.nodes["/new.txt"].data, "abcd");
    ASSERT_EQ(fs.write(second, "X", 1, 0), 1);
    ASSERT_EQ(fs.release(second), 0);
    EXPECT_EQ(server.nodes["/new.txt"].data, "Xbcd");
    ASSERT_EQ(fs.release(writer), 0);   // nothing written since its last send: not sent again
    EXPECT_EQ(server.nodes["/new.txt"].data, "Xbcd");
}

TEST_F(SharefsFs, OpeningForWritingStartsFromTheServersFile) {
    FsCore fs = make();
    uint64_t fh = 0;
    ASSERT_EQ(fs.open("/es_settings.xml", O_WRONLY, &fh), 0);
    ASSERT_EQ(fs.write(fh, "n", 1, 0), 1);
    ASSERT_EQ(fs.release(fh), 0);
    EXPECT_EQ(server.nodes["/es_settings.xml"].data, "nld");
    ASSERT_EQ(fs.open("/es_settings.xml", O_WRONLY | O_TRUNC, &fh), 0);
    ASSERT_EQ(fs.release(fh), 0);   // truncated: sent empty even with nothing written
    EXPECT_EQ(server.nodes["/es_settings.xml"].data, "");
    // A failed send is the close's error.
    server.failUploads = true;
    ASSERT_EQ(fs.open("/es_settings.xml", O_RDWR, &fh), 0);
    ASSERT_EQ(fs.write(fh, "x", 1, 0), 1);
    EXPECT_EQ(fs.flush(fh), -EIO);
    EXPECT_EQ(fs.release(fh), -EIO);
    EXPECT_EQ(fs.openHandles(), 0u);
}

TEST_F(SharefsFs, TruncateWithoutAHandle) {
    FsCore fs = make();
    ASSERT_EQ(fs.truncate("/es_settings.xml", 1, 0), 0);
    EXPECT_EQ(server.nodes["/es_settings.xml"].data, "o");
    ASSERT_EQ(fs.truncate("/es_settings.xml", 0, 0), 0);
    EXPECT_EQ(server.nodes["/es_settings.xml"].data, "");
    EXPECT_EQ(fs.truncate("/games", 0, 0), -EISDIR);
}

TEST_F(SharefsFs, FoldersAndRemovals) {
    FsCore fs = make();
    ASSERT_EQ(fs.mkdir("/saves"), 0);
    EXPECT_TRUE(server.nodes["/saves"].dir);
    EXPECT_EQ(fs.mkdir("/saves"), -EEXIST);
    EXPECT_EQ(fs.rmdir("/games"), -ENOTEMPTY);   // never a DELETE of a folder with things in it
    EXPECT_EQ(server.dirRemovals, 0);
    EXPECT_EQ(fs.rmdir("/es_settings.xml"), -ENOTDIR);
    EXPECT_EQ(fs.unlink("/games"), -EISDIR);
    ASSERT_EQ(fs.unlink("/games/a.bin"), 0);
    ASSERT_EQ(fs.rmdir("/games"), 0);
    EXPECT_EQ(server.nodes.count("/games"), 0u);
    struct stat st;
    EXPECT_EQ(fs.getattr("/games", 0, &st), -ENOENT);
    EXPECT_EQ(fs.rmdir("/"), -EBUSY);
}

// A save the server holds back for now must not read as missing: the emulator would start a new one.
TEST_F(SharefsFs, AFileTheServerRefusesIsNeitherShownNorMissing) {
    FsCore fs = make();
    server.refused = {"/games/a.bin"};
    struct stat st;
    std::vector<Entry> l;
    ASSERT_EQ(fs.readdir("/games", &l), 0);
    EXPECT_TRUE(l.empty());
    EXPECT_EQ(fs.getattr("/games/a.bin", 0, &st), -EACCES);   // from the listing kept
    clock += 10000;
    EXPECT_EQ(fs.getattr("/games/a.bin", 0, &st), -EACCES);   // asked again
    EXPECT_EQ(fs.rename("/es_settings.xml", "/games/a.bin", 0), -EACCES);
    EXPECT_EQ(server.nodes["/es_settings.xml"].data, "old");
    // The folder looks empty, but is not.
    EXPECT_EQ(fs.rmdir("/games"), -ENOTEMPTY);
    ASSERT_EQ(fs.mkdir("/other"), 0);
    EXPECT_EQ(fs.rename("/other", "/games", 0), -ENOTEMPTY);
    EXPECT_EQ(server.dirRemovals, 0);
    EXPECT_EQ(server.nodes.count("/games/a.bin"), 1u);
}

TEST_F(SharefsFs, RemovingALinkedFolderRemovesOnlyTheLink) {
    FsCore fs = make();
    server.links = {"/games"};
    // In use, and not empty: neither matters, and what it holds stays.
    EXPECT_EQ(fs.rmdir("/games"), 0);
    EXPECT_EQ(server.dirRemovals, 0);
    EXPECT_EQ(server.nodes.count("/games"), 0u);
    EXPECT_EQ(server.nodes.count("/games/a.bin"), 1u);
    struct stat st;
    EXPECT_EQ(fs.getattr("/games", 0, &st), -ENOENT);
}

TEST_F(SharefsFs, RenameRules) {
    FsCore fs = make();
    EXPECT_EQ(fs.rename("/es_settings.xml", "/games", 0), -EISDIR);
    EXPECT_EQ(fs.rename("/games", "/es_settings.xml", 0), -ENOTDIR);
    EXPECT_EQ(fs.rename("/es_settings.xml", "/games/a.bin", kRenameNoReplace), -EEXIST);
    EXPECT_EQ(fs.rename("/es_settings.xml", "/x", kRenameExchange), -EINVAL);
    EXPECT_EQ(fs.rename("/games", "/games/inner", 0), -EINVAL);
    EXPECT_EQ(fs.rename("/missing", "/x", 0), -ENOENT);
    ASSERT_EQ(fs.rename("/games", "/roms", 0), 0);
    EXPECT_EQ(server.nodes.count("/roms/a.bin"), 1u);
    struct stat st;
    EXPECT_EQ(fs.getattr("/roms/a.bin", 0, &st), 0);
    EXPECT_EQ(fs.getattr("/games/a.bin", 0, &st), -ENOENT);
}

TEST_F(SharefsFs, AReadOnlyShareRefusesChanges) {
    FsCore fs = make(true);
    uint64_t fh = 0;
    struct stat st;
    ASSERT_EQ(fs.getattr("/es_settings.xml", 0, &st), 0);
    EXPECT_EQ(st.st_mode & 07777, 0444u);
    EXPECT_EQ(fs.open("/es_settings.xml", O_WRONLY, &fh), -EROFS);
    EXPECT_EQ(fs.create("/x", &fh), -EROFS);
    EXPECT_EQ(fs.mkdir("/x"), -EROFS);
    EXPECT_EQ(fs.unlink("/es_settings.xml"), -EROFS);
    EXPECT_EQ(fs.rename("/es_settings.xml", "/y", 0), -EROFS);
    EXPECT_EQ(fs.truncate("/es_settings.xml", 0, 0), -EROFS);
    ASSERT_EQ(fs.open("/es_settings.xml", O_RDONLY, &fh), 0);
    EXPECT_EQ(fs.release(fh), 0);
}

TEST_F(SharefsFs, SpaceIsNeverZero) {
    FsCore fs = make();
    uint64_t total = 0;
    uint64_t available = 0;
    ASSERT_EQ(fs.statfs(&total, &available), 0);
    EXPECT_EQ(total, 1ULL << 40);
    EXPECT_EQ(available, 1ULL << 40);
}

// The File Explorer replaces a save (written beside it, then renamed over it) while a game has it open.
TEST_F(SharefsFs, WhatWasOpenUnderAReplacedNameNeitherWritesNorReadsTheNewFile) {
    FsCore fs = make();
    uint64_t game = 0;
    uint64_t reader = 0;
    uint64_t copy = 0;
    ASSERT_EQ(fs.open("/es_settings.xml", O_RDWR, &game), 0);
    ASSERT_EQ(fs.open("/es_settings.xml", O_RDONLY, &reader), 0);
    ASSERT_EQ(fs.write(game, "game", 4, 0), 4);
    ASSERT_EQ(fs.create("/copy.tmp", &copy), 0);
    ASSERT_EQ(fs.write(copy, "pasted", 6, 0), 6);
    ASSERT_EQ(fs.release(copy), 0);
    ASSERT_EQ(fs.rename("/copy.tmp", "/es_settings.xml", 0), 0);
    EXPECT_EQ(fs.release(game), 0);
    EXPECT_EQ(server.nodes["/es_settings.xml"].data, "pasted");
    char c = 0;
    EXPECT_EQ(fs.read(reader, &c, 1, 0), -ENOENT);
    EXPECT_EQ(fs.release(reader), 0);
}

TEST_F(SharefsFs, AReaderGoesOnWithWhatWasSentSince) {
    FsCore fs = make();
    uint64_t reader = 0;
    uint64_t writer = 0;
    char buf[8];
    ASSERT_EQ(fs.open("/es_settings.xml", O_RDONLY, &reader), 0);
    ASSERT_EQ(fs.read(reader, buf, sizeof buf, 0), 3);
    ASSERT_EQ(fs.open("/es_settings.xml", O_WRONLY | O_TRUNC, &writer), 0);
    ASSERT_EQ(fs.write(writer, "newer", 5, 0), 5);
    ASSERT_EQ(fs.release(writer), 0);
    ASSERT_EQ(fs.read(reader, buf, sizeof buf, 0), 5);
    EXPECT_EQ(std::string(buf, 5), "newer");
    EXPECT_EQ(fs.release(reader), 0);
}

// A save written as the Wi-Fi drops: the content is gone after the last close.
TEST_F(SharefsFs, ALastSendWaitsForTheServer) {
    FsCore fs = make();
    uint64_t fh = 0;
    ASSERT_EQ(fs.open("/es_settings.xml", O_WRONLY | O_TRUNC, &fh), 0);
    ASSERT_EQ(fs.write(fh, "saved", 5, 0), 5);
    server.failUploads = true;
    onPause = [this] { server.failUploads = pauses < 2; };
    EXPECT_EQ(fs.flush(fh), -EIO);
    EXPECT_EQ(pauses, 0);   // a program that looks at close's answer has it at once
    EXPECT_EQ(fs.release(fh), 0);
    EXPECT_EQ(pauses, 2);
    EXPECT_EQ(server.nodes["/es_settings.xml"].data, "saved");
    // A server that stays away holds up one file, not every one after it.
    onPause = nullptr;
    server.failUploads = true;
    pauses = 0;
    for (int i = 0; i < 2; i++) {
        ASSERT_EQ(fs.open("/es_settings.xml", O_WRONLY | O_TRUNC, &fh), 0);
        EXPECT_EQ(fs.release(fh), -EIO);
        EXPECT_EQ(pauses, 3);
    }
}

// A server that is off takes 10 s to say so, each time, and the share answers nothing meanwhile.
TEST_F(SharefsFs, ALastSendBeginsNoTryAfterTenSeconds) {
    FsCore fs = make();
    uint64_t fh = 0;
    server.failUploads = true;
    server.uploadError = -EHOSTUNREACH;
    server.onUpload = [this] { clock += 10000; };
    ASSERT_EQ(fs.open("/es_settings.xml", O_WRONLY | O_TRUNC, &fh), 0);
    EXPECT_EQ(fs.release(fh), -EHOSTUNREACH);
    EXPECT_EQ(server.uploads, 2);
    EXPECT_EQ(pauses, 1);
}

TEST_F(SharefsFs, ALastSendIsTriedAgainWhenBusyAndNotWhenRefused) {
    FsCore fs = make();
    uint64_t fh = 0;
    server.failUploads = true;
    server.uploadError = -EACCES;
    ASSERT_EQ(fs.open("/es_settings.xml", O_WRONLY | O_TRUNC, &fh), 0);
    EXPECT_EQ(fs.release(fh), -EACCES);
    EXPECT_EQ(pauses, 0);
    server.uploadError = -EBUSY;
    onPause = [this] { server.failUploads = false; };
    ASSERT_EQ(fs.open("/es_settings.xml", O_WRONLY | O_TRUNC, &fh), 0);
    ASSERT_EQ(fs.write(fh, "saved", 5, 0), 5);
    EXPECT_EQ(fs.release(fh), 0);
    EXPECT_EQ(pauses, 1);
    EXPECT_EQ(server.nodes["/es_settings.xml"].data, "saved");
}

TEST_F(SharefsFs, AfterAFailedSendTheServerIsAsked) {
    FsCore fs = make();
    server.failUploads = true;
    server.leavesPart = true;
    uint64_t fh = 0;
    struct stat st;
    ASSERT_EQ(fs.open("/es_settings.xml", O_WRONLY | O_TRUNC, &fh), 0);
    EXPECT_EQ(fs.release(fh), -EIO);
    ASSERT_EQ(fs.getattr("/es_settings.xml", 0, &st), 0);
    EXPECT_EQ(st.st_size, 2);   // not the 3 of before
    // A copy that failed removes its new file: the part of it on the server goes too.
    ASSERT_EQ(fs.create("/copy.tmp", &fh), 0);
    EXPECT_EQ(fs.flush(fh), -EIO);
    EXPECT_EQ(server.nodes.count("/copy.tmp"), 1u);
    EXPECT_EQ(fs.unlink("/copy.tmp"), 0);
    EXPECT_EQ(server.nodes.count("/copy.tmp"), 0u);
    EXPECT_EQ(fs.release(fh), 0);
}

TEST_F(SharefsFs, AnOldFileIsKeptUntilTheNewOneIsThereButALinkIsWrittenThrough) {
    FsCore fs = make();
    uint64_t fh = 0;
    ASSERT_EQ(fs.create("/new.sav", &fh), 0);
    ASSERT_EQ(fs.release(fh), 0);
    EXPECT_FALSE(server.last.keepOld);
    ASSERT_EQ(fs.open("/new.sav", O_WRONLY | O_TRUNC, &fh), 0);
    ASSERT_EQ(fs.release(fh), 0);
    EXPECT_TRUE(server.last.keepOld);
    server.links = {"/es_settings.xml"};
    clock += 10000;
    for (int i = 0; i < 2; i++) {   // the second time from what the mount noted of the first
        ASSERT_EQ(fs.open("/es_settings.xml", O_WRONLY | O_TRUNC, &fh), 0);
        ASSERT_EQ(fs.release(fh), 0);
        EXPECT_FALSE(server.last.keepOld);
    }
}

// The data partition has 128 MiB: a quarter stays free, not the 128 MiB of a large one, which no write
// could ever leave.
TEST_F(SharefsFs, ASmallDataPartitionKeepsAQuarterFree) {
    FsCore fs = make();
    uint64_t fh = 0;
    server.nodes["/big.bin"] = FakeBackend::Node{false, std::string(17 * 1024 * 1024, 'b')};
    spoolTotal = 128ULL << 20;
    spoolFree = 48ULL << 20;   // 32 are kept
    EXPECT_EQ(fs.open("/big.bin", O_RDWR, &fh), -ENOSPC);
    spoolFree = 50ULL << 20;
    ASSERT_EQ(fs.open("/big.bin", O_RDWR, &fh), 0);
    ASSERT_EQ(fs.release(fh), 0);
    EXPECT_EQ(spoolKeeps(1ULL << 40), 128ULL << 20);
}

TEST_F(SharefsFs, ADownloadStaysWithinTheServersSizeAndTheFreeSpace) {
    FsCore fs = make();
    uint64_t fh = 0;
    server.nodes["/big.bin"] = FakeBackend::Node{false, std::string(17 * 1024 * 1024, 'b')};
    spoolFree = 130ULL << 20;   // 128 are kept
    EXPECT_EQ(fs.open("/big.bin", O_RDWR, &fh), -ENOSPC);
    EXPECT_EQ(server.reads, 0);
    ASSERT_EQ(fs.truncate("/big.bin", 4, 0), 0);   // only what stays is fetched
    EXPECT_EQ(server.nodes["/big.bin"].data, "bbbb");
    // A save is written however full the partition is; a game being copied stops.
    spoolFree = 0;
    const std::string piece(1024 * 1024, 'p');
    ASSERT_EQ(fs.create("/copy.tmp", &fh), 0);
    for (uint64_t i = 0; i < 16; i++) {
        ASSERT_EQ(fs.write(fh, piece.data(), piece.size(), i * piece.size()), 1024 * 1024);
    }
    EXPECT_EQ(fs.write(fh, piece.data(), piece.size(), 16 * piece.size()), -ENOSPC);
    ASSERT_EQ(fs.unlink("/copy.tmp"), 0);
    ASSERT_EQ(fs.release(fh), 0);
    // Grown since it was looked up: whole. A server that never ends: an error.
    spoolFree = 1ULL << 40;
    struct stat st;
    ASSERT_EQ(fs.getattr("/games/a.bin", 0, &st), 0);
    server.nodes["/games/a.bin"].data.assign(2 * 1024 * 1024 + 5, 'g');
    ASSERT_EQ(fs.open("/games/a.bin", O_RDWR, &fh), 0);
    ASSERT_EQ(fs.getattr("/games/a.bin", fh, &st), 0);
    EXPECT_EQ(st.st_size, 2 * 1024 * 1024 + 5);
    ASSERT_EQ(fs.release(fh), 0);
    server.endless = true;
    EXPECT_EQ(fs.open("/games/a.bin", O_RDWR, &fh), -EIO);
    EXPECT_EQ(fs.openHandles(), 0u);
}

TEST_F(SharefsFs, AListingHasTheSizeOfAFileBeingWritten) {
    FsCore fs = make();
    uint64_t fh = 0;
    ASSERT_EQ(fs.open("/es_settings.xml", O_RDWR, &fh), 0);
    ASSERT_EQ(fs.write(fh, " and more", 9, 3), 9);
    std::vector<Entry> l;
    ASSERT_EQ(fs.readdir("/", &l), 0);
    ASSERT_EQ(l.size(), 2u);
    for (const Entry& e : l) {
        if (!e.dir) {
            EXPECT_EQ(e.size, 12u);
        }
    }
    ASSERT_EQ(fs.release(fh), 0);
}

TEST_F(SharefsFs, AFolderWithAFileBeingWrittenIsNotEmpty) {
    FsCore fs = make();
    ASSERT_EQ(fs.mkdir("/saves"), 0);
    ASSERT_EQ(fs.mkdir("/other"), 0);
    uint64_t fh = 0;
    ASSERT_EQ(fs.create("/saves/new.sav", &fh), 0);
    EXPECT_EQ(fs.rmdir("/saves"), -ENOTEMPTY);
    EXPECT_EQ(fs.rename("/other", "/saves", 0), -ENOTEMPTY);
    ASSERT_EQ(fs.release(fh), 0);
    EXPECT_EQ(server.nodes.count("/saves/new.sav"), 1u);
}

// Windows' FTP servers, and shares on a disk that does not tell capitals apart.
TEST_F(SharefsFs, ChangingOnlyCapitalsNeverRemovesTheFile) {
    server.caseBlind = true;
    FsCore fs = make();
    EXPECT_EQ(fs.rename("/es_settings.xml", "/ES_settings.xml", 0), -EEXIST);
    EXPECT_EQ(server.nodes["/es_settings.xml"].data, "old");
    // The server may know the capitals of other alphabets too.
    server.nodes["/Pok\xc3\xa9.sav"] = FakeBackend::Node{false, "caught"};
    clock += 10000;
    EXPECT_EQ(fs.rename("/Pok\xc3\xa9.sav", "/POK\xc3\x89.sav", 0), 0);
    EXPECT_FALSE(server.mayReplace);
}

// A save copied from a PC is "ZELDA.srm" there, and the program here writes "Zelda.srm".
TEST_F(SharefsFs, ATemporaryFileReplacesTheOldOneUnderOtherCapitals) {
    server.caseBlind = true;
    server.nodes["/ES_settings.xml.tmp"] = FakeBackend::Node{false, "new"};
    FsCore fs = make();
    EXPECT_EQ(fs.rename("/ES_settings.xml.tmp", "/ES_settings.xml", kRenameNoReplace), -EEXIST);
    ASSERT_EQ(fs.rename("/ES_settings.xml.tmp", "/ES_settings.xml", 0), 0);
    EXPECT_EQ(server.nodes["/ES_settings.xml"].data, "new");
    EXPECT_EQ(server.nodes.count("/es_settings.xml"), 0u);
}

TEST_F(SharefsFs, AFileThatCameSinceTheListingIsReplaced) {
    FsCore fs = make();
    struct stat st;
    ASSERT_EQ(fs.getattr("/es_settings.xml", 0, &st), 0);
    server.nodes["/x.sav"] = FakeBackend::Node{false, "from another device"};
    EXPECT_EQ(fs.rename("/es_settings.xml", "/x.sav", kRenameNoReplace), -EEXIST);
    ASSERT_EQ(fs.getattr("/es_settings.xml", 0, &st), 0);
    server.nodes["/y.sav"] = FakeBackend::Node{false, "later still"};
    ASSERT_EQ(fs.rename("/es_settings.xml", "/y.sav", 0), 0);
    EXPECT_EQ(server.nodes["/y.sav"].data, "old");
    // Under a name that could be the file's own, only one that the server lists.
    ASSERT_EQ(fs.getattr("/y.sav", 0, &st), 0);
    server.nodes["/Y.sav"] = FakeBackend::Node{false, "another file"};
    server.unlisted = "/Y.sav";
    EXPECT_EQ(fs.rename("/y.sav", "/Y.sav", 0), -EEXIST);
    ASSERT_EQ(fs.getattr("/y.sav", 0, &st), 0);
    server.unlisted.clear();
    ASSERT_EQ(fs.rename("/y.sav", "/Y.sav", 0), 0);
    EXPECT_EQ(server.nodes["/Y.sav"].data, "old");
}

// 100 MiB free of which 128 are to stay: a state of 30 MiB written over an old one.
TEST_F(SharefsFs, AFileWithARefusedWriteIsNotSent) {
    server.nodes["/x.state"] = FakeBackend::Node{false, "old state"};
    FsCore fs = make();
    spoolFree = 100ULL << 20;
    const std::string piece(1024 * 1024, 'p');
    uint64_t fh = 0;
    const auto fill = [&] {
        for (uint64_t i = 0; i < 16; i++) {
            ASSERT_EQ(fs.write(fh, piece.data(), piece.size(), i * piece.size()), 1024 * 1024);
        }
        ASSERT_EQ(fs.write(fh, piece.data(), piece.size(), 16 * piece.size()), -ENOSPC);
    };
    ASSERT_EQ(fs.open("/x.state", O_WRONLY | O_TRUNC, &fh), 0);
    fill();
    EXPECT_EQ(fs.write(fh, "end", 3, 0), 3);   // that later ones work changes nothing
    EXPECT_EQ(fs.flush(fh), -ENOSPC);
    EXPECT_EQ(fs.release(fh), -ENOSPC);
    EXPECT_EQ(pauses, 0);
    EXPECT_EQ(server.uploads, 0);
    EXPECT_EQ(server.nodes["/x.state"].data, "old state");
    struct stat st;
    ASSERT_EQ(fs.getattr("/x.state", 0, &st), 0);
    EXPECT_EQ(st.st_size, 9);
    // A new one is not renamed over the old, and is gone once it is closed.
    ASSERT_EQ(fs.create("/x.tmp", &fh), 0);
    fill();
    EXPECT_EQ(fs.rename("/x.tmp", "/x.state", 0), -ENOSPC);
    EXPECT_EQ(fs.release(fh), -ENOSPC);
    EXPECT_EQ(fs.rename("/x.tmp", "/x.state", 0), -ENOENT);
    EXPECT_EQ(server.nodes["/x.state"].data, "old state");
    // Started again, or without what is missing: sent.
    ASSERT_EQ(fs.open("/x.state", O_WRONLY | O_TRUNC, &fh), 0);
    fill();
    ASSERT_EQ(fs.truncate("/x.state", 17 * piece.size(), fh), 0);
    EXPECT_EQ(fs.flush(fh), -ENOSPC);
    ASSERT_EQ(fs.truncate("/x.state", 0, fh), 0);
    ASSERT_EQ(fs.write(fh, "small", 5, 0), 5);
    EXPECT_EQ(fs.release(fh), 0);
    EXPECT_EQ(server.nodes["/x.state"].data, "small");
}

// By this the backend knows a second try.
TEST_F(SharefsFs, ASendSaysWhichContentItIs) {
    FsCore fs = make();
    uint64_t fh = 0;
    server.failUploads = true;
    ASSERT_EQ(fs.open("/es_settings.xml", O_WRONLY | O_TRUNC, &fh), 0);
    ASSERT_EQ(fs.write(fh, "saved", 5, 0), 5);
    EXPECT_EQ(fs.flush(fh), -EIO);
    const uint64_t first = server.last.content;
    EXPECT_NE(first, 0u);
    EXPECT_EQ(fs.flush(fh), -EIO);
    EXPECT_EQ(server.last.content, first);
    ASSERT_EQ(fs.write(fh, "S", 1, 0), 1);
    server.failUploads = false;
    EXPECT_EQ(fs.flush(fh), 0);
    EXPECT_NE(server.last.content, first);
    EXPECT_EQ(fs.release(fh), 0);
}

TEST_F(SharefsFs, SpaceStaysWhatTheServerSaidAndIsAskedAgainAfterADelete) {
    FsCore fs = make();
    server.spaceTotal = 1000;
    server.spaceFree = 10;
    uint64_t total = 0;
    uint64_t available = 0;
    ASSERT_EQ(fs.statfs(&total, &available), 0);
    EXPECT_EQ(available, 10u);
    server.spaceFree = 500;
    ASSERT_EQ(fs.unlink("/games/a.bin"), 0);
    ASSERT_EQ(fs.statfs(&total, &available), 0);
    EXPECT_EQ(available, 500u);
    server.spaceTotal = 0;   // no answer
    clock += 30000;
    ASSERT_EQ(fs.statfs(&total, &available), 0);
    EXPECT_EQ(total, 1000u);
    EXPECT_EQ(available, 500u);
}
