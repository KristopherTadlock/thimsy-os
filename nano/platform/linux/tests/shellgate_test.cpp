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

// The shell gate (ShellGate.h). This program links with linker-wraps.txt's --wrap flags, so its own
// system(), popen(), pclose() and exec*() calls go through the gate, as Nano's do.

#include "ShellGate.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <nanocompat/nanocompat.h>

#include "compat_test_util.h"

extern char** environ;

using namespace nanolinux::shellgate;

namespace {

class ShellGateTest : public ::testing::Test {
 protected:
    void SetUp() override {
        resetForTests();
        Routes r;
        r.setProperty = [this](const std::string& k, const std::string& v) {
            props[k] = v;
            sets.push_back(k + "=" + v);
            return k != "fail.key";
        };
        r.getProperty = [this](const std::string& k, const std::string& def) {
            auto it = props.find(k);
            return it == props.end() ? def : it->second;
        };
        setRoutes(r);
    }
    void TearDown() override { resetForTests(); }

    std::map<std::string, std::string> props;
    std::vector<std::string> sets;
};

std::string readAll(FILE* f) {
    std::string s;
    char buf[256];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
    return s;
}

// Runs fn in a forked child and returns its exit status (or -1).
template <typename F>
int inChild(F fn) {
    fflush(nullptr);
    pid_t pid = fork();
    if (pid == 0) {
        fn();
        _exit(99);
    }
    int st = 0;
    if (waitpid(pid, &st, 0) != pid) return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

const char* const kTzDate = "TZ=Europe/Berlin date -d @1767225600 +%z 2>/dev/null";

// The gate's log lines (tag ThimsyShellGate) while it lives.
struct LogCapture {
    std::vector<std::string> lines;
    LogCapture() {
        nanocompat::setLogSink([this](int, const char* tag, const char* msg) {
            if (tag && std::string(tag) == "ThimsyShellGate") lines.push_back(msg);
        });
    }
    ~LogCapture() { nanocompat::setLogSink(nullptr); }
    size_t count(const std::string& needle) const {
        size_t n = 0;
        for (const std::string& l : lines)
            if (l.find(needle) != std::string::npos) n++;
        return n;
    }
};

// In a child: stderr to /dev/null (as runArgv does), then a refused exec of ARGV.
int refuseExecQuietly(std::vector<const char*> argv) {
    return inChild([&] {
        int fd = open("/dev/null", O_WRONLY);
        if (fd < 0 || dup2(fd, 2) < 0) _exit(2);
        argv.push_back(nullptr);
        execv(argv[0], const_cast<char* const*>(argv.data()));
        _exit(errno == ENOENT ? 42 : 1);
    });
}

}  // namespace

// ------------------------------------------------------------------------------- the allow-list

TEST_F(ShellGateTest, TheAllowListIsShort) {
    std::vector<std::string> want = {"NanoMenuSetupWizard.cpp:318 tzStandardOffset"};
    EXPECT_EQ(allowListSites(), want);
}

TEST_F(ShellGateTest, AnAllowListedShapePasses) {
    Decision d = classifyCommand(kTzDate);
    EXPECT_EQ(d.verdict, Verdict::Pass);
    EXPECT_EQ(d.command, std::string(kTzDate));
    ASSERT_EQ(d.commands.size(), 1u);
    EXPECT_STREQ(d.commands[0].allow, "NanoMenuSetupWizard.cpp:318 tzStandardOffset");
    EXPECT_EQ(classifyCommand("TZ=America/Los_Angeles date -d @1782864000 +%z").verdict, Verdict::Pass);
    EXPECT_EQ(classifyCommand("TZ=Etc/GMT+5 date -d @0 +%z 2>&1").verdict, Verdict::Pass);
}

TEST_F(ShellGateTest, OnlyTheExactShapePasses) {
    for (const char* c : {
             "TZ=Europe/Berlin date -d @1767225600 +%z -u",           // an extra word
             "TZ=Europe/Berlin date -d @1767225600",                  // a missing word
             "date -d @1767225600 +%z",                               // no TZ
             "TZ=../../etc/passwd date -d @1 +%z",                    // not a zone
             "TZ=Europe/Berlin date -d @12x +%z",                     // not an epoch
             "TZ=Europe/Berlin date -d @1 +%z > /tmp/out",            // a redirection that writes
             "TZ=Europe/Berlin date -d @1 +%z >> /tmp/out",
             "TZ=Europe/Berlin date -d @1 +%z >&/tmp/out",
             "TZ=Europe/Berlin date -d @1 +%z 2>&/tmp/out",
             "TZ=Europe/Berlin date -d @1 +%z | cat",                 // a pipe
             "TZ=Europe/Berlin date -d @1 +%z &",                     // a background job
             "(TZ=Europe/Berlin date -d @1 +%z)",                     // a subshell
             "nice TZ=Europe/Berlin date -d @1 +%z",                  // a wrapper
             "timeout 3 TZ=Europe/Berlin date -d @1 +%z",
             "TZ=Europe/Berlin /bin/date -d @1 +%z",                  // another spelling of the program
             "TZ=Europe/Berlin date -d @1 +%z; sync",                 // with a command that is not allowed
             "TZ=Europe/Berlin date -d @1 +%z; setprop a 1",          // mixed with a route
         }) {
        EXPECT_EQ(classifyCommand(c).verdict, Verdict::Refuse) << c;
    }
}

// A pass hands the original string to sh, so no class may accept what sh expands: the lexer keeps
// double-quoted "$(x)" in the word.
TEST_F(ShellGateTest, NoClassAcceptsShellExpansion) {
    for (const char* c : {
             "TZ=\"$(reboot)\" date -d @1 +%z",
             "TZ=\"Europe/$(reboot)\" date -d @1 +%z",
             "TZ=Europe/Berlin date -d \"@1$(reboot)\" +%z",
             "TZ=Europe/Berlin date -d @1`reboot` +%z",
             "TZ=$Z date -d @1 +%z",
             "TZ=Europe/* date -d @1 +%z",
             "TZ=Europe/Berlin date -d @{1,2} +%z",
             "curl \"https://h/$(x)\"",
             "curl 'https://h/x'",
         }) {
        EXPECT_EQ(classifyCommand(c).verdict, Verdict::Refuse) << c;
    }
}

// The bounds of {zone} and {digits}: a wider class would let words of the string reach sh as commands.
// The character is quoted here, so that the class refuses it and not the lexer.
TEST_F(ShellGateTest, TheClassesEndWhereTheyShould) {
    for (char c : std::string("$`();|&<>*?[]~{}\\'\" \t\n\r.:,=#%!@^")) {
        const std::string quote = c == '\'' ? "\"" : "'";
        const std::string q = quote + c + quote;
        const std::vector<std::string> cmds = {"TZ=Europe/" + q + "x date -d @1 +%z", "TZ=" + q + "/x date -d @1 +%z",
                                               "TZ=UTC date -d @1" + q + " +%z"};
        for (const std::string& cmd : cmds) EXPECT_EQ(classifyCommand(cmd).verdict, Verdict::Refuse) << cmd;
    }
    struct {
        std::string zone;
        std::string epoch;
        Verdict want;
    } cases[] = {
        {std::string(48, 'a'), "1", Verdict::Pass}, {std::string(49, 'a'), "1", Verdict::Refuse},
        {"", "1", Verdict::Refuse},                 {"UTC", std::string(19, '9'), Verdict::Pass},
        {"UTC", std::string(20, '9'), Verdict::Refuse},
        {"UTC", "", Verdict::Refuse},               {"UTC", "-1", Verdict::Refuse},
    };
    for (const auto& c : cases) {
        const std::string cmd = "TZ=" + c.zone + " date -d @" + c.epoch + " +%z";
        EXPECT_EQ(classifyCommand(cmd).verdict, c.want) << cmd;
    }
}

// As in sh, a carriage return is part of a word, not a blank.
TEST_F(ShellGateTest, ACarriageReturnIsAWordCharacter) {
    EXPECT_EQ(classifyCommand("TZ=UTC date -d @1 +%z\r").verdict, Verdict::Refuse);
    EXPECT_EQ(classifyCommand("TZ=UTC\rdate -d @1 +%z").verdict, Verdict::Refuse);
    EXPECT_EQ(classifyCommand("TZ=UTC date\r-d @1 +%z").verdict, Verdict::Refuse);
    Decision d = classifyCommand("am\rstart x");
    EXPECT_EQ(d.verdict, Verdict::Refuse);
    ASSERT_EQ(d.commands.size(), 1u);
    EXPECT_EQ(d.commands[0].words.size(), 2u);
    EXPECT_EQ(d.commands[0].words[0], std::string("am\rstart"));
    EXPECT_EQ(classifyCommand("setprop\ra 1").verdict, Verdict::Refuse);
}

// --------------------------------------------------------------------------- refused by default

TEST_F(ShellGateTest, LinuxCommandsAreRefusedByDefault) {
    struct {
        const char* cmd;
        const char* shape;
    } cases[] = {
        {"sync", "sync"},
        {"echo 1 > /sys/class/backlight/x/brightness", "echo"},
        {"mkdir -p /data/x && chmod 755 /data/x", "mkdir"},
        {"curl -sI https://example.org", "curl"},
        {"/usr/bin/true", "/usr/bin/true"},
        {"cat /proc/cpuinfo | grep Hardware", "cat"},
        {"", "(empty)"},
        {"   ", "(empty)"},
        {"X=1", "(assignment only)"},
        {"> /tmp/x", "(no command)"},
    };
    for (const auto& c : cases) {
        Decision d = classifyCommand(c.cmd);
        EXPECT_EQ(d.verdict, Verdict::Refuse) << c.cmd;
        EXPECT_EQ(d.shape, std::string(c.shape)) << c.cmd;
    }
}

TEST_F(ShellGateTest, AndroidToolsAreRefused) {
    struct {
        const char* cmd;
        const char* shape;
    } cases[] = {
        {"am start -n com.x/.Main", "am start"},
        {"settings put system screen_brightness 40 2>/dev/null", "settings put"},
        {"cmd wifi forget-network 3 2>&1", "cmd wifi"},
        {"dumpsys activity services x 2>/dev/null", "dumpsys activity"},
        {"/system/bin/dumpsys audio", "/system/bin/dumpsys audio"},
        {"monkey -p com.x -c android.intent.category.LAUNCHER 1", "monkey"},
        {"mkdir -p /data/x && am broadcast -a y", "mkdir"},
        {"FOO=1 nice -n 5 am start x", "am start"},
        {"timeout 5 pm list packages", "pm list"},
        {"exec input keyevent 26", "input keyevent"},
        {"sh -c 'cmd wifi status'", "sh -c: cmd wifi"},
        {"/system/bin/sh -c \"settings get global x\"", "/system/bin/sh -c: settings get"},
        {"echo $(getprop ro.x) > /tmp/y", "echo"},
        {"D=$(dumpsys activity activities); echo \"$D\" | grep x", "dumpsys activity"},
        {"gammaos-net bt scan", "gammaos-net bt"},
        {"svc wifi enable", "svc wifi"},
        {"getprop", "getprop"},
        {"/vendor/bin/setclock_max.sh &", "/vendor/bin/setclock_max.sh"},
        {"toybox chmod 755 /data/x", "chmod"},
    };
    for (const auto& c : cases) {
        Decision d = classifyCommand(c.cmd);
        EXPECT_EQ(d.verdict, Verdict::Refuse) << c.cmd;
        EXPECT_EQ(d.shape, std::string(c.shape)) << c.cmd;
    }
}

// Parity item 4: the overlay worker's Android start commands, were they to reach the gate on Linux. The
// worker gives them to nanoseam::overlaylaunch::start, whose Linux side ignores them (the launcher's
// switchFromHandshake; overlay_launch_test checks that nothing reaches the gate from it), so these
// refusals are the gate's own guard for that, not a path the switch takes.
TEST_F(ShellGateTest, TheOverlayWorkersAndroidStartsAreRefused) {
    const char* retroarch =
        "am start --display 0 -n com.retroarch.aarch64/com.retroarch.browser.retroactivity.RetroActivityFuture "
        "-e ROM '/storage/1234-ABCD/ROMs/snes/a.sfc' -e LIBRETRO /x/snes9x_libretro_android.so";
    Decision d = classifyCommand(retroarch);
    EXPECT_EQ(d.verdict, Verdict::Refuse);
    EXPECT_EQ(d.shape, std::string("am start"));
    // overlayLaunchPackage's resolve-then-start for an app from Applications.
    const char* app =
        "ACT=$(cmd package resolve-activity --brief -a android.intent.action.MAIN "
        "-c android.intent.category.LAUNCHER 'org.ppsspp.ppsspp' 2>/dev/null | tail -1); "
        "case \"$ACT\" in */*) am start -n \"$ACT\" 2>/dev/null;; esac";
    d = classifyCommand(app);
    EXPECT_EQ(d.verdict, Verdict::Refuse);
    // Run, each is refused as a missing program is, and nothing runs.
    EXPECT_EQ(WEXITSTATUS(system(retroarch)), 127);
    EXPECT_EQ(WEXITSTATUS(system(app)), 127);
    EXPECT_EQ(refusalCount(), 2u);
}

// The Linux programs Nano's shared code used to reach with Android arguments (audit defect 3), and the
// SELinux tools whose "success" was a lie.
TEST_F(ShellGateTest, AndroidShapedLinuxToolsAreRefused) {
    struct {
        const char* cmd;
        const char* shape;
    } cases[] = {
        {"/system/bin/chown -R system:system /data/system/nano_esde_themes/x", "/system/bin/chown"},
        {"chown -R system:system /data/x", "chown"},
        {"/system/bin/pidof org.vita3k.emulator", "/system/bin/pidof"},
        {"pidof com.retroarch.aarch64", "pidof"},
        {"/system/bin/curl -s -L --max-time 15 -A 'gammaos-nano-iptv' 'https://h/x.m3u8' 2>/dev/null",
         "/system/bin/curl"},
        {"/system/bin/rm -rf '/data/x y' && /system/xbin/sync", "/system/bin/rm"},
        {"restorecon -R /data/x", "restorecon"},
        {"restorecon '/data/x' >/dev/null 2>&1", "restorecon"},
        {"chcon u:object_r:system_data_file:s0 /data/x", "chcon"},
        {"gammaos-net download https://h/t.zip /data/local/tmp/t.zip", "gammaos-net download"},
        {"nsenter -t 1 -m -- /system/bin/gammaos-net download u f", "nsenter"},
    };
    for (const auto& c : cases) {
        Decision d = classifyCommand(c.cmd);
        EXPECT_EQ(d.verdict, Verdict::Refuse) << c.cmd;
        EXPECT_EQ(d.shape, std::string(c.shape)) << c.cmd;
    }
}

// Audit defect 2: "timeout -s KILL 10 cmd ..." was read as duration KILL, command "10", and passed.
TEST_F(ShellGateTest, TimeoutOptionsAreSkippedAndTheCommandRefused) {
    struct {
        const char* cmd;
        const char* shape;
    } cases[] = {
        // NanoMenuMonitorMode.cpp:84 and NanoMenuPS3Menu.cpp:2469 (from :2483).
        {"timeout -s KILL 10 cmd display gammaos-monitor-mode list 2>&1", "cmd display"},
        {"timeout -s KILL 3 cmd package resolve-activity --brief -a android.settings.SETTINGS 2>/dev/null",
         "cmd package"},
        {"timeout -sKILL 5 dumpsys window", "dumpsys window"},
        {"timeout -k 2 5 am start x", "am start"},
        {"timeout -k2 -s TERM 5 am start x", "am start"},
        {"timeout --signal=KILL 5 pm list packages", "pm list"},
        {"timeout --signal KILL 5 pm list packages", "pm list"},
        {"timeout --kill-after=1 --preserve-status --foreground 5 settings get global x", "settings get"},
        {"timeout --kill-after 1 -v 5 settings get global x", "settings get"},
        {"timeout -- 5 am force-stop x", "am force-stop"},
        {"timeout 30 gammaos-net wifi configure x", "gammaos-net wifi"},
        {"timeout 5 nice -n 3 am start x", "am start"},
        // An option timeout does not have, or no command: the wrapper itself is what is refused.
        {"timeout -z 5 am start", "timeout"},
        {"timeout 5", "timeout"},
        {"timeout -s KILL", "timeout"},
    };
    for (const auto& c : cases) {
        Decision d = classifyCommand(c.cmd);
        EXPECT_EQ(d.verdict, Verdict::Refuse) << c.cmd;
        EXPECT_EQ(d.shape, std::string(c.shape)) << c.cmd;
    }
}

TEST_F(ShellGateTest, KeywordsAndUnknownWrappersAreRefused) {
    for (const char* c : {
             "if true; then am start x; fi", "! am start x", "{ am start x; }", "do am start x", "then sync",
             "else sync", "su -c 'am start x'", "su 0 am start x", "time am start x", "stdbuf -oL am start x",
             "chrt -f 10 am start x", "taskset 1 am start x", "ionice -c3 am start x", "xargs am start",
             "while true; do sync; done", "time TZ=UTC date -d @1 +%z", "env TZ=UTC date -d @1 +%z",
             "$CMD start", "\"$CMD\" start"}) {
        EXPECT_EQ(classifyCommand(c).verdict, Verdict::Refuse) << c;
    }
    EXPECT_EQ(classifyCommand("su -c 'am start x'").shape, std::string("su"));
    EXPECT_EQ(classifyCommand("! am start x").shape, std::string("!"));
    EXPECT_EQ(classifyCommand("if true; then am start x; fi").shape, std::string("if"));
    EXPECT_EQ(classifyCommand("nohup").shape, std::string("nohup"));
}

TEST_F(ShellGateTest, QuotedWordsAreNotCommands) {
    Decision d = classifyCommand("echo 'am start' \"cmd wifi\" > /dev/null; printf '%s\\n' settings");
    EXPECT_EQ(d.verdict, Verdict::Refuse);
    EXPECT_EQ(d.shape, std::string("echo"));
    ASSERT_EQ(d.commands.size(), 2u);
    EXPECT_EQ(d.commands[0].words[1], std::string("am start"));
}

TEST_F(ShellGateTest, ShapesNameTheSubcommandOnly) {
    EXPECT_EQ(shapeOf({"am", "force-stop", "com.x"}), std::string("am force-stop"));
    EXPECT_EQ(shapeOf({"pidof", "org.vita3k.emulator"}), std::string("pidof"));
    EXPECT_EQ(shapeOf({"chown", "-R", "system:system"}), std::string("chown"));
    EXPECT_EQ(shapeOf({"cmd", "bluetooth_manager", "enable"}), std::string("cmd bluetooth_manager"));
    EXPECT_EQ(shapeOf({}), std::string("(no command)"));
    // Another program's next word is an argument.
    EXPECT_EQ(shapeOf({"echo", "hunter2"}), std::string("echo"));
    EXPECT_EQ(shapeOf({"/system/bin/am", "start"}), std::string("/system/bin/am start"));
}

// ------------------------------------------------------------------------------------- routes

TEST_F(ShellGateTest, RoutesAreRecognised) {
    Decision d = classifyCommand("setprop persist.sys.timezone Europe/Berlin");
    EXPECT_EQ(d.verdict, Verdict::Route);
    EXPECT_EQ(d.shape, std::string("setprop persist.sys.timezone"));
    d = classifyCommand("setprop a 1; setprop b 2");
    EXPECT_EQ(d.verdict, Verdict::Route);
    EXPECT_EQ(d.commands.size(), 2u);
    EXPECT_EQ(classifyCommand("setprop a 1 2>/dev/null").verdict, Verdict::Route);
    EXPECT_EQ(classifyCommand("svc power reboot").verdict, Verdict::Route);
    EXPECT_EQ(classifyCommand("/system/bin/svc power shutdown").verdict, Verdict::Route);
    EXPECT_EQ(classifyCommand("reboot -p").verdict, Verdict::Route);
    EXPECT_EQ(classifyCommand("getprop ro.x").verdict, Verdict::Route);
    // Mixed with other commands, piped, in a subshell, wrapped or redirected to a file: refused.
    EXPECT_EQ(classifyCommand("setprop a 1; sync").verdict, Verdict::Refuse);
    EXPECT_EQ(classifyCommand("setprop a 1 | cat").verdict, Verdict::Refuse);
    EXPECT_EQ(classifyCommand("(setprop a 1)").verdict, Verdict::Refuse);
    EXPECT_EQ(classifyCommand("setprop a 1 &").verdict, Verdict::Refuse);
    EXPECT_EQ(classifyCommand("nice setprop a 1").verdict, Verdict::Refuse);
    EXPECT_EQ(classifyCommand("X=1 setprop a 1").verdict, Verdict::Refuse);
    EXPECT_EQ(classifyCommand("setprop a 1 > /tmp/x").verdict, Verdict::Refuse);
    EXPECT_EQ(classifyCommand("svc power").verdict, Verdict::Refuse);
    // By name or in Android's two folders, nowhere else.
    EXPECT_EQ(classifyCommand("/system/xbin/reboot").verdict, Verdict::Route);
    for (const char* c : {"/system/bin/x/reboot", "/system/xbin/x/reboot", "/vendor/bin/reboot", "./reboot"})
        EXPECT_EQ(classifyCommand(c).verdict, Verdict::Refuse) << c;
}

// A pad button's Run Shell Command is text a player typed: what sh or the Android tool would not carry
// out as it stands is refused, above all when it would turn the device off.
TEST_F(ShellGateTest, RoutesTakeOnlyTheToolsOwnArguments) {
    for (const char* c : {
             "reboot --help", "reboot -x", "reboot foo bar", "reboot foo -p", "reboot -p -p", "reboot \"\"",
             "svc power reboot recovery now", "svc power shutdown -x", "setprop sys.a", "setprop sys.a b c",
             "setprop -h x", "getprop sys.a b c", "getprop -T sys.a"}) {
        EXPECT_EQ(classifyCommand(c).verdict, Verdict::Refuse) << c;
        EXPECT_EQ(WEXITSTATUS(system(c)), 127) << c;
    }
    EXPECT_TRUE(sets.empty());
    // Taken: an empty value and one that starts with '-' are values.
    for (const char* c : {"setprop sys.a ''", "setprop sys.a -1", "getprop sys.a b", "reboot -p", "reboot recovery",
                          "reboot -p userrequested", "svc power reboot recovery"})
        EXPECT_EQ(classifyCommand(c).verdict, Verdict::Route) << c;
    system("reboot -p userrequested");
    EXPECT_EQ(props["sys.powerctl"], std::string("shutdown,userrequested"));
}

// sh runs nothing of a string it cannot read.
TEST_F(ShellGateTest, HalfACommandRunsNothing) {
    for (const char* c : {
             "&& reboot", "|| reboot", "; reboot", "reboot &&", "reboot ||\n", "setprop sys.a 1; ; reboot",
             "setprop sys.a 1 && && reboot", "setprop sys.a 1\n; reboot", "reboot ;;", "setprop sys.a \"1; reboot",
             "setprop sys.a '1; reboot", "reboot \"x"}) {
        EXPECT_EQ(classifyCommand(c).verdict, Verdict::Refuse) << c;
        EXPECT_EQ(WEXITSTATUS(system(c)), 127) << c;
    }
    EXPECT_TRUE(sets.empty());
    EXPECT_EQ(classifyCommand("&& reboot").shape, std::string("reboot (not a whole command)"));
    // Whole: a list may end in ; or a newline, start with one and go on after one.
    for (const char* c : {"reboot;", "reboot\n", "\n\nreboot", "setprop sys.a 1;\nreboot",
                          "setprop sys.a 1 &&\n\nreboot", "setprop sys.a 'it is; \"fine'"})
        EXPECT_EQ(classifyCommand(c).verdict, Verdict::Route) << c;
    // What follows a # is a comment.
    EXPECT_EQ(WEXITSTATUS(system("# reboot")), 127);
    EXPECT_EQ(WEXITSTATUS(system("setprop sys.a 1 # && reboot")), 0);
    EXPECT_EQ(sets, std::vector<std::string>{"sys.a=1"});
}

// The gate expands nothing, so a value sh would have replaced is refused, not stored as it stands.
TEST_F(ShellGateTest, ARouteWithAnExpansionIsRefused) {
    for (const char* c : {"setprop sys.a $HOME", "setprop sys.a \"$HOME\"", "setprop sys.a \"$(getprop sys.b)\"",
                          "setprop sys.a \"`date`\"", "setprop sys.a x${B}", "setprop $K 1", "reboot $R"}) {
        EXPECT_EQ(WEXITSTATUS(system(c)), 127) << c;
    }
    EXPECT_TRUE(sets.empty());
    EXPECT_EQ(WEXITSTATUS(system("setprop sys.a '$HOME'")), 0);
    EXPECT_EQ(props["sys.a"], std::string("$HOME"));
    EXPECT_EQ(WEXITSTATUS(system("setprop sys.a \\$HOME")), 0);
    EXPECT_EQ(WEXITSTATUS(system("setprop sys.a \"\\$HOME\"")), 0);
    EXPECT_EQ(sets.size(), 3u);
    EXPECT_EQ(props["sys.a"], std::string("$HOME"));
}

// ------------------------------------------------------------------------------ system and popen

TEST_F(ShellGateTest, SystemRunsTheAllowListedShape) {
    // Any zone and epoch: the host's date and zoneinfo answer.
    int st = system("TZ=UTC date -d @0 +%z >/dev/null");
    ASSERT_TRUE(WIFEXITED(st));
    EXPECT_EQ(WEXITSTATUS(st), 0);
    FILE* f = popen("TZ=UTC date -d @0 +%z", "r");
    ASSERT_TRUE(f != nullptr);
    EXPECT_EQ(readAll(f), std::string("+0000\n"));
    EXPECT_EQ(pclose(f), 0);
    EXPECT_NE(system(nullptr), 0);
    EXPECT_EQ(refusalCount(), 0u);
}

TEST_F(ShellGateTest, SystemRefusesAndCountsEachLogsOncePerShape) {
    int st = system("am force-stop com.x 2>/dev/null");
    ASSERT_TRUE(WIFEXITED(st));
    EXPECT_EQ(WEXITSTATUS(st), 127);
    EXPECT_EQ(WEXITSTATUS(system("am force-stop com.y")), 127);
    EXPECT_EQ(WEXITSTATUS(system("am start -n com.x/.Main")), 127);
    EXPECT_EQ(WEXITSTATUS(system("cmd alarm set-time 1 2>/dev/null")), 127);
    EXPECT_EQ(WEXITSTATUS(system("exit 3")), 127);   // a plain shell command too
    std::vector<std::string> want = {"am force-stop", "am start", "cmd alarm", "exit"};
    EXPECT_EQ(refusedShapes(), want);
    EXPECT_EQ(refusalCount(), 5u);
}

TEST_F(ShellGateTest, SystemRoutesSetprop) {
    int st = system("setprop persist.sys.locale de-DE; setprop sys.x 'a b'");
    ASSERT_TRUE(WIFEXITED(st));
    EXPECT_EQ(WEXITSTATUS(st), 0);
    EXPECT_EQ(props["persist.sys.locale"], std::string("de-DE"));
    EXPECT_EQ(props["sys.x"], std::string("a b"));
    st = system("setprop fail.key 1");
    EXPECT_EQ(WEXITSTATUS(st), 1);
    // A list's status is its last command's.
    EXPECT_EQ(WEXITSTATUS(system("setprop fail.key 2; setprop sys.x c")), 0);
    EXPECT_EQ(WEXITSTATUS(system("setprop sys.x d; setprop fail.key 3")), 1);
    std::vector<std::string> want = {"setprop persist.sys.locale", "setprop sys.x", "setprop fail.key"};
    EXPECT_EQ(routedShapes(), want);
    std::vector<std::string> wantSets = {"persist.sys.locale=de-DE", "sys.x=a b", "fail.key=1", "fail.key=2",
                                         "sys.x=c",                  "sys.x=d",   "fail.key=3"};
    EXPECT_EQ(sets, wantSets);
    EXPECT_EQ(refusalCount(), 0u);
}

TEST_F(ShellGateTest, PowerCommandsGoThroughPowerctl) {
    EXPECT_EQ(WEXITSTATUS(system("reboot")), 0);
    EXPECT_EQ(props["sys.powerctl"], std::string("reboot"));
    system("reboot -p");
    EXPECT_EQ(props["sys.powerctl"], std::string("shutdown"));
    system("svc power reboot recovery");
    EXPECT_EQ(props["sys.powerctl"], std::string("reboot,recovery"));
    system("reboot bootloader");
    EXPECT_EQ(props["sys.powerctl"], std::string("reboot,bootloader"));
    system("svc power shutdown");
    EXPECT_EQ(props["sys.powerctl"], std::string("shutdown"));
    // The usual Android spelling, by absolute path: still svc, not reboot.
    props["sys.powerctl"] = "";
    EXPECT_EQ(WEXITSTATUS(system("/system/bin/svc power shutdown")), 0);
    EXPECT_EQ(props["sys.powerctl"], std::string("shutdown"));
    system("/system/bin/svc power reboot");
    EXPECT_EQ(props["sys.powerctl"], std::string("reboot"));
    system("/system/bin/reboot -p");
    EXPECT_EQ(props["sys.powerctl"], std::string("shutdown"));
    // restorecon is no longer a successful no-op.
    EXPECT_EQ(WEXITSTATUS(system("restorecon -R /data/x")), 127);
}

TEST_F(ShellGateTest, PopenRoutesGetprop) {
    props["ro.product.model"] = "RG ARC-D";
    FILE* f = popen("getprop ro.product.model", "r");
    ASSERT_TRUE(f != nullptr);
    EXPECT_EQ(readAll(f), std::string("RG ARC-D\n"));
    EXPECT_EQ(pclose(f), 0);

    f = popen("getprop missing.key fallback", "r");
    ASSERT_TRUE(f != nullptr);
    EXPECT_EQ(readAll(f), std::string("fallback\n"));
    pclose(f);
}

TEST_F(ShellGateTest, PopenRefusedGivesNoOutputAnd127) {
    FILE* f = popen("/system/bin/dumpsys media.audio_flinger", "r");
    ASSERT_TRUE(f != nullptr);
    EXPECT_EQ(readAll(f), std::string());
    int st = pclose(f);
    ASSERT_TRUE(WIFEXITED(st));
    EXPECT_EQ(WEXITSTATUS(st), 127);

    f = popen("echo hello", "r");
    ASSERT_TRUE(f != nullptr);
    EXPECT_EQ(readAll(f), std::string());
    EXPECT_EQ(WEXITSTATUS(pclose(f)), 127);

    f = popen("am broadcast -a x", "w");
    ASSERT_TRUE(f != nullptr);
    EXPECT_GT(fputs("ignored\n", f), -1);
    EXPECT_EQ(WEXITSTATUS(pclose(f)), 127);
    EXPECT_EQ(refusalCount(), 3u);
}

// Other suites use the recorder to show that nothing ran: it takes what would be refused, passed and routed.
TEST_F(ShellGateTest, RecorderRunsNothing) {
    std::vector<Request> seen;
    setRecorder([&](const Request& q) {
        seen.push_back(q);
        Result r;
        r.exitStatus = 5;
        if (q.kind == Request::Exec) r.exitStatus = q.command == "/bin/sh -c exit 4" ? 6 : 7;
        r.output = "scripted";
        return r;
    });
    EXPECT_EQ(WEXITSTATUS(system("touch /nonexistent/should-not-run")), 5);
    FILE* f = popen("settings get global x", "r");
    ASSERT_TRUE(f != nullptr);
    EXPECT_EQ(readAll(f), std::string("scripted"));
    EXPECT_EQ(WEXITSTATUS(pclose(f)), 5);
    EXPECT_EQ(WEXITSTATUS(system("setprop sys.a 1")), 5);
    EXPECT_EQ(WEXITSTATUS(system("TZ=UTC date -d @0 +%z >/dev/null")), 5);
    ASSERT_EQ(seen.size(), 4u);
    EXPECT_EQ(seen[0].command, std::string("touch /nonexistent/should-not-run"));
    EXPECT_EQ(seen[0].kind, Request::System);
    EXPECT_EQ(seen[1].command, std::string("settings get global x"));
    EXPECT_EQ(seen[1].kind, Request::Popen);
    EXPECT_EQ(seen[1].decision.verdict, Verdict::Refuse);
    EXPECT_EQ(seen[2].decision.verdict, Verdict::Route);
    EXPECT_EQ(seen[3].decision.verdict, Verdict::Pass);
    EXPECT_TRUE(sets.empty());
    EXPECT_TRUE(refusedShapes().empty());
    EXPECT_TRUE(routedShapes().empty());
    // An exec: the child ends with the recorder's status.
    EXPECT_EQ(inChild([] {
                  char* argv[] = {(char*)"/bin/sh", (char*)"-c", (char*)"exit 4", nullptr};
                  execv(argv[0], argv);
                  _exit(1);
              }),
              6);
}

// ------------------------------------------------------------------------------------------ exec

TEST_F(ShellGateTest, ExecIsRefusedByDefault) {
    ExecPlan p;
    char* curlArgv[] = {(char*)"curl", (char*)"-s", nullptr};
    classifyExec("curl", curlArgv, &p);
    EXPECT_EQ(p.action, ExecAction::Refuse);
    EXPECT_STREQ(p.shape, "curl");
    classifyExec("/usr/bin/unzip", curlArgv, &p);
    EXPECT_EQ(p.action, ExecAction::Refuse);
    EXPECT_STREQ(p.shape, "/usr/bin/unzip");

    struct {
        std::vector<const char*> argv;
        const char* shape;
    } cases[] = {
        {{"/system/bin/rm", "-rf", "/x"}, "/system/bin/rm"},
        {{"/system/bin/mkdir", "-p", "/data/system/nano_esde_themes"}, "/system/bin/mkdir"},
        {{"/system/bin/am", "force-stop", "x"}, "/system/bin/am force-stop"},
        {{"/system/bin/restorecon", "-R", "/x"}, "/system/bin/restorecon"},
        {{"/system/bin/gammaos-net", "download", "https://h/t.zip", "/data/local/tmp/t.zip"},
         "/system/bin/gammaos-net download"},
        {{"/system/bin/nsenter", "-t", "1", "-m", "--", "/system/bin/gammaos-net", "download", "u", "f"},
         "/system/bin/nsenter"},
        {{"/system/bin/chown", "-R", "system:system", "/data/system/nano_esde_themes/x"}, "/system/bin/chown"},
        {{"/system/bin/pidof", "org.vita3k.emulator"}, "/system/bin/pidof"},
        {{"sh", "-c", "exit 4"}, "sh"},
    };
    for (auto& c : cases) {
        c.argv.push_back(nullptr);
        classifyExec(c.argv[0], const_cast<char* const*>(c.argv.data()), &p);
        EXPECT_EQ(p.action, ExecAction::Refuse) << c.argv[0];
        EXPECT_STREQ(p.shape, c.shape);
    }
    classifyExec(nullptr, curlArgv, &p);
    EXPECT_EQ(p.action, ExecAction::Refuse);
    // The allow-listed shell shape is not an exec entry.
    char* dateArgv[] = {(char*)"TZ=UTC", (char*)"date", (char*)"-d", (char*)"@1", (char*)"+%z", nullptr};
    classifyExec(dateArgv[0], dateArgv, &p);
    EXPECT_EQ(p.action, ExecAction::Refuse);
}

TEST_F(ShellGateTest, ExecRefusalsInChildrenAreCountedInTheParent) {
    // Refused: exec fails with ENOENT and the child carries on (Nano's sites then _exit(127)).
    int rc = inChild([] {
        char* argv[] = {(char*)"/system/bin/am", (char*)"start", nullptr};
        execv(argv[0], argv);
        _exit(errno == ENOENT ? 42 : 1);
    });
    EXPECT_EQ(rc, 42);
    rc = inChild([] {
        char* argv[] = {(char*)"/system/bin/am", (char*)"start", (char*)"-W", nullptr};
        execv(argv[0], argv);
        _exit(errno == ENOENT ? 42 : 1);
    });
    EXPECT_EQ(rc, 42);
    // restorecon no longer "succeeds".
    rc = inChild([] {
        char* argv[] = {(char*)"/system/bin/restorecon", (char*)"-R", (char*)"/x", nullptr};
        char* envp[] = {nullptr};
        execve(argv[0], argv, envp);
        _exit(errno == ENOENT ? 43 : 1);
    });
    EXPECT_EQ(rc, 43);
    // A Linux program is refused too.
    rc = inChild([] {
        char* argv[] = {(char*)"sh", (char*)"-c", (char*)"exit 4", nullptr};
        execvp(argv[0], argv);
        _exit(errno == ENOENT ? 44 : 1);
    });
    EXPECT_EQ(rc, 44);
    EXPECT_EQ(refusalCount(), 4u);
    std::vector<std::string> want = {"/system/bin/am start", "/system/bin/restorecon", "sh"};
    EXPECT_EQ(refusedShapes(), want);
}

// A child's stderr is often not Nano's log (runArgv sends it to /dev/null), so the parent logs what
// its children refused, once per shape, on its next gate call.
TEST_F(ShellGateTest, ExecRefusalsInChildrenAreLoggedByTheParentOncePerShape) {
    LogCapture log;
    const std::vector<const char*> forceStop = {"/system/bin/am", "force-stop", "org.es_de.frontend"};
    EXPECT_EQ(refuseExecQuietly(forceStop), 42);
    EXPECT_EQ(refuseExecQuietly(forceStop), 42);
    EXPECT_EQ(refuseExecQuietly({"/system/bin/pidof", "org.vita3k.emulator"}), 42);
    // A shell command refused in a child, with its stderr gone too.
    EXPECT_EQ(inChild([] {
                  int fd = open("/dev/null", O_WRONLY);
                  if (fd < 0 || dup2(fd, 2) < 0) _exit(2);
                  _exit(WEXITSTATUS(system("logcat -d 2>/dev/null")));
              }),
              127);
    // The parent's next gate call logs them; its own refusal is logged at once.
    EXPECT_EQ(WEXITSTATUS(system("sync")), 127);
    EXPECT_EQ(log.count("/system/bin/am force-stop (an exec"), 1u);
    EXPECT_EQ(log.count("/system/bin/pidof (an exec"), 1u);
    EXPECT_EQ(log.count("logcat (an exec"), 1u);
    EXPECT_EQ(log.count("): sync"), 1u);
    // Again: counted, not logged again.
    EXPECT_EQ(refuseExecQuietly(forceStop), 42);
    EXPECT_EQ(WEXITSTATUS(system("sync")), 127);
    std::vector<std::string> want = {"/system/bin/am force-stop", "/system/bin/pidof", "logcat", "sync"};
    EXPECT_EQ(refusedShapes(), want);
    EXPECT_EQ(refusalCount(), 7u);
    EXPECT_EQ(log.lines.size(), 4u);
}

// A command may hold a password, as its second word too.
TEST_F(ShellGateTest, TheLogHasTheShapeOnly) {
    LogCapture log;
    EXPECT_EQ(refuseExecQuietly({"/usr/bin/sshpass", "s3cret"}), 42);
    system("echo s3cret | sudo -S mount /x");
    system("sh -c 'passwd2 s3cret'");
    system("curl -s -H 'Authorization: Bearer s3cret' 'https://user:s3cret@h/x'");
    pclose(popen("gammaos-net wifi configure Home wpa2 s3cret", "r"));
    system("setprop sys.a s3cret");
    EXPECT_EQ(log.count("/usr/bin/sshpass (an exec"), 1u);
    EXPECT_EQ(log.count("): echo"), 1u);
    EXPECT_EQ(log.count("): sh -c: passwd2"), 1u);
    EXPECT_EQ(log.count("): curl"), 1u);
    EXPECT_EQ(log.count("): gammaos-net wifi"), 1u);
    EXPECT_EQ(log.count("): setprop sys.a"), 1u);
    EXPECT_EQ(log.count("s3cret"), 0u);
}

TEST_F(ShellGateTest, AFullShapeTableIsLoggedOnceNotOnEveryRefusal) {
    LogCapture log;
    for (int round = 0; round < 2; round++)
        for (int i = 0; i < 140; i++) system(("tool" + std::to_string(i)).c_str());
    EXPECT_EQ(refusedShapes().size(), 128u);
    EXPECT_EQ(refusalCount(), 280u);
    EXPECT_EQ(log.count("table is full"), 1u);
    EXPECT_EQ(log.count("): tool0"), 1u);
    EXPECT_EQ(log.count("): tool127"), 1u);
    EXPECT_EQ(log.count("tool128"), 0u);
    EXPECT_EQ(log.lines.size(), 129u);
}

// runArgv SIGKILLs a child that overruns its timeout: if it held the registry's lock, the lock is
// broken once the child is gone, and refusals are recorded and logged again.
TEST_F(ShellGateTest, ALockLeftByADeadProcessIsBroken) {
    fflush(nullptr);
    pid_t dead = fork();
    if (dead == 0) _exit(0);
    ASSERT_EQ(waitpid(dead, nullptr, 0), dead);
    setRegistryLockHolderForTests(dead);
    LogCapture log;
    EXPECT_EQ(WEXITSTATUS(system("am start x")), 127);
    std::vector<std::string> want = {"am start"};
    EXPECT_EQ(refusedShapes(), want);
    EXPECT_EQ(log.count("): am start"), 1u);
}

// The dead holder's pid may be another program's by then (process 1 stands for it: it never ends). The
// first refusal waits a moment and takes the lock over; before, every one waited and recorded nothing.
TEST_F(ShellGateTest, ALockWhosePidIsAnotherProgramsIsTakenOver) {
    setRegistryLockHolderForTests(1);
    LogCapture log;
    EXPECT_EQ(WEXITSTATUS(system("am start x")), 127);
    EXPECT_EQ(WEXITSTATUS(system("cmd wifi status")), 127);
    std::vector<std::string> want = {"am start", "cmd wifi"};
    EXPECT_EQ(refusedShapes(), want);
    EXPECT_EQ(log.count("): am start"), 1u);
    EXPECT_EQ(log.count("): cmd wifi"), 1u);
}

TEST_F(ShellGateTest, ThePlatformsOwnExecRuns) {
    int rc = inChild([] {
        char* argv[] = {(char*)"/bin/sh", (char*)"-c", (char*)"exit 4", nullptr};
        platformExecve(argv[0], argv, environ);
        _exit(1);
    });
    EXPECT_EQ(rc, 4);
    EXPECT_EQ(refusalCount(), 0u);
}

// ------------------------------------------------------------------- the audited command shapes
// The commands Nano's Linux-compiled shared code sends to a shell or exec (read from the tree on
// 2026-12-23), as the code builds them, by file. A change to what the gate passes, routes or refuses
// fails here: review it against OA-4. A new Android command in shared code fails before that, in
// tools/nano-tree/tests/test_linux_ratchets.py (android_tool_literals, spawners).

namespace {

const char* const kSharedShellCommands[] = {
    // NanoMenu.cpp, NanoMenuXmb.cpp, NanoMenuState.cpp
    "cmd color_display set-saturation 80 2>/dev/null",
    "am broadcast -a org.thimsy.androidgames.SYNC -n org.thimsy.androidgames/.SyncReceiver >/dev/null 2>&1",
    "pm enable com.android.documentsui/com.android.documentsui.LauncherActivity >/dev/null 2>&1 &",
    // NanoMenuRender.cpp
    "screencap -p /data/local/tmp/nano_overlay_bg.png 2>/dev/null",
    "settings get system font_scale 2>/dev/null",
    // NanoMenuOverlay.cpp
    "dumpsys activity processes 'com.x' 2>/dev/null",
    "dumpsys activity activities 2>/dev/null | grep -m1 ResumedActivity | sed -nE 's#.* ([^ }]+).*#\\1#p'",
    "dumpsys activity services 'com.x' 2>/dev/null",
    "pm list packages -3 2>/dev/null",
    "pm path com.retroarch.aarch64 2>/dev/null",
    "am start --display 2 -a android.settings.SETTINGS 2>/dev/null",
    "ACT=$(cmd package resolve-activity --brief -a android.intent.action.MAIN "
    "-c android.intent.category.LAUNCHER 'com.x' 2>/dev/null | tail -1); "
    "case \"$ACT\" in */*) am start --display 2 -n \"$ACT\" 2>/dev/null;; esac",
    "ACT='com.x/com.x.Main'; case \"$ACT\" in */*) am start --display 2 -n \"$ACT\" 2>/dev/null;; esac",
    "D=$(dumpsys activity activities 2>/dev/null); "
    "echo \"$D\" | grep -F ':com.x ' | grep -q 'visible=true' && exit 0; "
    "echo \"$D\" | grep -E 'ResumedActivity|topResumedActivity|Resumed:' | grep -qF ' com.x/' && exit 0; exit 1",
    "settings put system accelerometer_rotation 1 2>/dev/null",
    "settings get system accelerometer_rotation 2>/dev/null",
    // NanoMoveApp.h, NanoScreenChoice.h (sent by NanoMenuOverlay.cpp)
    "timeout -s KILL 10 cmd window gammaos-move-task 0 2 com.x swap com.y over-home 2>&1",
    "input -d 2 keyevent 4 2>/dev/null",
    // NanoMenuPS3Folder.cpp
    "restorecon '/storage/x' >/dev/null 2>&1",
    // NanoMenuPS3Menu.cpp
    "timeout -s KILL 3 cmd package resolve-activity --brief -a android.settings.SETTINGS 2>/dev/null",
    "timeout -s KILL 3 dumpsys notification --noredact 2>/dev/null",
    "am start -a android.settings.SETTINGS 2>/dev/null",
    "am start -n org.lineageos.lineageparts/.input.GamepadSettings "
    "--es :settings:fragment_args_key gamepad_remap_buttons 2>/dev/null",
    "cmd notification snooze --for 31536000000 \"0|com.x|1|null|10001\" >/dev/null 2>&1",
    "cmd display enable-display 2 2>/dev/null",
    "cmd uimode night yes 2>/dev/null",
    "am start-foreground-service -n com.gammaos.screenmapper/.ScreenMapOverlayService --ei mode 1 2>/dev/null",
    "am stopservice -n com.gammaos.screenmapper/.ScreenMapOverlayService 2>/dev/null",
    "cmd wifi set-wifi-enabled disabled 2>/dev/null",
    "cmd bluetooth_manager disable 2>/dev/null",
    "cmd notification set_dnd on 2>/dev/null",
    "cmd location set-location-enabled true 2>/dev/null",
    // NanoMenuMtp.cpp
    "timeout -s KILL 30 gammaos-net usb mtp 2>/dev/null",
};

const char* const kSharedRoutes[] = {
    "setprop persist.sys.locale de-DE",   // NanoMenuStrings.cpp
};

// The theme installer's commands (esdeRunProc's) left this list when it moved onto the Http and
// FileOps seams (ESDE-THEMES): Nano's shared code no longer sends them.
const std::vector<std::vector<const char*>> kSharedExecs = {
    // runArgv (NanoSdMove.cpp) and the BIOS RunFn callbacks.
    {"/system/bin/am", "force-stop", "org.es_de.frontend"},
    {"/system/bin/restorecon", "/storage/x"},
    {"/system/bin/logcat", "-d", "-T", "1.000"},
    {"/system/bin/am", "start", "-W", "-n", "org.vita3k.emulator/.MainActivity"},
    {"/system/bin/am", "start-foreground-service", "-n", "org.vita3k.emulator/.InstallForegroundService"},
    {"/system/bin/pidof", "org.vita3k.emulator"},
};

}  // namespace

TEST_F(ShellGateTest, TheAuditedSharedCommandsAreDecidedAsReviewed) {
    std::set<std::string> refused;
    for (const char* c : kSharedShellCommands) {
        Decision d = classifyCommand(c);
        EXPECT_EQ(d.verdict, Verdict::Refuse) << c;
        refused.insert(d.shape);
    }
    std::set<std::string> wantShell = {
        "am broadcast",      "am start",
        "am start-foreground-service",
        "am stopservice",    "case",
        "cmd bluetooth_manager",
        "cmd color_display", "cmd display",
        "cmd location",      "cmd notification",
        "cmd package",       "cmd uimode",
        "cmd wifi",          "cmd window",
        "dumpsys activity",  "dumpsys notification",
        "gammaos-net usb",   "input",
        "pm enable",         "pm list",
        "pm path",           "restorecon",
        "screencap",         "settings get",
        "settings put",
    };
    EXPECT_EQ(refused, wantShell);

    std::set<std::string> routed;
    for (const char* c : kSharedRoutes) {
        Decision d = classifyCommand(c);
        EXPECT_EQ(d.verdict, Verdict::Route) << c;
        for (const Command& cmd : d.commands) routed.insert(cmd.shape);
    }
    std::set<std::string> wantRoutes = {"setprop persist.sys.locale"};
    EXPECT_EQ(routed, wantRoutes);

    // The one pass: the allow-list.
    EXPECT_EQ(classifyCommand(kTzDate).verdict, Verdict::Pass);

    std::set<std::string> refusedExec;
    for (auto argv : kSharedExecs) {
        argv.push_back(nullptr);
        ExecPlan p;
        classifyExec(argv[0], const_cast<char* const*>(argv.data()), &p);
        EXPECT_EQ(p.action, ExecAction::Refuse) << argv[0];
        refusedExec.insert(p.shape);
    }
    std::set<std::string> wantExec = {
        "/system/bin/am force-stop",
        "/system/bin/am start",
        "/system/bin/am start-foreground-service",
        "/system/bin/logcat",
        "/system/bin/pidof",
        "/system/bin/restorecon",
    };
    EXPECT_EQ(refusedExec, wantExec);
}

// PR 160 N1: && and || between routes are sh's: the second command runs only on the status it asks for.
TEST_F(ShellGateTest, AndAndOrFollowTheStatus) {
    props["sys.a"] = "1";
    EXPECT_EQ(WEXITSTATUS(system("getprop sys.a || reboot")), 0);
    EXPECT_EQ(props.count("sys.powerctl"), 0u);
    EXPECT_EQ(WEXITSTATUS(system("setprop fail.key 1 && reboot")), 1);
    EXPECT_EQ(props.count("sys.powerctl"), 0u);
    // The skipped command leaves the status: || after it still sees the failure.
    EXPECT_EQ(WEXITSTATUS(system("setprop fail.key 1 && reboot || setprop sys.b 2")), 0);
    EXPECT_EQ(props.count("sys.powerctl"), 0u);
    EXPECT_EQ(props["sys.b"], std::string("2"));
    // A newline after the operator continues the line.
    EXPECT_EQ(WEXITSTATUS(system("setprop fail.key 1 &&\nreboot")), 1);
    EXPECT_EQ(props.count("sys.powerctl"), 0u);
    system("setprop fail.key 1; reboot");
    EXPECT_EQ(props["sys.powerctl"], std::string("reboot"));
}
