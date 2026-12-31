// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-padd: merges the device's input nodes (device.json's pad section) into one virtual pad,
// "Thimsy Gamepad" (IMPLEMENTATION.md F.2; decisions D23, I12, I13), player 1's, and reads every external
// pad for the player Nano's Merge Controllers and External Controllers rows give it: player 1's device too,
// or another player's, "Thimsy Player N", whatever pad is behind it (core/Router.h; DECISIONS.md OA-85;
// docs/linux/controls.md 4). One epoll loop, one thread (plus the config store's watcher
// thread, which only wakes the loop, and the shader worker, which writes the global shader's switch
// for function + Select: a persist write waits for the disk, so it never runs on the loop).
//
// The hotkey router (PADD-ROUTER; overlay.md 5.2): the profile actions' keys go out on Thimsy Keys,
// which always stands, and exit, force_stop and retroarch_cmd go to the stage on stage.sock. Intercept
// is a lease held by the tap's connections (overlay.md section 8, guard 3): padd starts with it off
// and writes its mirror key "0", whatever the store said; while it is on every keyboard is grabbed and
// its keys go to the tap.
//
//   thimsy-padd [--device FILE] [--wait-ms N] [--no-hide] [--verbose]
//   thimsy-padd --check [--device FILE]     read device.json's pad section and exit
//
// S01padd starts it in the background at boot; it runs until SIGTERM, SIGINT or SIGHUP.

#include <dirent.h>
#include <errno.h>
#include <grp.h>
#include <linux/input.h>
#include <signal.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/mman.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "NanoLowMem.h"   // the low-memory rule (CU-BROWSER)
#include "NanoPadLights.h"
#include "core/Chords.h"
#include "core/HeldKeys.h"
#include "core/HotkeyRouter.h"
#include "core/Mappings.h"
#include "core/Merger.h"
#include "core/NodeAccess.h"
#include "core/PadClass.h"
#include "core/PadSlots.h"
#include "core/PadSpec.h"
#include "core/Players.h"
#include "core/Router.h"
#include "core/Rumble.h"
#include "core/ScanPlan.h"
#include "core/TouchTap.h"
#include "io/Control.h"
#include "io/EvdevSource.h"
#include "io/UinputSink.h"
#include "thimsy/atomic_file.h"
#include "thimsy/input_devices.h"
#include "thimsy/watch.h"

