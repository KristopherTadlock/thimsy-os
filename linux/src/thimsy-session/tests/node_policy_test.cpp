// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <fstream>
#include <sstream>
#include <map>
#include <string>
#include <vector>

#include "core/Accounts.h"
#include "core/NodePolicy.h"
#include "gtest/gtest.h"

using namespace thimsy::session;

namespace {

Accounts accounts() {
    Accounts a;
    a.users = parsePasswdFile("root:x:0:0:root:/root:/bin/sh\nnano:x:1000:1000::/:/bin/false\n");
    a.groups = parseGroupFile("root:x:0:\nvideo:x:44:nano\nrender:x:105:nano\ninput:x:104:nano\n"
                              "audio:x:29:nano\nuinput:x:990:\nnano:x:1000:\n");
    return a;
}

std::string repoFile(const std::string& rel) {
    // This file is linux/src/thimsy-session/tests/; the overlay linux/board/common/rootfs-overlay/.
    std::string dir = __FILE__;
    dir.erase(dir.rfind('/') + 1);
    std::ifstream f(dir + "../../../board/common/rootfs-overlay/" + rel);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// A fake /dev for applyNode: path -> stat, and the calls made.
struct FakeDev {
    std::map<std::string, struct stat> nodes;
    std::vector<std::string> calls;
    int failChown = 0;
};
FakeDev* gDev = nullptr;

int fakeLstat(const char* p, struct stat* st) {
    auto it = gDev->nodes.find(p);
    if (it == gDev->nodes.end()) {
        errno = ENOENT;
        return -1;
    }
    *st = it->second;
    return 0;
}
int fakeLchown(const char* p, uid_t u, gid_t g) {
    if (gDev->failChown) {
        errno = gDev->failChown;
        return -1;
    }
    gDev->calls.push_back(std::string("chown ") + p + " " + std::to_string(u) + ":" + std::to_string(g));
    gDev->nodes[p].st_uid = u;
    gDev->nodes[p].st_gid = g;
    return 0;
}
int fakeChmod(const char* p, mode_t m) {
    char buf[8];
    snprintf(buf, sizeof buf, "%04o", static_cast<unsigned>(m));
    gDev->calls.push_back(std::string("chmod ") + p + " " + buf);
    gDev->nodes[p].st_mode = (gDev->nodes[p].st_mode & ~07777) | m;
    return 0;
}
const NodeOps kFakeOps = {fakeLstat, fakeLchown, fakeChmod};

struct stat node(mode_t type, mode_t mode, uid_t uid = 0, gid_t gid = 0) {
    struct stat st = {};
    st.st_mode = type | mode;
    st.st_uid = uid;
    st.st_gid = gid;
    return st;
}

}  // namespace

TEST(Accounts, PasswdAndGroups) {
    Accounts a = accounts();
    uid_t u = 99;
    gid_t g = 99;
    EXPECT_TRUE(a.uid("nano", &u));
    EXPECT_EQ(u, 1000u);
    EXPECT_TRUE(a.uid("0", &u));
    EXPECT_EQ(u, 0u);
    EXPECT_FALSE(a.uid("games", &u));
    EXPECT_TRUE(a.gid("video", &g));
    EXPECT_EQ(g, 44u);
    EXPECT_TRUE(a.gid("1000", &g));
    EXPECT_EQ(g, 1000u);
    EXPECT_FALSE(a.gid("plugdev", &g));
    EXPECT_FALSE(a.gid("", &g));
}

TEST(NodePolicy, ParsesMdevLines) {
    std::vector<std::string> notes;
    std::vector<NodeRule> r = parseNodeRules(
        "# comment\n\n"
        "dri/card[0-9]+ root:video 0660\n"
        "event[0-9]+\troot:input 660\n"
        "@189,0 root:usb 0660\n"
        "$MODALIAS=.* root:root 0660 @modprobe\n"
        "-sd[a-z] root:disk 0660\n"
        "null root:root 0666 >null2\n"
        "foo root 0660\n"
        "foo root:video 0999\n"
        "foo root:video 4755\n"
        "foo[ root:video 0660\n",
        "nano.conf", &notes);
    ASSERT_EQ(r.size(), 2u);
    EXPECT_EQ(r[0].pattern, "dri/card[0-9]+");
    EXPECT_TRUE(r[0].wholePath);
    EXPECT_EQ(r[0].user, "root");
    EXPECT_EQ(r[0].group, "video");
    EXPECT_EQ(r[0].mode, 0660u);
    EXPECT_EQ(r[0].where, "nano.conf:3");
    EXPECT_FALSE(r[1].wholePath);
    EXPECT_EQ(r[1].mode, 0660u);
    EXPECT_EQ(notes.size(), 8u);
    EXPECT_NE(notes[0].find("nano.conf:5"), std::string::npos);
}

TEST(NodePolicy, FirstMatchWinsAndPathsAsMdevDoes) {
    std::vector<std::string> notes;
    std::vector<NodeRule> r = parseNodeRules(
        "dri/card[0-9]+ root:video 0660\n"
        "renderD[0-9]+ root:render 0660\n"
        "event[0-9]+ root:input 0660\n"
        "snd/.* root:audio 0660\n"
        "uinput root:uinput 0660\n"
        ".* root:nobody 0600\n",
        "t.conf", &notes);
    Accounts a = accounts();
    std::string why;
    auto p = planNode(r, "dri/card0", a, &why);
    ASSERT_TRUE(p.has_value());
    EXPECT_EQ(*p, (NodeAction{"dri/card0", 0, 44, 0660}));
    p = planNode(r, "dri/renderD128", a, &why);   // no '/' in the pattern: the last part is matched
    ASSERT_TRUE(p.has_value());
    EXPECT_EQ(p->gid, 105u);
    p = planNode(r, "input/event3", a, &why);
    ASSERT_TRUE(p.has_value());
    EXPECT_EQ(p->gid, 104u);
    p = planNode(r, "snd/pcmC0D0p", a, &why);
    ASSERT_TRUE(p.has_value());
    EXPECT_EQ(p->gid, 29u);
    // A whole-path pattern does not match a node elsewhere, and the whole name must match.
    EXPECT_FALSE(planNode(r, "card0", a, &why).has_value());
    why.clear();
    p = planNode(r, "input/event3x", a, &why);   // falls to ".*", whose group is unknown
    EXPECT_FALSE(p.has_value());
    EXPECT_NE(why.find("t.conf:6: no group nobody"), std::string::npos);
}

TEST(NodePolicy, TheShippedRules) {
    // /etc/mdev.d as the image ships it: Nano's groups (OA-27) and uinput for ports (OA-45).
    std::vector<std::string> notes;
    std::vector<NodeRule> r = parseNodeRules(repoFile("etc/mdev.d/nano.conf"), "nano.conf", &notes);
    std::vector<NodeRule> v = parseNodeRules(repoFile("etc/mdev.d/video.conf"), "video.conf", &notes);
    r.insert(r.end(), v.begin(), v.end());
    EXPECT_TRUE(notes.empty());
    Accounts a = accounts();
    const std::map<std::string, gid_t> want = {
        {"dri/card0", 44},   {"dri/card1", 44},     {"dri/renderD128", 105}, {"input/event0", 104},
        {"input/event12", 104}, {"snd/controlC0", 29}, {"snd/pcmC0D0p", 29},  {"snd/timer", 29},
        {"uinput", 990},     {"video0", 44},        {"media0", 44},
        {"dma_heap/system", 44}};   // hakuX's guest memory (CU-HAKUX-LINUX-7)
    for (const auto& [name, gid] : want) {
        std::string why;
        auto p = planNode(r, name, a, &why);
        ASSERT_TRUE(p.has_value()) << name << " " << why;
        EXPECT_EQ(p->gid, gid) << name;
        EXPECT_EQ(p->uid, 0u) << name;
        // An event node is only read: a write to one is a press for every reader (ROOT-ORDERS-5).
        EXPECT_EQ(p->mode, name.compare(0, 6, "input/") == 0 ? 0640u : 0660u) << name;
    }
    // Never a block device's name, and nothing else in /dev.
    for (const char* name : {"mmcblk0", "mmcblk0p1", "mmcblk1", "sda1", "loop0", "input/mice", "input/js0",
                             "tty0", "fb0", "mem", "kmsg", "rtc0", "watchdog", "i2c-0", "dri/by-path",
                             "dma_heap/reserved"}) {
        std::string why;
        EXPECT_FALSE(planNode(r, name, a, &why).has_value()) << name;
    }
}

TEST(NodePolicy, ApplyOnlyToCharDevices) {
    FakeDev dev;
    gDev = &dev;
    dev.nodes["/dev/dri/card0"] = node(S_IFCHR, 0600);
    dev.nodes["/dev/mmcblk0"] = node(S_IFBLK, 0600);
    dev.nodes["/dev/input/event0"] = node(S_IFLNK, 0777);
    dev.nodes["/dev/snd/timer"] = node(S_IFCHR, 0660, 0, 29);
    std::string err;
    EXPECT_EQ(applyNode("/dev", {"dri/card0", 0, 44, 0660}, &err, kFakeOps), NodeResult::Set);
    EXPECT_EQ(applyNode("/dev", {"mmcblk0", 0, 44, 0660}, &err, kFakeOps), NodeResult::WrongType);
    EXPECT_EQ(applyNode("/dev", {"input/event0", 0, 104, 0660}, &err, kFakeOps), NodeResult::WrongType);
    EXPECT_EQ(applyNode("/dev", {"snd/timer", 0, 29, 0660}, &err, kFakeOps), NodeResult::Unchanged);
    EXPECT_EQ(applyNode("/dev", {"dri/card9", 0, 44, 0660}, &err, kFakeOps), NodeResult::NotThere);
    EXPECT_EQ(dev.calls, (std::vector<std::string>{"chown /dev/dri/card0 0:44", "chmod /dev/dri/card0 0660"}));
    // Applied again: nothing to do.
    EXPECT_EQ(applyNode("/dev", {"dri/card0", 0, 44, 0660}, &err, kFakeOps), NodeResult::Unchanged);
    dev.failChown = EPERM;
    dev.nodes["/dev/dri/card1"] = node(S_IFCHR, 0600);
    EXPECT_EQ(applyNode("/dev", {"dri/card1", 0, 44, 0660}, &err, kFakeOps), NodeResult::Failed);
    EXPECT_NE(err.find("chown /dev/dri/card1"), std::string::npos);
    gDev = nullptr;
}

TEST(NodePolicy, ApplyFileOnlyToRegularFiles) {
    FakeDev dev;
    gDev = &dev;
    dev.nodes["/sys/class/backlight/bl/brightness"] = node(S_IFREG, 0644);
    dev.nodes["/sys/class/backlight/bl"] = node(S_IFLNK, 0777);
    std::string err;
    EXPECT_EQ(applyFile("/sys/class/backlight/bl/brightness", 0, 1000, 0664, &err, kFakeOps), NodeResult::Set);
    EXPECT_EQ(applyFile("/sys/class/backlight/bl", 0, 1000, 0664, &err, kFakeOps), NodeResult::WrongType);
    EXPECT_EQ(dev.calls, (std::vector<std::string>{"chown /sys/class/backlight/bl/brightness 0:1000",
                                                   "chmod /sys/class/backlight/bl/brightness 0664"}));
    gDev = nullptr;
}

TEST(NodePolicy, ApplyDirOnlyToDirectories) {
    FakeDev dev;
    gDev = &dev;
    dev.nodes["/run/thimsy"] = node(S_IFDIR, 0755);
    dev.nodes["/run/thimsy/props"] = node(S_IFDIR, 02770, 0, 1000);
    dev.nodes["/run/x"] = node(S_IFLNK, 0777);
    std::string err;
    EXPECT_EQ(applyDir("/run/thimsy", 0, 1000, 01775, &err, kFakeOps), NodeResult::Set);
    EXPECT_EQ(applyDir("/run/thimsy/props", 0, 1000, 02770, &err, kFakeOps), NodeResult::Unchanged);
    EXPECT_EQ(applyDir("/run/x", 0, 1000, 01775, &err, kFakeOps), NodeResult::WrongType);
    EXPECT_EQ(dev.calls, (std::vector<std::string>{"chown /run/thimsy 0:1000", "chmod /run/thimsy 1775"}));
    gDev = nullptr;
}

TEST(NodePolicy, WalksDevOneLevelDown) {
    char tmpl[] = "/tmp/nodepolicyXXXXXX";
    ASSERT_NE(mkdtemp(tmpl), nullptr);
    const std::string d = tmpl;
    mkdir((d + "/dri").c_str(), 0755);
    mkdir((d + "/dri/by-path").c_str(), 0755);
    mkdir((d + "/input").c_str(), 0755);
    for (const char* f : {"/null", "/dri/card0", "/dri/renderD128", "/input/event0", "/dri/by-path/x"}) {
        std::ofstream(d + f) << "";
    }
    ASSERT_EQ(symlink("dri", (d + "/link").c_str()), 0);
    ASSERT_EQ(symlink("card0", (d + "/dri/card-link").c_str()), 0);
    EXPECT_EQ(listDevNodes(d),
              (std::vector<std::string>{"dri/card0", "dri/renderD128", "input/event0", "null"}));
    EXPECT_TRUE(listDevNodes(d + "/none").empty());
    std::string cmd = "rm -rf '" + d + "'";
    EXPECT_EQ(system(cmd.c_str()), 0);
}

TEST(NodePolicy, LoadsConfFilesInOrder) {
    char tmpl[] = "/tmp/nodepolicyXXXXXX";
    ASSERT_NE(mkdtemp(tmpl), nullptr);
    const std::string d = tmpl;
    std::ofstream(d + "/b.conf") << "card[0-9]+ root:render 0660\n";
    std::ofstream(d + "/a.conf") << "card[0-9]+ root:video 0660\n";
    std::ofstream(d + "/c.txt") << "card[0-9]+ root:input 0660\n";
    std::vector<std::string> notes;
    std::vector<NodeRule> r = loadNodeRules(d, &notes);
    ASSERT_EQ(r.size(), 2u);
    EXPECT_EQ(r[0].group, "video");
    EXPECT_EQ(r[0].where, "a.conf:1");
    EXPECT_TRUE(loadNodeRules(d + "/none", &notes).empty());
    EXPECT_TRUE(notes.empty());
    std::string cmd = "rm -rf '" + d + "'";
    EXPECT_EQ(system(cmd.c_str()), 0);
}

TEST(NodePolicy, SubsystemsCoverTheRules) {
    const std::vector<std::string>& s = nodeSubsystems();
    for (const char* want : {"drm", "input", "sound", "video4linux", "media", "misc"}) {
        EXPECT_NE(std::find(s.begin(), s.end(), want), s.end()) << want;
    }
    EXPECT_EQ(std::find(s.begin(), s.end(), "block"), s.end());
}
