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

// The host's fake Http and FileOps (platform/host/Http.cpp, FileOps.cpp; CU-HTTP-SEAM): loopback
// URLs fetched as they are, other hosts sent to THIMSY_HTTP_FIXTURE's server or refused at once, the
// {"ev":"http"} and {"ev":"fileops"} events, and the file operations done in the scratch folder.

#include <stdlib.h>

#include <string>

#include <gtest/gtest.h>

#include "headless_test_util.h"
#include "platform/host/HostControl.h"
#include "platform/seams/FileOps.h"
#include "platform/seams/Http.h"
#include "test/host/fixtures/http/mini_server.h"

namespace nanoseam {
namespace http {
std::string hostFetchTarget(const std::string& url);  // platform/host/Http.cpp
}  // namespace http
}  // namespace nanoseam

using nanoseam::http::Request;
using nanoseam::http::Response;
using nanoseam::http::Status;
namespace http = nanoseam::http;
namespace fo = nanoseam::fileops;

TEST(FakeHttp, Rewrite) {
    unsetenv("THIMSY_HTTP_FIXTURE");
    EXPECT_EQ(http::hostFetchTarget("http://127.0.0.1:9/x"), "http://127.0.0.1:9/x");
    EXPECT_EQ(http::hostFetchTarget("https://localhost/x?y"), "https://localhost/x?y");
    EXPECT_EQ(http::hostFetchTarget("http://[::1]:80/"), "http://[::1]:80/");
    EXPECT_EQ(http::hostFetchTarget("https://gitlab.com/es-de/themes.json"), "");
    EXPECT_EQ(http::hostFetchTarget("http://127.example.com/x"), "");  // a name, not an address
    setenv("THIMSY_HTTP_FIXTURE", "http://127.0.0.1:8765/", 1);
    EXPECT_EQ(http::hostFetchTarget("https://gitlab.com/es-de/themes.json"),
              "http://127.0.0.1:8765/gitlab.com/es-de/themes.json");
    EXPECT_EQ(http::hostFetchTarget("https://ipapi.co"), "http://127.0.0.1:8765/ipapi.co/");
    EXPECT_EQ(http::hostFetchTarget("http://ip-api.com/line/?fields=timezone"),
              "http://127.0.0.1:8765/ip-api.com/line/?fields=timezone");
    EXPECT_EQ(http::hostFetchTarget("http://u:p@example.com:81/a"), "http://127.0.0.1:8765/example.com:81/a");
    unsetenv("THIMSY_HTTP_FIXTURE");
}

TEST(FakeHttp, FetchesLoopbackAndRecords) {
    headless_test::TmpDir dir;
    http_fixture::MiniServer server;
    ASSERT_TRUE(server.ok());
    const std::string events = dir / "events.jsonl";
    ASSERT_TRUE(nanohost::openEvents(events));
    unsetenv("THIMSY_HTTP_FIXTURE");

    Request q;
    q.url = server.url("/hello");
    std::string body;
    Response r = http::get(q, &body, 4096);
    EXPECT_EQ(r.status, Status::Ok);
    EXPECT_EQ(body, "hello world");

    // Another host without a fixture: refused at once, nothing sent.
    const int before = server.requests();
    q.url = "https://gitlab.com/es-de/themes/themes-list/-/raw/master/themes.json";
    r = http::get(q, &body, 4096);
    EXPECT_EQ(r.status, Status::Network);
    EXPECT_EQ(r.transportCode, 7);
    EXPECT_TRUE(body.empty());
    EXPECT_EQ(server.requests(), before);

    // With the fixture: the path carries the host, so its server serves <root>/gitlab.com/...
    setenv("THIMSY_HTTP_FIXTURE", server.origin().c_str(), 1);
    r = http::get(q, &body, 4096);
    unsetenv("THIMSY_HTTP_FIXTURE");
    EXPECT_EQ(r.status, Status::HttpError);  // the mini server has no such file
    EXPECT_EQ(server.lastRequest().compare(0, 60, "GET /gitlab.com/es-de/themes/themes-list/-/raw/master/themes"), 0)
            << server.lastRequest();

    // A download lands in the jail's folder.
    q.url = server.url("/big");
    r = http::download(q, dir / "big.bin");
    EXPECT_EQ(r.status, Status::Ok);
    EXPECT_EQ(headless_test::readFile(dir / "big.bin").size(), http_fixture::kBigSize);

    const std::string text = headless_test::readFile(events);
    EXPECT_NE(text.find("{\"ev\":\"http\""), std::string::npos) << text;
    EXPECT_NE(text.find("\"fn\":\"get\",\"url\":\"" + server.url("/hello") + "\""), std::string::npos) << text;
    EXPECT_NE(text.find("\"status\":\"network\""), std::string::npos) << text;
    EXPECT_NE(text.find("\"fn\":\"download\""), std::string::npos) << text;
    ASSERT_TRUE(nanohost::openEvents(""));
}

TEST(FakeFileOps, DoesTheWorkAndRecords) {
    headless_test::TmpDir dir;
    const std::string events = dir / "events.jsonl";
    ASSERT_TRUE(nanohost::openEvents(events));
    EXPECT_TRUE(fo::makeDirs(dir / "themes/.dl_stage/repo-main"));
    ASSERT_TRUE(headless_test::writeFile(dir / "themes/.dl_stage/repo-main/capabilities.xml", "<theme/>"));
    EXPECT_TRUE(fo::moveTo(dir / "themes/.dl_stage/repo-main", dir / "themes/repo"));
    EXPECT_TRUE(fo::fixOwnership(dir / "themes/repo", fo::Owner::System, true));
    EXPECT_TRUE(fo::removeTree(dir / "themes/.dl_stage"));
    EXPECT_EQ(headless_test::readFile(dir / "themes/repo/capabilities.xml"), "<theme/>");
    EXPECT_FALSE(fo::removeTree("/"));
    const std::string text = headless_test::readFile(events);
    EXPECT_NE(text.find("\"fn\":\"makeDirs\""), std::string::npos) << text;
    EXPECT_NE(text.find("\"fn\":\"moveTo\""), std::string::npos) << text;
    EXPECT_NE(text.find("\"owner\":\"system\",\"recursive\":true,\"ok\":true"), std::string::npos) << text;
    EXPECT_NE(text.find("\"fn\":\"removeTree\",\"path\":\"/\",\"ok\":false"), std::string::npos) << text;
    ASSERT_TRUE(nanohost::openEvents(""));
}