namespace padd {
namespace {

struct Options {
    std::string device;
    std::string sysDir = "/sys";
    std::string devInputDir = "/dev/input";
    std::string uinput = "/dev/uinput";
    std::string privateDir = EvdevSource::kPrivateDir;
    std::string tapPath = kDefaultTapPath;
    std::string stageSock = kDefaultStageSock;
    std::string inputDir = kInputDir;
    std::string slotsFile = thimsy::padd::kSlotsFile;
    std::string playersFile = thimsy::padd::kPlayersFile;
    int waitMs = 2000;
    bool hide = true;
    bool verbose = false;
    bool check = false;
};

void say(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void say(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    fprintf(stderr, "thimsy-padd: %s\n", buf);
}

int64_t nowNs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000000 + ts.tv_nsec;
}

void armTimer(int fd, int64_t atNs) {
    struct itimerspec its;
    memset(&its, 0, sizeof its);
    if (atNs > 0) {
        its.it_value.tv_sec = atNs / 1000000000;
        its.it_value.tv_nsec = atNs % 1000000000;
    }
    timerfd_settime(fd, TFD_TIMER_ABSTIME, &its, nullptr);
}

// The event node ("event13") of an input device ("input12") under <sysDir>/class/input; "" if none.
std::string eventNodeOf(const std::string& sysDir, const std::string& inputName) {
    if (inputName.empty()) return "";
    std::string dir = sysDir + "/class/input/" + inputName;
    DIR* d = opendir(dir.c_str());
    if (!d) return "";
    std::string found;
    while (struct dirent* e = readdir(d)) {
        std::string name = e->d_name;
        if (name.size() > 5 && name.compare(0, 5, "event") == 0) {
            found = name;
            break;
        }
    }
    closedir(d);
    return found;
}

// epoll tags: the kind in the high half, an index in the low half.
enum Kind : uint32_t {
    kSignal = 1,
    kWatch,
    kControl,
    kTapListen,
    kPad,
    kWaitTimer,
    kRumbleTimer,
    kSource,
    kChordTimer,
    kExternal,    // index: Daemon::pads_
    kPlayer,      // index: the player, 2 to 16
    kRescanTimer,
    kPadTimer,
    kSettleTimer,
    kTapClient,  // index: the client's fd
    kKeyboard,   // index: Daemon::keyboards_
    kTouch,      // index: Daemon::touches_
};
uint64_t tag(Kind k, uint32_t i = 0) { return (static_cast<uint64_t>(k) << 32) | i; }

// A hidden pad's /dev/input node, as it was before padd unlinked it, so it can be put back.
struct HiddenNode {
    std::string event;
    unsigned major = 0, minor = 0;
    mode_t mode = 0600;  // devtmpfs's own, for a node an earlier padd had already hidden
    uid_t uid = 0;
    gid_t gid = 0;
};

// Puts a hidden pad's node back in devInputDir, as it was, so games see the pad again: when it
// cannot be read, and when padd stops. Only while sysfs still shows the same device under that name
// (a pad unplugged and another plugged in may have taken the number since).
bool restoreNode(const std::string& sysDir, const std::string& devInputDir, const HiddenNode& h) {
    if (h.major == 0) return false;
    std::string text;
    unsigned maj = 0, min = 0;
    if (!thimsy::readFile(sysDir + "/class/input/" + h.event + "/dev", &text) ||
        sscanf(text.c_str(), "%u:%u", &maj, &min) != 2 || maj != h.major || min != h.minor) {
        return false;
    }
    const std::string path = devInputDir + "/" + h.event;
    // As it was, or with the node policy's rights where padd was quicker than the policy
    // (core/NodeAccess.h), so games can open it.
    const struct group* gr = getgrnam(kInputNodeGroup);
    const NodeAccess a = givenBack({h.mode, h.uid, h.gid}, gr ? gr->gr_gid : static_cast<gid_t>(-1));
    if (mknod(path.c_str(), S_IFCHR | (a.mode & 07777), makedev(h.major, h.minor)) != 0) {
        return errno == EEXIST;  // already back (the kernel, or someone else): left as it is
    }
    if (chown(path.c_str(), a.uid, a.gid) != 0) say("%s: chown: %s", path.c_str(), strerror(errno));
    // chmod past the umask.
    if (chmod(path.c_str(), a.mode & 07777) != 0) say("%s: chmod: %s", path.c_str(), strerror(errno));
    return true;
}

// A pad's LEDs are written again this long after padd lit them (controls.md 4.12): a driver registers
// its LEDs after the input device padd sees appear (hid-playstation, hid-nintendo), and sets its own
// number at probe time, which could otherwise land after padd's. *(guess: 1 s is enough; check C-12)*
constexpr int64_t kLedAgainNs = 1000 * 1000000LL;

// How long after its first scan padd waits for the pads that were plugged in at power-on, on the first start
// of a boot: S01padd runs while the USB ports are still being probed, and pads numbered as they turned up
// would change players from one boot to the next. No game runs yet, and the handheld's own controls do not
// wait. A padd started again in the same boot has the slots file and does not wait at all.
// *(guess: 3 s is enough for a hub of pads; docs/linux/controls.md C-15)*
constexpr int64_t kBootSettleNs = 3000 * 1000000LL;

// How long after its end a Vibrate's effect is erased from the pad.
constexpr int64_t kBuzzSlackNs = 100 * 1000000LL;

// One external pad: its node, grabbed and hidden. Its index in Daemon::pads_ is its id for the Router.
struct PadSlot {
    std::string event;
    HiddenNode node;      // its /dev/input node as it was, for restoreNode
    NodeClassInput cls;   // what it was taken by, asked again when Devices to Capture changes
    bool hidden = false;  // padd unlinked it (or an earlier padd had)
    int player = 0;       // the player it feeds, 0 while it waits for a number
    std::string sysPath;  // its node's real sysfs path, from which its LEDs are found
    std::string ring;     // an Xbox 360 pad's own ring LED ("xpad0"), once it is certain which; "" none
    int lit = 0;          // the player its LEDs show (Router's lights), 0 before
    int64_t ledAgainAt = 0;  // when its LEDs are written once more (kLedAgainNs), 0 none
    bool ledFailed = false;  // a failed LED write was reported (once per pad)
    int64_t buzzEndAt = 0;   // when Vibrate's effect is erased, 0 none
    std::unique_ptr<EvdevSource> src;
};

// The hardware half of padd: epoll, evdev, uinput, sysfs, the timers and the store. What it does with
// each pad, key and setting is the Router's (core/Router.h), which the replay drives too.
class Daemon : public UinputSink::FfHandler, public RouterHost {
 public:
    Daemon(const Options& o, PadSpec spec)
        : opt_(o), spec_(std::move(spec)), open_(spec_.sources.size()), router_(spec_, this) {
        // CU-BROWSER: the tab outputs are silent on a low-memory device. Read once, here;
        // THIMSY_MEMINFO overrides the file for tests, as the capabilities read it.
        const char* meminfo = getenv("THIMSY_MEMINFO");
        std::string text;
        if (FILE* f = fopen(meminfo && *meminfo ? meminfo : "/proc/meminfo", "rb")) {
            char buf[4096];
            size_t n;
            while ((n = fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
            fclose(f);
        }
        router_.setBrowserLowMemory(android::lowmem::lowMemory(android::lowmem::memTotalKb(text)));
    }
    ~Daemon() override { stopShaderWorker(); }
    int run();

    // FfHandler: a game's force feedback on the pad.
    int upload(const RumbleEffect& e) override {
        std::vector<VibCommand> c;
        int rc = rumble_.upload(e, nowNs(), &c);
        vibrate(c);
        return rc;
    }
    int erase(int id) override {
        std::vector<VibCommand> c;
        int rc = rumble_.erase(id, nowNs(), &c);
        vibrate(c);
        return rc;
    }
    void play(int id, int count) override {
        std::vector<VibCommand> c;
        rumble_.play(id, count, nowNs(), &c);
        vibrate(c);
    }
    void gain(uint16_t g) override {
        std::vector<VibCommand> c;
        rumble_.setGain(g, nowNs(), &c);
        vibrate(c);
    }

    // RouterHost: the router's output.
    void padEvents(const std::vector<OutEvent>& evs) override { emit(evs); }
    void playerEvents(int player, const std::vector<OutEvent>& evs) override {
        PlayerDevice* p = players_[player].get();
        if (p && !p->sink->write(evs, Dev::Pad)) say("player %d: write: %s", player, strerror(errno));
    }
    bool createPlayer(int player, const Layout& layout, std::string* eventNode) override;
    void destroyPlayer(int player) override;
    void padMoved(int id, int player) override;
    bool padConnected(int id) override {
        PadSlot* p = slot(id);
        return p && p->src->connected();
    }
    bool padState(int id, std::set<uint16_t>* keys, std::map<uint16_t, int32_t>* abs) override {
        PadSlot* p = slot(id);
        return p && p->src->currentState(keys, abs);
    }
    bool buzz(int id) override;
    std::string savedSlots() override {
        std::string text;
        return android::padslots::readTrustedFile(opt_.slotsFile, 64 * 1024, &text) ? text : std::string();
    }
    bool saveSlots(const std::string& text) override;
    std::string bootId() override {
        std::string text;
        if (!thimsy::readFile("/proc/sys/kernel/random/boot_id", &text)) return "";
        return text.substr(0, text.find_first_of(" \t\r\n"));
    }
    std::string playersTable() override {
        std::string text;
        if (!thimsy::readFile(opt_.playersFile, &text)) {
            say("%s: can't read it: every app takes the most players", opt_.playersFile.c_str());
        }
        return text;
    }
    void lights(int id, int player) override;
    std::string get(const std::string& key) override { return control_ ? control_->get(key) : std::string(); }
    void set(const std::string& key, const std::string& value) override {
        if (control_) control_->set(key, value);
    }
    void summonTap(int player, int which, int32_t seq) override {
        if (tap_) tap_->sendSummon(player, which, seq);
    }
    void chord(const ChordAction& a, int player) override;
    void interceptChanged(bool on) override {
        say("intercept %s (%zu leases)", on ? "on" : "off", router_.leases());
        // Rumble is left as it plays (controls.md P-38, Q3; DECISIONS.md CU-W40-D17-1): nano-144's
        // gammapad stops nothing when the Quick Menu opens, and Linux follows it.
        // Keyboards are the menu's while it is shown (overlay.md 5.4), the game's again after.
        if (on) grabKeyboards();
        else releaseKeyboards();
    }
    void deadline(int64_t atNs) override {
        if (chordTimer_ >= 0) armTimer(chordTimer_, atNs);
    }
    // Mouse Mode (core/MouseMode.h): the pointer exists only while it is on, as gammapad makes its
    // virtual mouse on demand.
    void mouseDevice(bool on) override {
        mouseWanted_ = on;
        mouseRetryAt_ = 0;
        if (!on) {
            mouse_.reset();
            publishDevices();
            say("%s gone", kMouseName);
            return;
        }
        makeMouse();
    }
    bool stage(const std::string& verb) override {
        std::string answer, err;
        if (!sendStageVerb(opt_.stageSock, verb, &answer, &err)) {
            say("stage %s: %s", verb.c_str(), err.c_str());
            return false;
        }
        say("stage %s%s%s", verb.c_str(), answer.empty() ? "" : ": ", answer.c_str());
        return true;
    }
    void route(const std::string& what) override { say("router: %s", what.c_str()); }
    // Once per launch, on the loop: a few small files (core/HotkeyRouter.h).
    bool hotkeyProfiles(bool safeMode, HotkeyProfiles* out) override {
        std::vector<std::string> warnings;
        *out = loadHotkeyProfiles(hotkeyProfileDirs(safeMode), &warnings);
        for (const std::string& w : warnings) say("hotkey profile %s", w.c_str());
        say("%zu hotkey profiles%s", out->size(), safeMode ? " (safe mode: the image's only)" : "");
        return true;
    }
    // Function + Select (C-9a): the flip is queued for the shader worker, as Nano and
    // PhoneWindowManager keep it off their input threads. A flip reads the switch again, and a second
    // press before the first was written takes it back, so quick presses never queue up.
    void toggleShader() override;

 private:
    bool add(int fd, uint64_t t) {
        struct epoll_event ev;
        memset(&ev, 0, sizeof ev);
        ev.events = EPOLLIN;
        ev.data.u64 = t;
        return epoll_ctl(ep_, EPOLL_CTL_ADD, fd, &ev) == 0;
    }
    // Another player's uinput device, and what games play on it (FF_RUMBLE, as on Thimsy Gamepad), sent to
    // every pad of that player's that has a motor.
    struct PlayerDevice : public UinputSink::FfHandler {
        PlayerDevice(Daemon* d, int n) : daemon(d), player(n) {}
        int upload(const RumbleEffect& e) override {
            std::vector<VibCommand> c;
            const int rc = rumble.upload(e, nowNs(), &c);
            daemon->vibratePlayer(player, c);
            return rc;
        }
        int erase(int id) override {
            std::vector<VibCommand> c;
            const int rc = rumble.erase(id, nowNs(), &c);
            daemon->vibratePlayer(player, c);
            return rc;
        }
        void play(int id, int count) override {
            std::vector<VibCommand> c;
            rumble.play(id, count, nowNs(), &c);
            daemon->vibratePlayer(player, c);
        }
        void gain(uint16_t g) override {
            std::vector<VibCommand> c;
            rumble.setGain(g, nowNs(), &c);
            daemon->vibratePlayer(player, c);
        }
        Daemon* daemon;
        int player;
        std::unique_ptr<UinputSink> sink;
        Rumble rumble;
    };
    PadSlot* slot(int id) {
        return id >= 0 && static_cast<size_t>(id) < pads_.size() ? pads_[id].get() : nullptr;
    }
    // Writes the list of the devices padd has made (thimsy/input_devices.h), when it changed. Each
    // is listed right after it is made: until then the session leaves its node root's own.
    void publishDevices();
    void scan();
    bool takeSource(const NodeEntry& n, const EvdevSource::Paths& paths, std::vector<bool>* taken);
    void openPad(const NodeEntry& n, const EvdevSource::Paths& paths);
    // A node padd has open and hid may turn up after that (EvdevSource::hide): hidden now, or games count a
    // controller that never sends anything.
    void hideAgain(const std::string& event);
    // restore: the pad is still there (a read error, not its removal): its node is put back and it
    // is taken again after ScanPlan::kRetryNs.
    void closePad(size_t i, const char* why, bool restore = false);
    // Writes a pad's LEDs for the player it is (nano/NanoPadLights.h through its sysfs path), and the
    // timer that writes them once more.
    void showLights(PadSlot& m);
    // The rings of the other pads that are still there (nano/NanoPadLights.h's pickRing): the pads of one
    // Xbox 360 wireless receiver have theirs in one directory. A pad that is gone but not closed yet has
    // none: the driver gives its name to the next pad.
    std::vector<std::string> ringsTaken(const PadSlot& m) const;
    // The LEDs' second write and Vibrate's end.
    void armPadTimer();
    void padTimer();
    // Where Thimsy Gamepad's rumble goes now (core/Router.h's rumbleTarget), and that device's node.
    EvdevSource* rumbleNode(const Router::RumbleTarget& t);
    // A device padd is about to close, or that is another player's now, is no longer the one the last rumble
    // went to.
    void forgetRumble(const EvdevSource* s);
    void armRescan() { armTimer(rescanTimer_, scans_.nextNs()); }
    void syncPad(size_t i);
    // The other nodes of the pads that are not player 1's (io/EvdevSource.h's companionOf) grabbed, and let go
    // again when a pad is: their keys and touches would act as player 1's keyboard and mouse.
    void syncCompanions();
    void present(bool timedOut);
    void syncFrom(int i);
    // gone: the device went; otherwise its node failed a read and is opened again after
    // ScanPlan::kRetryNs.
    void closeSource(int i, const char* why, bool gone);
    void emit(const std::vector<OutEvent>& evs);
    void makeMouse();
    void vibrate(const std::vector<VibCommand>& cmds);
    void vibratePlayer(int player, const std::vector<VibCommand>& cmds);
    void rearmRumble();
    void applyControl();
    void shaderWorker();
    // Ends the shader worker once the flips queued before it are written.
    void stopShaderWorker();
    void writeMappings(const Layout& layout);
    // The tap's clients: new connections, their requests, their close (the lease goes with it).
    void acceptTap();
    void tapClient(int fd, uint32_t events);
    void reapTap();
    // Wakes the loop for a client's requests and its close and, while it is behind (it missed packets),
    // once its connection has room again.
    void watchTap(int fd, bool behind);
    // Keyboards grabbed while intercept is on (EvdevSource's isKeyboardNode): every one not taken
    // yet, its held keys let go for the game first; and all let go again.
    void grabKeyboards();
    void releaseKeyboards();
    void keyboardEvents(size_t i);
    // The menu's keys of a keyboard padd is about to close, let go on the tap (core/HeldKeys.h).
    void letGoOnTap(HeldKeys* held);
    // Touchscreens watched for the two-finger tap (core/TouchTap.h) while its switch is on: opened,
    // never grabbed or hidden (the game reads every touch); closed when the switch goes off.
    void syncTouchscreens();
    void touchEvents(size_t i);

    Options opt_;
    PadSpec spec_;
    std::vector<std::unique_ptr<EvdevSource>> open_;
    std::map<std::string, int> openEvents_;  // eventN -> source
    std::set<std::string> rejected_;         // nodes already reported as not ours
    std::string devicesText_;        // the list as last written
    bool devicesWritten_ = false;
    std::unique_ptr<UinputSink> pad_, keys_;
    std::unique_ptr<UinputSink> mouse_;  // Thimsy Virtual Mouse, while Mouse Mode is on
    bool mouseWanted_ = false;           // Mouse Mode is on, whether or not the device could be made
    int64_t mouseRetryAt_ = 0;           // when it is tried again after a failure, 0 none failed
    Rumble rumble_;
    std::unique_ptr<Control> control_;
    std::unique_ptr<TapServer> tap_;
    std::unique_ptr<NodeWatch> watch_;
    int ep_ = -1, sig_ = -1, waitTimer_ = -1, rumbleTimer_ = -1, chordTimer_ = -1, rescanTimer_ = -1;
    int padTimer_ = -1, settleTimer_ = -1;
    bool booting_ = false;  // the boot's pads are still being gathered (kBootSettleNs)
    EvdevSource* rumbleLast_ = nullptr;  // the node the last rumble command went to
    bool rumbleOn_ = false;              // and whether it left the motor running
    ScanPlan scans_;                     // when to look for nodes again
    bool failed_ = false;                // padd cannot go on: run() cleans up and returns 1

    // External pads (controls.md 4).
    // Index = the epoll tag's and the Router's id. An empty slot is reused, so Nano never sees it:
    // sys.thimsy.padd.pads carries the Router's handle (Router::handleOf).
    std::vector<std::unique_ptr<PadSlot>> pads_;
    std::map<std::string, size_t> padEvents_;           // eventN -> pads_ index
    std::unique_ptr<PlayerDevice> players_[kMaxPublishedPlayers + 1];  // 2 to 16
    std::map<std::string, std::unique_ptr<EvdevSource>> companions_;   // eventN, grabbed and never read
    bool companionsDue_ = false;                        // a pad or a node changed: syncCompanions, after the call
    std::string devicesToCapture_;

    // Keyboards grabbed while intercept is on; an empty slot is reused (the epoll tag's index).
    struct Keyboard {
        std::string event;
        std::unique_ptr<EvdevSource> src;
        HeldKeys held;
    };
    std::vector<Keyboard> keyboards_;

    // The touchscreens watched (syncTouchscreens); an empty slot is reused (the epoll tag's index).
    struct Touch {
        std::string event;
        std::unique_ptr<EvdevSource> src;
        std::unique_ptr<TouchTap> tap;
    };
    std::vector<Touch> touches_;

    // The shader worker (toggleShader): started at the first flip, ended at exit.
    std::thread shaderThread_;
    std::mutex shaderMu_;
    std::condition_variable shaderCv_;
    bool shaderPending_ = false;
    bool shaderStop_ = false;

    // The pads, the hotkey layer and the store writes (controls.md 4 to 6). Declared last: it calls
    // back into the members above.
    Router router_;
};

void Daemon::chord(const ChordAction& a, int player) {
    switch (a.kind) {
        case ChordAction::Kind::Summon:
            // With the time overlay.log counts in, so a raise can be measured from the button on.
            say("summon %d (player %d) at %lld ms", a.summon, player, static_cast<long long>(nowNs() / 1000000));
            break;
        case ChordAction::Kind::Hotkey:
            // The router runs the profile's action (its "router:" lines say what it did).
            say("hotkey %s (player %d)", a.hotkey.c_str(), player);
            break;
        case ChordAction::Kind::Quit:
            say("quit (player %d)", player);
            break;
        case ChordAction::Kind::Emergency:
            say("emergency hold (player %d): every intercept lease dropped, overlay-reset", player);
            break;
        case ChordAction::Kind::Shader:
            say("function + Select (player %d): the global shader on or off", player);
            break;
        case ChordAction::Kind::Back:
            if (opt_.verbose) say("Back let go: sent to the game");
            break;
        case ChordAction::Kind::Tap:
            if (opt_.verbose) say("a combo button let go on its own: a short press of %d for the game", a.key);
            break;
        case ChordAction::Kind::Function:
            break;  // every press of the button: its store key is the record
        case ChordAction::Kind::FunctionHold:
            break;  // a clean hold's start or end: its store key is the record
        case ChordAction::Kind::Menu:
            say("hotkey tap (player %d): no Nano menu over this game, the profile's menu action", player);
            break;
        case ChordAction::Kind::DpadAxis:
            break;  // the router's "d-pad direction" line says it
        case ChordAction::Kind::GoHome:
            say("Back (3 s) or a lone function button (2 s) held: Nano's menu in front%s", a.quitSent ? " (the long press already quit the game)" : "");
            break;
    }
}

void Daemon::toggleShader() {
    if (!control_) return;
    std::lock_guard<std::mutex> lock(shaderMu_);
    if (shaderStop_) return;
    shaderPending_ = !shaderPending_;
    if (!shaderThread_.joinable()) {
        try {
            shaderThread_ = std::thread(&Daemon::shaderWorker, this);
        } catch (const std::system_error& e) {
            shaderPending_ = false;
            say("the global shader's switch: no thread: %s", e.what());
            return;
        }
    }
    shaderCv_.notify_one();
}

void Daemon::shaderWorker() {
    std::unique_lock<std::mutex> lock(shaderMu_);
    for (;;) {
        shaderCv_.wait(lock, [this] { return shaderStop_ || shaderPending_; });
        if (!shaderPending_) return;  // stopping, nothing left to write
        shaderPending_ = false;
        lock.unlock();
        // The store is safe from any thread (thimsy/config.h); the type is never written.
        const std::string now = control_->get(thimsy::padd::kShaderEnableKey);
        const std::string next = shaderToggled(now);
        if (!control_->set(thimsy::padd::kShaderEnableKey, next)) say("the global shader's switch was not written");
        else say("global shader %s", next == "1" ? "on" : "off");
        lock.lock();
    }
}

void Daemon::stopShaderWorker() {
    {
        std::lock_guard<std::mutex> lock(shaderMu_);
        shaderStop_ = true;
    }
    shaderCv_.notify_one();
    if (shaderThread_.joinable()) shaderThread_.join();
}

bool Daemon::takeSource(const NodeEntry& n, const EvdevSource::Paths& paths, std::vector<bool>* taken) {
    std::string err;
    std::unique_ptr<EvdevSource> s = EvdevSource::open(n, paths, &err);
    if (!s) {
        if (rejected_.insert(n.event + err).second) say("%s: %s", n.event.c_str(), err.c_str());
        return false;
    }
    std::string why;
    int i = pickSource(spec_, s->info(), s->caps(), *taken, &why);
    if (i < 0) {
        if (rejected_.insert(n.event + why).second) {
            say("%s (%s): not used: %s", n.event.c_str(), n.name.c_str(), why.c_str());
        }
        return false;
    }
    const Source& src = spec_.sources[i];
    if (src.grab && src.role != Role::Rumble && !s->grab()) {
        say("%s: EVIOCGRAB failed: %s", n.event.c_str(), strerror(errno));
    }
    if (!add(s->fd(), tag(kSource, static_cast<uint32_t>(i)))) {
        say("%s: epoll: %s", n.event.c_str(), strerror(errno));
        return false;
    }
    if (src.hide && opt_.hide && !s->hide()) {
        say("%s: can't hide: %s", s->path().c_str(), strerror(errno));
    }
    if (opt_.verbose) say("%s -> %s", n.event.c_str(), src.id.c_str());
    (*taken)[i] = true;
    openEvents_[n.event] = i;
    open_[i] = std::move(s);
    if (router_.merger()) {
        router_.attachSource(i, open_[i]->caps());
        syncFrom(i);
    }
    return true;
}

void Daemon::scan() {
    scans_.scanning();
    std::vector<bool> taken(spec_.sources.size());
    for (size_t i = 0; i < open_.size(); ++i) taken[i] = open_[i] != nullptr;
    EvdevSource::Paths paths;
    paths.devInputDir = opt_.devInputDir;
    paths.privateDir = opt_.privateDir;
    const std::vector<std::string> capture = parseDeviceList(devicesToCapture_);
    std::vector<NodeEntry> found;
    for (const NodeEntry& n : listNodes(opt_.sysDir)) {
        if (openEvents_.count(n.event) || padEvents_.count(n.event)) {
            hideAgain(n.event);
            continue;
        }
        // device.json's sources first, by a cheap match on the sysfs name.
        bool candidate = false;
        for (size_t i = 0; i < spec_.sources.size(); ++i) {
            if (!taken[i] && spec_.sources[i].match.name == n.name) candidate = true;
        }
        candidate = candidate && mayBeSource(n.cls, router_.merger() != nullptr);
        if (candidate && !scans_.waits(n.event) && takeSource(n, paths, &taken)) continue;
        // Any other gamepad is an external pad (controls.md 4.1), decided from sysfs, so nothing
        // else (keyboards, the power key, padd's own devices, a port's uinput pad) is opened.
        Classified c = classifyNode(n.cls, capture);
        if (c.cls != NodeClass::External) {
            if (opt_.verbose && rejected_.insert(n.event + c.why).second) {
                say("%s (%s): not a pad padd takes: %s", n.event.c_str(), n.name.c_str(), c.why.c_str());
            }
            continue;
        }
        // Its node failed a moment ago: the rescan timer retries it.
        if (scans_.waits(n.event)) continue;
        found.push_back(n);
    }
    // The pads found together are placed together, in an order of their own (bootsBefore).
    std::stable_sort(found.begin(), found.end(), bootsBefore);
    if (!found.empty()) router_.gather();
    for (const NodeEntry& n : found) openPad(n, paths);
    if (!booting_) router_.settled(nowNs());
    companionsDue_ = true;
    // A keyboard plugged in while the menu is shown is the menu's too.
    if (router_.intercept()) grabKeyboards();
    // A touchscreen plugged in while the two-finger tap is on is watched too.
    syncTouchscreens();
    if (!router_.merger()) {
        bool all = true;
        for (size_t i = 0; i < spec_.sources.size(); ++i) {
            if (spec_.sources[i].required && !open_[i]) all = false;
        }
        if (all) present(false);
    }
}

void Daemon::hideAgain(const std::string& event) {
    if (!opt_.hide) return;
    // Only while the device padd has open is still there: the number may be a new device's by now.
    const auto source = openEvents_.find(event);
    if (source != openEvents_.end()) {
        EvdevSource* s = open_[source->second].get();
        if (s && spec_.sources[source->second].hide && s->connected()) s->hide();
        return;
    }
    const auto pad = padEvents_.find(event);
    if (pad == padEvents_.end()) return;
    PadSlot& p = *pads_[pad->second];
    if (p.src->connected() && p.src->hide()) p.hidden = true;
}

void Daemon::openPad(const NodeEntry& n, const EvdevSource::Paths& paths) {
    std::string err;
    std::unique_ptr<EvdevSource> s = EvdevSource::open(n, paths, &err);
    if (!s) {
        if (rejected_.insert(n.event + err).second) say("%s: %s", n.event.c_str(), err.c_str());
        return;
    }
    // Without the grab a game would read the pad twice: leave it to games as it is.
    if (!s->grab()) {
        if (rejected_.insert(n.event + "grab").second) {
            say("%s (%s): EVIOCGRAB failed: %s; left to games", n.event.c_str(), n.name.c_str(), strerror(errno));
        }
        return;
    }
    std::unique_ptr<PadSlot> m(new PadSlot);
    m->event = n.event;
    m->node.event = n.event;
    m->node.major = n.major;
    m->node.minor = n.minor;
    m->sysPath = n.sysPath;
    m->cls = n.cls;
    m->src = std::move(s);

    size_t i = 0;
    while (i < pads_.size() && pads_[i]) ++i;
    if (i == pads_.size()) pads_.emplace_back();
    if (!add(m->src->fd(), tag(kExternal, static_cast<uint32_t>(i)))) {
        say("%s: epoll: %s", n.event.c_str(), strerror(errno));
        return;  // not hidden yet: closing the node ends the grab and leaves the pad to games
    }
    pads_[i] = std::move(m);
    padEvents_[n.event] = i;
    PadSlot& p = *pads_[i];
    // Hidden before its player's device stands, so no game that looks for pads then finds it twice.
    if (opt_.hide) {
        struct stat st;
        if (stat(p.src->path().c_str(), &st) == 0 && S_ISCHR(st.st_mode)) {
            p.node.mode = st.st_mode & 07777;
            p.node.uid = st.st_uid;
            p.node.gid = st.st_gid;
        }
        p.hidden = p.src->hide();
        if (!p.hidden) say("%s: can't hide: %s", p.src->path().c_str(), strerror(errno));
    }
    // Its ring as it comes, not when it is lit: it may wait for its number while the receiver's next pad
    // comes, and then nobody could tell the two rings apart.
    p.ring = android::padlights::findLeds(p.sysPath, nullptr, "", ringsTaken(p)).ring;
    NodeInfo info = p.src->info();
    info.usbInterface = usbInterfaceOf(opt_.sysDir, n.event);
    router_.padArrived(static_cast<int>(i), info, p.src->caps(), nowNs());
}

bool Daemon::createPlayer(int player, const Layout& layout, std::string* eventNode) {
    std::string err;
    std::unique_ptr<PlayerDevice> p(new PlayerDevice(this, player));
    p->sink = UinputSink::create(opt_.uinput, padSetup(layout, p->rumble.maxEffects(), player), &err);
    if (!p->sink) {
        say("can't create %s: %s", playerDeviceName(player).c_str(), err.c_str());
        return false;
    }
    if (!add(p->sink->fd(), tag(kPlayer, static_cast<uint32_t>(player)))) {
        say("%s: epoll: %s", playerDeviceName(player).c_str(), strerror(errno));
        return false;
    }
    *eventNode = eventNodeOf(opt_.sysDir, p->sink->sysName());
    players_[player] = std::move(p);
    publishDevices();
    say("%s made (%s)", playerDeviceName(player).c_str(), eventNode->empty() ? "?" : eventNode->c_str());
    return true;
}

void Daemon::destroyPlayer(int player) {
    if (!players_[player]) return;
    say("%s goes", playerDeviceName(player).c_str());
    epoll_ctl(ep_, EPOLL_CTL_DEL, players_[player]->sink->fd(), nullptr);
    players_[player].reset();  // UI_DEV_DESTROY: games see the device go
    publishDevices();
    rearmRumble();
}

void Daemon::padMoved(int id, int player) {
    PadSlot* m = slot(id);
    if (!m) return;
    const NodeInfo& info = m->src->info();
    if (player == 0) {
        say("%s (%s, %04x:%04x): no player's number is free: it waits", m->event.c_str(), info.name.c_str(),
            static_cast<unsigned>(info.vendor & 0xffff), static_cast<unsigned>(info.product & 0xffff));
    } else {
        say("%s (%s, %04x:%04x): player %d", m->event.c_str(), info.name.c_str(),
            static_cast<unsigned>(info.vendor & 0xffff), static_cast<unsigned>(info.product & 0xffff), player);
    }
    m->player = player;
    // What a game had it play was the old player's: an endless one would run on.
    m->src->endRumble();
    forgetRumble(m->src.get());
    companionsDue_ = true;
}

bool Daemon::buzz(int id) {
    PadSlot* m = slot(id);
    if (!m || !m->src->buzz()) return false;
    m->buzzEndAt = nowNs() + android::padslots::kVibrateLengthMs * 1000000LL + kBuzzSlackNs;
    armPadTimer();
    return true;
}

bool Daemon::saveSlots(const std::string& text) {
    thimsy::AtomicWriteOptions o;
    o.durable = false;  // tmpfs
    std::string err;
    if (thimsy::writeFileAtomic(opt_.slotsFile, text, o, &err)) return true;
    say("%s: can't write it: %s", opt_.slotsFile.c_str(), err.c_str());
    return false;
}

void Daemon::lights(int id, int player) {
    PadSlot* m = slot(id);
    if (!m) return;
    m->lit = player;
    showLights(*m);
    m->ledAgainAt = nowNs() + kLedAgainNs;
    armPadTimer();
}

std::vector<std::string> Daemon::ringsTaken(const PadSlot& m) const {
    std::vector<std::string> out;
    for (const auto& p : pads_) {
        if (p && p.get() != &m && !p->ring.empty() && p->src->connected()) out.push_back(p->ring);
    }
    return out;
}

void Daemon::showLights(PadSlot& m) {
    // A pad that is gone has no ring: the one left on its receiver is another pad's.
    if (m.sysPath.empty() || m.lit <= 0 || !m.src->connected()) return;
    int failed = 0;
    std::string where;
    const std::vector<android::padlights::LedWrite> w =
            android::padlights::showPlayer(m.sysPath, m.lit, &failed, &where, &m.ring, ringsTaken(m));
    if (w.empty()) {
        if (opt_.verbose) say("%s: no player LEDs that are surely its own", m.event.c_str());
        return;
    }
    if (failed > 0) {
        if (!m.ledFailed) {
            say("%s: player LEDs: %d of %zu writes failed (first: %s)", m.event.c_str(), failed, w.size(),
                where.c_str());
        }
        m.ledFailed = true;
        return;
    }
    if (opt_.verbose) say("%s: its LEDs show player %d", m.event.c_str(), m.lit);
}

void Daemon::armPadTimer() {
    int64_t next = -1;
    for (const auto& m : pads_) {
        if (!m) continue;
        for (int64_t at : {m->ledAgainAt, m->buzzEndAt}) {
            if (at > 0 && (next < 0 || at < next)) next = at;
        }
    }
    armTimer(padTimer_, next);
}

void Daemon::padTimer() {
    const int64_t now = nowNs();
    for (auto& m : pads_) {
        if (!m) continue;
        if (m->ledAgainAt > 0 && m->ledAgainAt <= now) {
            m->ledAgainAt = 0;
            showLights(*m);
        }
        if (m->buzzEndAt > 0 && m->buzzEndAt <= now) {
            m->buzzEndAt = 0;
            m->src->endBuzz();
        }
    }
    armPadTimer();
}

void Daemon::syncPad(size_t i) {
    std::set<uint16_t> keys;
    std::map<uint16_t, int32_t> abs;
    if (!pads_[i]->src->currentState(&keys, &abs)) return;
    router_.syncExternal(static_cast<int>(i), keys, abs, nowNs());
}

void Daemon::closePad(size_t i, const char* why, bool restore) {
    say("%s (player %d): %s", pads_[i]->event.c_str(), pads_[i]->player, why);
    forgetRumble(pads_[i]->src.get());
    // Its held buttons let go on its player's device, its number free (nobody else moves), its id never
    // given again, the players published.
    router_.padLeft(static_cast<int>(i), nowNs());
    const HiddenNode node = pads_[i]->node;
    const bool putBack = restore && pads_[i]->hidden;
    epoll_ctl(ep_, EPOLL_CTL_DEL, pads_[i]->src->fd(), nullptr);
    padEvents_.erase(pads_[i]->event);
    pads_[i].reset();  // closing its node ends the grab
    rejected_.clear();
    companionsDue_ = true;
    // The pad is still there: games get its node back at once (nothing rescans until the next inotify wake
    // otherwise), and padd takes it again after a second (the rescan timer; the inotify wake the node's
    // return makes skips it until then).
    if (putBack && !restoreNode(opt_.sysDir, opt_.devInputDir, node)) {
        say("%s: its node was not put back (gone, or mknod failed)", node.event.c_str());
    }
    if (!restore) {
        scans_.gone();
        return;
    }
    scans_.failed(node.event, nowNs());
    armRescan();
}

void Daemon::syncCompanions() {
    companionsDue_ = false;
    // Not looked for at all while every pad is player 1's.
    bool any = false;
    for (const auto& m : pads_) any = any || (m && m->player != Players::kBuiltIn);
    std::set<std::string> wanted;
    if (any) {
        EvdevSource::Paths paths;
        paths.devInputDir = opt_.devInputDir;
        paths.privateDir = opt_.privateDir;
        for (const NodeEntry& n : listNodes(opt_.sysDir)) {
            if (openEvents_.count(n.event) || padEvents_.count(n.event)) continue;
            bool others = false, playerOnes = false;
            for (const auto& m : pads_) {
                if (!m || !companionOf(n, m->src->info())) continue;
                (m->player == Players::kBuiltIn ? playerOnes : others) = true;
            }
            if (!others || playerOnes) continue;
            wanted.insert(n.event);
            if (companions_.count(n.event)) continue;
            std::string err;
            std::unique_ptr<EvdevSource> s = EvdevSource::open(n, paths, &err);
            if (!s) continue;
            s->releaseHeld();
            if (!s->grab()) continue;  // the menu's while it is shown (grabKeyboards); tried again after
            if (opt_.verbose) say("%s (%s): its pad is not player 1's: grabbed", n.event.c_str(), n.name.c_str());
            companions_[n.event] = std::move(s);
        }
    }
    bool freed = false;
    for (auto it = companions_.begin(); it != companions_.end();) {
        // One whose device went while another took its number answers no more: opened again next time.
        const bool keep = wanted.count(it->first) && it->second->connected();
        if (!keep && wanted.count(it->first)) companionsDue_ = true;
        freed = freed || !keep;
        it = keep ? std::next(it) : companions_.erase(it);
    }
    if (freed && router_.intercept()) grabKeyboards();  // player 1's now: the menu's while it is shown
}

void Daemon::forgetRumble(const EvdevSource* s) {
    if (rumbleLast_ != s) return;
    rumbleLast_ = nullptr;
    rumbleOn_ = false;
}

void Daemon::present(bool timedOut) {
    if (router_.merger()) return;
    std::vector<std::optional<SourceCaps>> caps(spec_.sources.size());
    for (size_t i = 0; i < open_.size(); ++i) {
        if (open_[i]) caps[i] = open_[i]->caps();
        else if (timedOut && spec_.sources[i].required) say("%s: not found; the pad starts without it",
                                                              spec_.sources[i].id.c_str());
    }
    const Layout& layout = router_.attachPad(caps);
    std::string err;
    pad_ = UinputSink::create(opt_.uinput, padSetup(layout, rumble_.maxEffects()), &err);
    if (!pad_) {
        // Not from here: the pads grabbed and hidden so far are given back first (the end of run()).
        say("can't create the pad: %s", err.c_str());
        failed_ = true;
        return;
    }
    add(pad_->fd(), tag(kPad));
    // Thimsy Keys always stands (PADD-ROUTER): the router's keys and the overlay's key requests, with
    // device.json's KEY_* buttons.
    keys_ = UinputSink::create(opt_.uinput, thimsyKeysSetup(layout), &err);
    if (!keys_) say("can't create the keyboard: %s; the hotkey router's keys go nowhere", err.c_str());
    publishDevices();
    armTimer(waitTimer_, 0);
    writeMappings(layout);
    // Intercept and ABXY Swap before the sources' state, so a button held now goes where they say.
    router_.applySettings(nowNs());
    for (size_t i = 0; i < open_.size(); ++i) {
        if (open_[i]) syncFrom(static_cast<int>(i));
    }
    if (control_) control_->setReady(true);
    // The hotkey layer's settings, now that the pad's layout is known, and the players.
    router_.padReady(eventNodeOf(opt_.sysDir, pad_->sysName()), nowNs());
    // The two-finger tap's switch is read now: the touchscreens, if it is on.
    syncTouchscreens();
    say("%s ready", kPadName);
}

void Daemon::syncFrom(int i) {
    std::set<uint16_t> keys;
    std::map<uint16_t, int32_t> abs;
    if (!open_[i]->currentState(&keys, &abs)) return;
    router_.syncSource(i, keys, abs, nowNs());
}

void Daemon::closeSource(int i, const char* why, bool gone) {
    say("%s: %s", spec_.sources[i].id.c_str(), why);
    forgetRumble(open_[i].get());
    epoll_ctl(ep_, EPOLL_CTL_DEL, open_[i]->fd(), nullptr);
    for (auto it = openEvents_.begin(); it != openEvents_.end();) {
        if (it->second != i) {
            ++it;
            continue;
        }
        if (gone) scans_.gone();
        else scans_.failed(it->first, nowNs());
        it = openEvents_.erase(it);
    }
    if (!gone) armRescan();
    open_[i].reset();
    rejected_.clear();
    router_.dropSource(i, nowNs());
}

void Daemon::makeMouse() {
    std::string err;
    mouse_ = UinputSink::create(opt_.uinput, mouseSetup(), &err);
    publishDevices();
    if (mouse_) say("%s made", kMouseName);
    else if (mouseRetryAt_ == 0) say("can't create %s: %s; tried again every second", kMouseName, err.c_str());
    mouseRetryAt_ = mouse_ ? 0 : nowNs() + ScanPlan::kRetryNs;
}

void Daemon::emit(const std::vector<OutEvent>& evs) {
    if (evs.empty()) return;
    // Mouse Mode takes the pad's controls from the game whether or not its device stands: without
    // another try they would do nothing until the mode is turned off and on.
    if (mouseWanted_ && !mouse_ && nowNs() >= mouseRetryAt_) makeMouse();
    if (pad_ && !pad_->write(evs, Dev::Pad)) say("pad write: %s", strerror(errno));
    if (keys_ && !keys_->write(evs, Dev::Keys)) say("keyboard write: %s", strerror(errno));
    if (mouse_ && !mouse_->write(evs, Dev::Mouse)) say("mouse write: %s", strerror(errno));
    if (tap_) tap_->send(evs, Players::kBuiltIn);
}

EvdevSource* Daemon::rumbleNode(const Router::RumbleTarget& t) {
    const int s = spec_.rumbleSource;
    EvdevSource* motor = s >= 0 ? open_[s].get() : nullptr;
    switch (t.kind) {
        case Router::RumbleTarget::Kind::BuiltIn: return motor;
        case Router::RumbleTarget::Kind::Pad: {
            PadSlot* m = slot(t.id);
            return m ? m->src.get() : nullptr;
        }
        case Router::RumbleTarget::Kind::Direct:
            if (motor && motor->info().name == t.name) return motor;
            for (auto& m : pads_) {
                if (m && m->src->info().name == t.name && m->src->caps().ff.count(FF_RUMBLE)) return m->src.get();
            }
            return nullptr;
        case Router::RumbleTarget::Kind::None: return nullptr;
    }
    return nullptr;
}

void Daemon::vibrate(const std::vector<VibCommand>& cmds) {
    if (!cmds.empty()) {
        // Where it goes (core/Router.h's rumbleTarget: the Vibration Device, else player 1's pad
        // pressed last); a device found by name is the motor's node or an unmerged pad's.
        auto found = [this](const std::string& name) {
            const int s = spec_.rumbleSource;
            if (s >= 0 && open_[s] && open_[s]->info().name == name) return true;
            for (auto& m : pads_) {
                if (m && m->src->info().name == name && m->src->caps().ff.count(FF_RUMBLE)) return true;
            }
            return false;
        };
        const Router::RumbleTarget target = router_.rumbleTarget(found);
        EvdevSource* to = rumbleNode(target);
        // The route moved while the last device ran: it stops.
        if (rumbleLast_ && rumbleLast_ != to && rumbleOn_) rumbleLast_->rumble(VibCommand{});
        for (const VibCommand& sent : cmds) {
            // PWM Enable and Intensity act on the built-in motor's path only (core/Rumble.h).
            const VibCommand c = target.motor() ? motorCommand(sent, router_.motorLevel()) : sent;
            if (to && !to->rumble(c) && opt_.verbose) say("%s: rumble: %s", to->path().c_str(), strerror(errno));
            rumbleOn_ = c.on;
        }
        rumbleLast_ = to;
    }
    rearmRumble();
}

void Daemon::vibratePlayer(int player, const std::vector<VibCommand>& cmds) {
    if (!cmds.empty()) {
        for (int id : router_.rumblePads(player)) {
            PadSlot* m = slot(id);
            for (const VibCommand& c : cmds) {
                if (m && !m->src->rumble(c) && opt_.verbose) say("%s: rumble: %s", m->event.c_str(), strerror(errno));
            }
        }
    }
    rearmRumble();
}

void Daemon::rearmRumble() {
    int64_t next = rumble_.nextDeadlineNs();
    for (const auto& p : players_) {
        const int64_t at = p ? p->rumble.nextDeadlineNs() : -1;
        if (at >= 0 && (next < 0 || at < next)) next = at;
    }
    armTimer(rumbleTimer_, next);
}

// Every setting the controls follow, read again on any change (Control's fd): the router applies
// them; a pad newly named in Devices to Capture is taken at once, and one only its name there had taken is
// let go when it is named no more.
void Daemon::applyControl() {
    const MotorLevel motor = router_.motorLevel();
    router_.applySettings(nowNs());
    syncTouchscreens();
    // PWM Enable or Intensity changed during a rumble: what plays now, again, at the new level.
    const VibCommand now = rumble_.current(nowNs());
    if (resendOnLevelChange(motor, router_.motorLevel(), now, rumbleOn_)) vibrate({now});
    if (!control_) return;
    std::string devices = control_->get(kDevicesKey);
    if (devices != devicesToCapture_) {
        devicesToCapture_ = devices;
        const std::vector<std::string> capture = parseDeviceList(devices);
        for (size_t i = 0; i < pads_.size(); ++i) {
            if (!pads_[i] || classifyNode(pads_[i]->cls, capture).cls == NodeClass::External) continue;
            closePad(i, "no longer in Devices to Capture: left to games", /*restore=*/true);
        }
        if (router_.merger()) scan();
    }
}

void Daemon::publishDevices() {
    thimsy::padd::InputDeviceList devices;
    if (pad_) devices[pad_->sysName()] = thimsy::padd::DeviceKind::Pad;
    if (keys_) devices[keys_->sysName()] = thimsy::padd::DeviceKind::Keys;
    if (mouse_) devices[mouse_->sysName()] = thimsy::padd::DeviceKind::Mouse;
    for (const auto& p : players_) {
        if (p) devices[p->sink->sysName()] = thimsy::padd::DeviceKind::Pad;
    }
    const std::string text = thimsy::padd::inputDevicesText(devices);
    if (devicesWritten_ && text == devicesText_) return;
    thimsy::AtomicWriteOptions o;
    o.durable = false;  // tmpfs
    std::string err;
    if (!thimsy::makeDirs(opt_.inputDir) ||
        !thimsy::writeFileAtomic(opt_.inputDir + "/" + thimsy::padd::kInputDevicesFile, text, o, &err)) {
        say("%s: can't write the list of devices: %s", opt_.inputDir.c_str(), err.empty() ? strerror(errno) : err.c_str());
        return;
    }
    devicesText_ = text;
    devicesWritten_ = true;
}

void Daemon::writeMappings(const Layout& layout) {
    thimsy::AtomicWriteOptions o;
    o.durable = false;  // tmpfs
    const std::string dir = opt_.inputDir;
    std::string err;
    bool ok = thimsy::makeDirs(dir + "/" + thimsy::padd::kRetroarchAutoconfigDir) &&
              thimsy::writeFileAtomic(dir + "/" + kSdlMappingFile, sdlMappings(layout), o, &err);
    // Every player's, whether its device stands or not: a game may start before its pad is plugged in.
    for (int n = 1; ok && n <= kMaxPublishedPlayers; ++n) {
        ok = thimsy::writeFileAtomic(dir + "/" + retroarchAutoconfigFile(n),
                                     retroarchAutoconfig(layout, playerDeviceName(n)), o, &err);
    }
    if (!ok) say("%s: can't write the pads' mappings: %s", dir.c_str(), err.empty() ? strerror(errno) : err.c_str());
}

void Daemon::acceptTap() {
    for (int fd : tap_->acceptClients()) {
        struct epoll_event ev;
        memset(&ev, 0, sizeof ev);
        ev.events = EPOLLIN | EPOLLRDHUP;
        ev.data.u64 = tag(kTapClient, static_cast<uint32_t>(fd));
        if (epoll_ctl(ep_, EPOLL_CTL_ADD, fd, &ev) != 0) {
            say("tap client: epoll: %s", strerror(errno));
            tap_->dropClient(fd);
            continue;
        }
        router_.tapConnected(fd, nowNs());
    }
}

void Daemon::tapClient(int fd, uint32_t events) {
    std::vector<std::string> requests;
    const bool open = tap_->readRequests(fd, &requests) && !(events & (EPOLLHUP | EPOLLERR | EPOLLRDHUP));
    for (const std::string& r : requests) {
        if (!router_.tapRequest(fd, r, nowNs()) && opt_.verbose) say("tap client %d: refused \"%s\"", fd, r.c_str());
    }
    if (open) {
        // Room again for a client that missed packets: it is told so now, whether or not more follow.
        if ((events & EPOLLOUT) && tap_->tellMissed(fd)) watchTap(fd, false);
        return;
    }
    // Closed (the overlay quit, crashed or was killed): its lease goes at once (guard 3).
    epoll_ctl(ep_, EPOLL_CTL_DEL, fd, nullptr);
    tap_->dropClient(fd);
    router_.tapGone(fd, nowNs());
}

void Daemon::reapTap() {
    if (!tap_) return;
    for (int fd : tap_->takeGone()) router_.tapGone(fd, nowNs());  // closed by takeGone (out of epoll)
    for (int fd : tap_->takeBehind()) watchTap(fd, true);
}

void Daemon::watchTap(int fd, bool behind) {
    struct epoll_event ev;
    memset(&ev, 0, sizeof ev);
    ev.events = EPOLLIN | EPOLLRDHUP;
    if (behind) ev.events |= EPOLLOUT;
    ev.data.u64 = tag(kTapClient, static_cast<uint32_t>(fd));
    epoll_ctl(ep_, EPOLL_CTL_MOD, fd, &ev);  // fails for one that closed meanwhile: nothing to watch
}

void Daemon::grabKeyboards() {
    EvdevSource::Paths paths;
    paths.devInputDir = opt_.devInputDir;
    paths.privateDir = opt_.privateDir;
    for (const NodeEntry& n : listNodes(opt_.sysDir)) {
        if (openEvents_.count(n.event) || padEvents_.count(n.event) || companions_.count(n.event)) continue;
        if (!isKeyboardNode(n.cls)) continue;
        bool taken = false;
        for (const Keyboard& k : keyboards_) taken = taken || (k.src && k.event == n.event);
        if (taken) continue;
        std::string err;
        std::unique_ptr<EvdevSource> s = EvdevSource::open(n, paths, &err);
        if (!s) {
            if (opt_.verbose) say("%s: keyboard: %s", n.event.c_str(), err.c_str());
            continue;
        }
        // A key held as the menu opens is let go for the game first (one batch), then the grab.
        const int released = s->releaseHeld();
        if (released < 0) {
            say("%s (%s): could not let go of held keys: %s", n.event.c_str(), n.name.c_str(), strerror(errno));
        }
        if (!s->grab()) {
            say("%s (%s): keyboard grab failed: %s; it still reaches the game", n.event.c_str(), n.name.c_str(),
                strerror(errno));
            continue;
        }
        size_t i = 0;
        while (i < keyboards_.size() && keyboards_[i].src) ++i;
        if (i == keyboards_.size()) keyboards_.emplace_back();
        if (!add(s->fd(), tag(kKeyboard, static_cast<uint32_t>(i)))) {
            say("%s: epoll: %s", n.event.c_str(), strerror(errno));
            continue;  // closing it ends the grab
        }
        if (opt_.verbose) say("%s (%s): keyboard grabbed for the menu (%d keys let go)", n.event.c_str(), n.name.c_str(),
                            released < 0 ? 0 : released);
        keyboards_[i].event = n.event;
        keyboards_[i].held = HeldKeys();
        keyboards_[i].src = std::move(s);
    }
}

void Daemon::releaseKeyboards() {
    for (Keyboard& k : keyboards_) {
        if (!k.src) continue;
        // A key still held (the Enter that closed the menu) is no key of the game's: let go in the
        // node while the grab stands, so the game gets neither its repeats nor its release.
        k.src->releaseHeld();
        letGoOnTap(&k.held);
        epoll_ctl(ep_, EPOLL_CTL_DEL, k.src->fd(), nullptr);
        k.src.reset();  // closing ends the grab: the game reads it again
    }
    keyboards_.clear();
    companionsDue_ = true;  // one of them may be another player's pad's
}

void Daemon::syncTouchscreens() {
    if (!router_.twoFingerTapOn()) {
        for (Touch& t : touches_) {
            if (t.src) epoll_ctl(ep_, EPOLL_CTL_DEL, t.src->fd(), nullptr);
        }
        touches_.clear();
        return;
    }
    EvdevSource::Paths paths;
    paths.devInputDir = opt_.devInputDir;
    paths.privateDir = opt_.privateDir;
    for (const NodeEntry& n : listNodes(opt_.sysDir)) {
        if (openEvents_.count(n.event) || padEvents_.count(n.event) || !isTouchscreenNode(n.cls)) continue;
        bool taken = false;
        for (const Touch& t : touches_) taken = taken || (t.src && t.event == n.event);
        if (taken) continue;
        std::string err;
        std::unique_ptr<EvdevSource> s = EvdevSource::open(n, paths, &err);
        if (!s) {
            if (opt_.verbose) say("%s: touchscreen: %s", n.event.c_str(), err.c_str());
            continue;
        }
        size_t i = 0;
        while (i < touches_.size() && touches_[i].src) ++i;
        if (i == touches_.size()) touches_.emplace_back();
        if (!add(s->fd(), tag(kTouch, static_cast<uint32_t>(i)))) {
            say("%s: epoll: %s", n.event.c_str(), strerror(errno));
            continue;
        }
        if (opt_.verbose) say("%s (%s): touchscreen watched for the two-finger tap", n.event.c_str(), n.name.c_str());
        touches_[i].event = n.event;
        touches_[i].tap = std::make_unique<TouchTap>(s->caps());
        touches_[i].src = std::move(s);
    }
}

void Daemon::touchEvents(size_t i) {
    Touch& t = touches_[i];
    std::vector<SourceEvent> in;
    const EvdevSource::Read r = t.src->readEvents(0, &in);
    for (const SourceEvent& e : in) {
        if (t.tap->event(e) && router_.twoFingerTap(nowNs()) && opt_.verbose) {
            say("%s: two-finger tap: Quick Menu", t.event.c_str());
        }
    }
    if (r != EvdevSource::Read::Ok) {
        const bool gone = r == EvdevSource::Read::Gone;
        say("%s: touchscreen %s", t.event.c_str(), gone ? "gone" : "read failed");
        epoll_ctl(ep_, EPOLL_CTL_DEL, t.src->fd(), nullptr);
        t.src.reset();
        t.tap.reset();
        if (gone) scans_.gone();
        else scans_.failed(t.event, nowNs());
        armRescan();
    }
}

void Daemon::keyboardEvents(size_t i) {
    Keyboard& k = keyboards_[i];
    std::vector<SourceEvent> in;
    const EvdevSource::Read r = k.src->readEvents(0, &in);
    // The menu's: keys and their reports only (no scan codes, no LEDs), on the tap with no pad.
    std::vector<OutEvent> evs;
    for (const SourceEvent& e : in) {
        if (e.type == EV_KEY || (e.type == EV_SYN && e.code == SYN_REPORT)) {
            evs.push_back(OutEvent{Dev::Tap, e.type, e.code, e.value});
            k.held.sent(evs.back());
        }
    }
    if (tap_ && !evs.empty()) tap_->send(evs, kTapKeyboardPlayer, 0);
    if (r != EvdevSource::Read::Ok) {
        const bool gone = r == EvdevSource::Read::Gone;
        say("%s: keyboard %s", k.event.c_str(), gone ? "gone" : "read failed");
        letGoOnTap(&k.held);
        epoll_ctl(ep_, EPOLL_CTL_DEL, k.src->fd(), nullptr);
        k.src.reset();
        if (gone) scans_.gone();
        else scans_.failed(k.event, nowNs());
        armRescan();
    }
}

void Daemon::letGoOnTap(HeldKeys* held) {
    const std::vector<OutEvent> up = held->letGo();
    if (tap_ && !up.empty()) tap_->send(up, kTapKeyboardPlayer, 0);
}

int Daemon::run() {
    ep_ = epoll_create1(EPOLL_CLOEXEC);
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGHUP);
    sigprocmask(SIG_BLOCK, &mask, nullptr);
    signal(SIGPIPE, SIG_IGN);
    sig_ = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
    waitTimer_ = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    rumbleTimer_ = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    chordTimer_ = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    rescanTimer_ = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    padTimer_ = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    settleTimer_ = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (ep_ < 0 || sig_ < 0 || waitTimer_ < 0 || rumbleTimer_ < 0 || chordTimer_ < 0 || rescanTimer_ < 0 ||
        padTimer_ < 0 || settleTimer_ < 0) {
        say("setup: %s", strerror(errno));
        return 1;
    }
    add(sig_, tag(kSignal));
    add(waitTimer_, tag(kWaitTimer));
    add(rumbleTimer_, tag(kRumbleTimer));
    add(chordTimer_, tag(kChordTimer));
    add(rescanTimer_, tag(kRescanTimer));
    add(padTimer_, tag(kPadTimer));
    add(settleTimer_, tag(kSettleTimer));

    std::string err;
    control_ = Control::create(thimsy::ConfigStore::defaultRoots(), nullptr, &err);
    if (control_) {
        add(control_->fd(), tag(kControl));
        devicesToCapture_ = control_->get(kDevicesKey);
        // Intercept is a lease (overlay.md section 8, guard 3): padd starts with it off whatever an
        // earlier padd or Nano left in the key, which is only its mirror now.
        control_->set(kInterceptKey, "0");
        control_->setReady(false);  // an earlier padd that was killed left it "1"
        // An earlier padd may have stopped with the function button held: the session would turn
        // every Volume press into brightness (sys.thimsy.padd.fn, C-9b), and thimsy-rescue would
        // time a hold nobody is making (sys.thimsy.padd.fn_hold, CU-W40-D13-4).
        control_->set(thimsy::padd::kFnKey, "");
        control_->set(thimsy::padd::kFnHoldKey, "");
    } else {
        say("no config store (%s): intercept, ABXY Swap and the hotkeys are unavailable", err.c_str());
    }
    const char* stageEnv = getenv("THIMSY_STAGE_SOCK");
    if (stageEnv && *stageEnv && opt_.stageSock == kDefaultStageSock) opt_.stageSock = stageEnv;
    {
        // Group nano (OA-27): Nano and the games' plane hook connect once they run as nano. No
        // such group (a host run): the socket stays root's.
        const struct group* gr = getgrnam("nano");
        std::string warn;
        tap_ = TapServer::create(opt_.tapPath, &err, gr ? gr->gr_gid : static_cast<gid_t>(-1), &warn);
        if (!warn.empty()) say("%s", warn.c_str());
    }
    if (tap_) add(tap_->listenFd(), tag(kTapListen));
    else say("no intercept tap: %s", err.c_str());
    watch_ = NodeWatch::create(opt_.devInputDir);
    if (watch_) add(watch_->fd(), tag(kWatch));
    else say("%s: can't watch: hotplug is off", opt_.devInputDir.c_str());
    // Merge Controllers and an earlier padd's slots file before the first pad is placed. The pads the first
    // scan finds are placed together; on the first start of a boot those that turn up in the next moments too.
    router_.begin(nowNs(), /*scanning=*/true);
    booting_ = !router_.restoring();
    if (booting_) armTimer(settleTimer_, nowNs() + kBootSettleNs);

    armTimer(waitTimer_, nowNs() + static_cast<int64_t>(opt_.waitMs) * 1000000);
    publishDevices();   // an earlier padd's list goes: its devices went with it
    scan();
    if (companionsDue_) syncCompanions();

    bool running = true;
    while (running && !failed_) {
        struct epoll_event evs[16];
        int n = epoll_wait(ep_, evs, 16, -1);
        if (n < 0) {
            if (errno == EINTR) continue;
            say("epoll_wait: %s", strerror(errno));
            failed_ = true;
            break;
        }
        for (int k = 0; k < n && !failed_; ++k) {
            Kind kind = static_cast<Kind>(evs[k].data.u64 >> 32);
            uint32_t idx = static_cast<uint32_t>(evs[k].data.u64);
            uint64_t ticks;
            switch (kind) {
                case kSignal: {
                    struct signalfd_siginfo si;
                    while (read(sig_, &si, sizeof si) == static_cast<ssize_t>(sizeof si)) {
                        say("signal %u: stopping", si.ssi_signo);
                        running = false;
                    }
                    break;
                }
                case kWaitTimer:
                    while (read(waitTimer_, &ticks, sizeof ticks) > 0) {
                    }
                    scan();
                    present(true);
                    break;
                case kRumbleTimer: {
                    while (read(rumbleTimer_, &ticks, sizeof ticks) > 0) {
                    }
                    std::vector<VibCommand> c;
                    rumble_.tick(nowNs(), &c);
                    vibrate(c);
                    for (auto& p : players_) {
                        if (!p) continue;
                        c.clear();
                        p->rumble.tick(nowNs(), &c);
                        if (!c.empty()) vibratePlayer(p->player, c);
                    }
                    rearmRumble();
                    break;
                }
                case kChordTimer:
                    while (read(chordTimer_, &ticks, sizeof ticks) > 0) {
                    }
                    router_.tick(nowNs());
                    break;
                case kRescanTimer: {
                    while (read(rescanTimer_, &ticks, sizeof ticks) > 0) {
                    }
                    scans_.expire(nowNs());
                    scan();
                    armRescan();
                    break;
                }
                case kPadTimer:
                    while (read(padTimer_, &ticks, sizeof ticks) > 0) {
                    }
                    padTimer();
                    break;
                case kSettleTimer:
                    while (read(settleTimer_, &ticks, sizeof ticks) > 0) {
                    }
                    booting_ = false;
                    scan();  // ends in settled
                    break;
                case kWatch:
                    if (watch_->drain()) scan();
                    break;
                case kControl:
                    control_->drain();
                    applyControl();
                    break;
                case kTapListen:
                    acceptTap();
                    break;
                case kTapClient:
                    tapClient(static_cast<int>(idx), evs[k].events);
                    break;
                case kKeyboard:
                    if (idx < keyboards_.size() && keyboards_[idx].src) keyboardEvents(idx);
                    break;
                case kTouch:
                    if (idx < touches_.size() && touches_[idx].src) touchEvents(idx);
                    break;
                case kPad:
                    if (!pad_->handleRequests(this)) say("uinput read: %s", strerror(errno));
                    break;
                case kSource: {
                    int i = static_cast<int>(idx);
                    if (i < 0 || i >= static_cast<int>(open_.size()) || !open_[i]) break;
                    std::vector<SourceEvent> in;
                    EvdevSource::Read r = open_[i]->readEvents(i, &in);
                    int readErr = errno;
                    if (router_.merger()) {
                        for (const SourceEvent& e : in) {
                            router_.padEvent(e, nowNs());
                            if (router_.padNeedsSync(i)) syncFrom(i);
                        }
                    }
                    if (r == EvdevSource::Read::Gone) closeSource(i, "gone", true);
                    else if (r == EvdevSource::Read::Error) closeSource(i, strerror(readErr), false);
                    break;
                }
                case kExternal: {
                    const size_t i = idx;
                    if (i >= pads_.size() || !pads_[i]) break;
                    std::vector<SourceEvent> in;
                    EvdevSource::Read r = pads_[i]->src->readEvents(0, &in);
                    int readErr = errno;
                    for (const SourceEvent& e : in) {
                        // To its player's device (core/Router.h).
                        router_.externalEvent(static_cast<int>(i), e, nowNs());
                        if (router_.externalNeedsSync(static_cast<int>(i))) syncPad(i);
                    }
                    if (r == EvdevSource::Read::Gone) closePad(i, "gone");
                    else if (r == EvdevSource::Read::Error) closePad(i, strerror(readErr), true);
                    break;
                }
                case kPlayer: {
                    PlayerDevice* p = idx <= static_cast<uint32_t>(kMaxPublishedPlayers) ? players_[idx].get() : nullptr;
                    if (p && !p->sink->handleRequests(p)) say("player %u: uinput read: %s", idx, strerror(errno));
                    break;
                }
            }
        }
        // Tap clients a send found gone: their leases go too. Those that missed packets: watched.
        reapTap();
        // A node went: its number may be another device's by now (core/ScanPlan.h).
        if (scans_.due() && !failed_) scan();
        if (companionsDue_) syncCompanions();
    }

    std::vector<VibCommand> c;
    rumble_.stopAll(nowNs(), &c);
    vibrate(c);
    router_.clearPlayers();
    releaseKeyboards();
    touches_.clear();
    if (control_) control_->set(thimsy::padd::kFnKey, "");
    if (control_) control_->set(thimsy::padd::kFnHoldKey, "");
    // No padd, no intercept: the mirror says so.
    if (control_) control_->set(kInterceptKey, "0");
    // Every other player's device goes (UI_DEV_DESTROY); then each external pad's grab ends and its node is put
    // back, so games keep the pad while padd is down (controls.md 4.9). The built-in sources stay
    // hidden, as before: padd's restart re-opens them through the private node.
    for (auto& p : players_) p.reset();
    companions_.clear();
    std::vector<HiddenNode> back;
    for (const auto& m : pads_) {
        if (m && m->hidden) back.push_back(m->node);
    }
    pads_.clear();
    for (const HiddenNode& h : back) {
        if (!restoreNode(opt_.sysDir, opt_.devInputDir, h)) say("%s: its node was not put back", h.event.c_str());
    }
    if (control_) control_->setReady(false);
    // Last: a flip still being written waits for the disk, and S01padd kills padd after 2 s.
    stopShaderWorker();
    return failed_ ? 1 : 0;
}

void usage() {
    fprintf(stderr,
            "usage: thimsy-padd [--device FILE] [--wait-ms N] [--no-hide] [--verbose]\n"
            "       thimsy-padd --check [--device FILE]\n"
            "  --device FILE   device.json (default $THIMSY_DEVICE_JSON or /usr/share/thimsy/device.json)\n"
            "  --wait-ms N     how long to wait for required sources before starting without them\n"
            "  --sys DIR, --dev-input DIR, --uinput PATH, --tap PATH, --stage-sock PATH, --input-dir DIR,\n"
            "  --slots FILE, --players FILE   for tests\n");
}

}  // namespace
}  // namespace padd

int main(int argc, char** argv) {
    using namespace padd;
    Options o;
    const char* env = getenv("THIMSY_DEVICE_JSON");
    o.device = env && *env ? env : "/usr/share/thimsy/device.json";
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto value = [&]() -> std::string {
            if (i + 1 >= argc) {
                usage();
                exit(2);
            }
            return argv[++i];
        };
        if (a == "--device") o.device = value();
        else if (a == "--wait-ms") o.waitMs = atoi(value().c_str());
        else if (a == "--sys") o.sysDir = value();
        else if (a == "--dev-input") o.devInputDir = value();
        else if (a == "--uinput") o.uinput = value();
        else if (a == "--tap") o.tapPath = value();
        else if (a == "--stage-sock") o.stageSock = value();
        else if (a == "--input-dir") o.inputDir = value();
        else if (a == "--slots") o.slotsFile = value();
        else if (a == "--players") o.playersFile = value();
        else if (a == "--no-hide") o.hide = false;
        else if (a == "--verbose" || a == "-v") o.verbose = true;
        else if (a == "--check") o.check = true;
        else {
            usage();
            return 2;
        }
    }
    PadSpec spec;
    std::string err;
    std::vector<std::string> warnings;
    if (!loadPadSpec(o.device, &spec, &err, &warnings)) {
        say("%s", err.c_str());
        return 1;
    }
    for (const std::string& w : warnings) say("warning: %s", w.c_str());
    if (o.check) {
        printf("%s: %zu sources, %zu buttons, %zu axes%s\n", o.device.c_str(), spec.sources.size(),
               spec.buttons.size(), spec.axes.size(), spec.passThrough ? ", pass-through" : "");
        return 0;
    }
    // What it uses stays in memory: a button never waits for compressed memory or the card (DECISIONS.md
    // CU-MEMORY). Nothing is read in for it; where it is not allowed (a test), nothing is lost.
    mlockall(MCL_CURRENT | MCL_FUTURE | MCL_ONFAULT);
    Daemon d(o, std::move(spec));
    return d.run();
}
