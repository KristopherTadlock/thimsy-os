// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-padd: merges the device's input nodes (device.json's pad section) into one virtual pad,
// "Thimsy Gamepad" (IMPLEMENTATION.md F.2; decisions D23, I12, I13), and passes every external
// pad through its own uinput device, its mirror, so ABXY Swap, the hotkeys and menu blocking apply
// to every pad as on Android (docs/linux/controls.md, OA-69 Q14). With Merge Controllers on (the
// default, in every display mode; OA-76 Q1, OA-77) player 1's external controller is merged into
// Thimsy Gamepad instead (core/Router.h). One epoll loop, one thread (plus the config store's watcher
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
// S02padd starts it in the background at boot; it runs until SIGTERM, SIGINT or SIGHUP.

#include <dirent.h>
#include <errno.h>
#include <grp.h>
#include <linux/input.h>
#include <signal.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>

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
#include "core/Mirror.h"
#include "core/NodeAccess.h"
#include "core/PadClass.h"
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
#include "thimsy/watch.h"

namespace padd {
namespace {

struct Options {
    std::string device;
    std::string sysDir = "/sys";
    std::string devInputDir = "/dev/input";
    std::string uinput = "/dev/uinput";
    std::string privateDir = "/run/thimsy/padd";
    std::string tapPath = kDefaultTapPath;
    std::string stageSock = kDefaultStageSock;
    std::string inputDir = kInputDir;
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
    kMirrorSource,
    kMirrorSink,
    kRescanTimer,
    kLedTimer,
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

// Puts a hidden pad's node back in devInputDir, as it was, so games see the pad again: when its
// mirror fails, and when padd stops. Only while sysfs still shows the same device under that name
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

// One external pad: its node, grabbed and hidden, and its mirror (controls.md 4.2), or no mirror
// while it is merged into Thimsy Gamepad (4.11). Its index in Daemon::mirrors_ is its id for the
// Router. A game's force feedback on the mirror is passed to the pad (4.4).
struct MirrorSlot : UinputSink::FfPassHandler {
    std::string event;
    HiddenNode node;      // its /dev/input node as it was, for restoreNode
    bool hidden = false;  // padd unlinked it (or an earlier padd had)
    int player = 0;       // its mirror's number; 1 while merged; 0 before either
    std::string sysPath;  // its node's real sysfs path, from which its LEDs are found
    int lit = 0;          // the player its LEDs show (Router's lights), 0 before
    int64_t ledAgainAt = 0;  // when its LEDs are written once more (kLedAgainNs), 0 none
    bool ledFailed = false;  // a failed LED write was reported (once per pad)
    std::unique_ptr<EvdevSource> src;
    std::unique_ptr<UinputSink> sink;  // its mirror; none while merged

    int upload(const struct ff_effect& e) override { return src->ffUpload(e); }
    int erase(int id) override { return src->ffErase(id); }
    void play(int id, int count) override { src->ffPlay(id, count); }
    void gain(uint16_t g) override { src->ffWrite(FF_GAIN, g); }
    void autocenter(uint16_t v) override { src->ffWrite(FF_AUTOCENTER, v); }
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
    void mirrorEvents(int player, const std::vector<OutEvent>& evs) override {
        for (size_t i = 0; i < mirrors_.size(); ++i) {
            if (mirrors_[i] && mirrors_[i]->sink && mirrors_[i]->player == player) emitMirror(i, evs);
        }
    }
    bool createMirror(int id, int player, std::string* eventNode) override;
    void destroyMirror(int id, int player) override;
    void mergedChanged(int id, bool on) override;
    bool padState(int id, std::set<uint16_t>* keys, std::map<uint16_t, int32_t>* abs) override {
        MirrorSlot* m = slot(id);
        return m && m->src->currentState(keys, abs);
    }
    void abandonPad(int id) override;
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
    MirrorSlot* slot(int id) {
        return id >= 0 && static_cast<size_t>(id) < mirrors_.size() ? mirrors_[id].get() : nullptr;
    }
    void scan();
    bool takeSource(const NodeEntry& n, const EvdevSource::Paths& paths, std::vector<bool>* taken);
    void openMirror(const NodeEntry& n, const EvdevSource::Paths& paths);
    // restore: the pad is still there (a read error, not its removal): its node is put back and it
    // is mirrored again after ScanPlan::kRetryNs.
    void closeMirror(size_t i, const char* why, bool restore = false);
    // Lets the pad's node go (closing it ends the grab). putBack: the pad is still there, so its
    // node is put back if padd hid it; retry: padd takes it again after ScanPlan::kRetryNs.
    void releaseSlot(size_t i, bool putBack, bool retry);
    // Writes a pad's LEDs for the player it is (nano/NanoPadLights.h through its sysfs path), and the
    // timer that writes them once more.
    void showLights(MirrorSlot& m);
    void armLedTimer();
    void ledTimer();
    // Where Thimsy Gamepad's rumble goes now (core/Router.h's rumbleTarget), and that device's node.
    EvdevSource* rumbleNode(const Router::RumbleTarget& t);
    // A device padd is about to close is no longer the one the last rumble went to.
    void forgetRumble(const EvdevSource* s);
    void armRescan() { armTimer(rescanTimer_, scans_.nextNs()); }
    void syncMirror(size_t i);
    void emitMirror(size_t i, const std::vector<OutEvent>& evs);
    void present(bool timedOut);
    void syncFrom(int i);
    // gone: the device went; otherwise its node failed a read and is opened again after
    // ScanPlan::kRetryNs.
    void closeSource(int i, const char* why, bool gone);
    void emit(const std::vector<OutEvent>& evs);
    void makeMouse();
    void vibrate(const std::vector<VibCommand>& cmds);
    void rearmRumble() { armTimer(rumbleTimer_, rumble_.nextDeadlineNs()); }
    void applyControl();
    void shaderWorker();
    // Ends the shader worker once the flips queued before it are written.
    void stopShaderWorker();
    void writeMappings(const Layout& layout);
    // The tap's clients: new connections, their requests, their close (the lease goes with it).
    void acceptTap();
    void tapClient(int fd, uint32_t events);
    void reapTap();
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
    std::unique_ptr<UinputSink> pad_, keys_;
    std::unique_ptr<UinputSink> mouse_;  // Thimsy Virtual Mouse, while Mouse Mode is on
    bool mouseWanted_ = false;           // Mouse Mode is on, whether or not the device could be made
    int64_t mouseRetryAt_ = 0;           // when it is tried again after a failure, 0 none failed
    Rumble rumble_;
    std::unique_ptr<Control> control_;
    std::unique_ptr<TapServer> tap_;
    std::unique_ptr<NodeWatch> watch_;
    int ep_ = -1, sig_ = -1, waitTimer_ = -1, rumbleTimer_ = -1, chordTimer_ = -1, rescanTimer_ = -1;
    int ledTimer_ = -1;
    EvdevSource* rumbleLast_ = nullptr;  // the node the last rumble command went to
    bool rumbleOn_ = false;              // and whether it left the motor running
    ScanPlan scans_;                     // when to look for nodes again
    bool failed_ = false;                // padd cannot go on: run() cleans up and returns 1

    // External pads (controls.md 4).
    // Index = the epoll tag's and the Router's id. An empty slot is reused, so Nano never sees it:
    // sys.thimsy.padd.pads carries the Router's handle (Router::handleOf).
    std::vector<std::unique_ptr<MirrorSlot>> mirrors_;
    std::map<std::string, size_t> mirrorEvents_;        // eventN -> mirrors_ index
    // eventN -> its sysfs path: a pad whose mirror could not be made (abandonPad), left to games until
    // it goes (a new connection has a new inputN in its path).
    std::map<std::string, std::string> abandoned_;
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
            say("summon %d (player %d)", a.summon, player);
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
        case ChordAction::Kind::Function:
            break;  // every press of the button: its store key is the record
        case ChordAction::Kind::FunctionHold:
            break;  // a clean hold's start or end: its store key is the record
        case ChordAction::Kind::Menu:
            say("hotkey tap (player %d): no Nano menu over this game, the profile's menu action", player);
            break;
        case ChordAction::Kind::GoHome:
            say("Back held 3 s: Nano's menu in front%s", a.quitSent ? " (the long press already quit the game)" : "");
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
    const std::vector<NodeEntry> listed = listNodes(opt_.sysDir);
    for (const NodeEntry& n : listed) {
        if (openEvents_.count(n.event) || mirrorEvents_.count(n.event)) continue;
        // device.json's sources first, by a cheap match on the sysfs name.
        bool candidate = false;
        for (size_t i = 0; i < spec_.sources.size(); ++i) {
            if (!taken[i] && spec_.sources[i].match.name == n.name) candidate = true;
        }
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
        // Its mirror could not be made: left to games while it stays connected.
        auto ab = abandoned_.find(n.event);
        if (ab != abandoned_.end() && ab->second == n.sysPath) continue;
        openMirror(n, paths);
    }
    // A keyboard plugged in while the menu is shown is the menu's too.
    if (router_.intercept()) grabKeyboards();
    // A touchscreen plugged in while the two-finger tap is on is watched too.
    syncTouchscreens();
    // A pad left to games that went (or whose node number another device took) is forgotten.
    for (auto it = abandoned_.begin(); it != abandoned_.end();) {
        bool there = false;
        for (const NodeEntry& n : listed) there = there || (n.event == it->first && n.sysPath == it->second);
        it = there ? std::next(it) : abandoned_.erase(it);
    }
    if (!router_.merger()) {
        bool all = true;
        for (size_t i = 0; i < spec_.sources.size(); ++i) {
            if (spec_.sources[i].required && !open_[i]) all = false;
        }
        if (all) present(false);
    }
}

void Daemon::openMirror(const NodeEntry& n, const EvdevSource::Paths& paths) {
    std::string err;
    std::unique_ptr<EvdevSource> s = EvdevSource::open(n, paths, &err);
    if (!s) {
        if (rejected_.insert(n.event + err).second) say("%s: %s", n.event.c_str(), err.c_str());
        return;
    }
    // Without the grab a game would read the pad twice: leave it to games as it is.
    if (!s->grab()) {
        if (rejected_.insert(n.event + "grab").second) {
            say("%s (%s): EVIOCGRAB failed: %s; left to games unmirrored", n.event.c_str(), n.name.c_str(),
                strerror(errno));
        }
        return;
    }
    std::unique_ptr<MirrorSlot> m(new MirrorSlot);
    m->event = n.event;
    m->node.event = n.event;
    m->node.major = n.major;
    m->node.minor = n.minor;
    m->sysPath = n.sysPath;
    m->src = std::move(s);

    size_t i = 0;
    while (i < mirrors_.size() && mirrors_[i]) ++i;
    if (i == mirrors_.size()) mirrors_.emplace_back();
    if (!add(m->src->fd(), tag(kMirrorSource, static_cast<uint32_t>(i)))) {
        say("%s: epoll: %s", n.event.c_str(), strerror(errno));
        return;  // not hidden yet: closing the node ends the grab and leaves the pad to games
    }
    mirrors_[i] = std::move(m);
    mirrorEvents_[n.event] = i;
    // Merge Controllers places it: its mirror (createMirror, back into this object) or merged into
    // Thimsy Gamepad. A mirror that could not be made lets the pad go (abandonPad): left to games.
    router_.padArrived(static_cast<int>(i), mirrors_[i]->src->info(), mirrors_[i]->src->caps(), nowNs());
    if (!mirrors_[i]) return;
    MirrorSlot& slotRef = *mirrors_[i];
    // Hidden only once its place stands and it is read, so no failure above loses a pad to games.
    if (opt_.hide) {
        struct stat st;
        if (stat(slotRef.src->path().c_str(), &st) == 0 && S_ISCHR(st.st_mode)) {
            slotRef.node.mode = st.st_mode & 07777;
            slotRef.node.uid = st.st_uid;
            slotRef.node.gid = st.st_gid;
        }
        slotRef.hidden = slotRef.src->hide();
        if (!slotRef.hidden) say("%s: can't hide: %s", slotRef.src->path().c_str(), strerror(errno));
    }
}

bool Daemon::createMirror(int id, int player, std::string* eventNode) {
    MirrorSlot* m = slot(id);
    if (!m) return false;
    std::string err;
    const NodeInfo& info = m->src->info();
    const SourceCaps& caps = m->src->caps();
    const int faceTag = faceTagForExternal(info);  // the router's mirror takes the same
    const int effects = caps.ffEffectsMax > 0 ? caps.ffEffectsMax : 16;
    std::unique_ptr<UinputSink> sink =
            UinputSink::create(opt_.uinput, mirrorSetup(info, caps, player, faceTag, effects), &err);
    if (!sink) {
        say("%s (%s): can't create its mirror: %s; left to games unmirrored", m->event.c_str(), info.name.c_str(),
            err.c_str());
        return false;
    }
    if (!add(sink->fd(), tag(kMirrorSink, static_cast<uint32_t>(id)))) {
        say("%s: epoll: %s", m->event.c_str(), strerror(errno));
        return false;
    }
    say("%s (%s, %04x:%04x): mirrored as player %d", m->event.c_str(), info.name.c_str(),
        static_cast<unsigned>(info.vendor & 0xffff), static_cast<unsigned>(info.product & 0xffff), player);
    *eventNode = eventNodeOf(opt_.sysDir, sink->sysName());
    m->sink = std::move(sink);
    m->player = player;
    return true;
}

void Daemon::destroyMirror(int id, int player) {
    MirrorSlot* m = slot(id);
    if (!m || !m->sink) return;
    say("%s: player %d's mirror goes", m->event.c_str(), player);
    // The pad stays open (merged or reassigned): what a game uploaded through the mirror is stopped
    // and erased, so a rumble playing now (an endless one too) does not run on and no slot leaks.
    m->src->ffEraseAll();
    forgetRumble(m->src.get());
    epoll_ctl(ep_, EPOLL_CTL_DEL, m->sink->fd(), nullptr);
    m->sink.reset();  // UI_DEV_DESTROY: games see the device go
    m->player = 0;
}

void Daemon::mergedChanged(int id, bool on) {
    MirrorSlot* m = slot(id);
    if (!m) return;
    say("%s (%s): %s", m->event.c_str(), m->src->info().name.c_str(),
        on ? "merged into Thimsy Gamepad as player 1" : "no longer merged");
    m->player = on ? Players::kBuiltIn : 0;
    if (!on) {
        // Its rumble stops with the merge, and the effect Thimsy Gamepad's rumble uploaded to it is
        // erased before games get a mirror of it again.
        m->src->ffEraseAll();
        forgetRumble(m->src.get());
    }
}

void Daemon::abandonPad(int id) {
    MirrorSlot* m = slot(id);
    if (!m) return;
    // Left to games, its node back if padd hid it, and not taken again while it stays connected: a
    // uinput that keeps failing must not make padd grab and let go of the pad every second, nor
    // log createMirror's line each time (it is logged once per connection).
    abandoned_[m->event] = m->sysPath;
    releaseSlot(static_cast<size_t>(id), /*putBack=*/true, /*retry=*/false);
}

void Daemon::lights(int id, int player) {
    MirrorSlot* m = slot(id);
    if (!m) return;
    m->lit = player;
    showLights(*m);
    m->ledAgainAt = nowNs() + kLedAgainNs;
    armLedTimer();
}

void Daemon::showLights(MirrorSlot& m) {
    if (m.sysPath.empty() || m.lit <= 0) return;
    int failed = 0;
    std::string where;
    const std::vector<android::padlights::LedWrite> w =
            android::padlights::showPlayer(m.sysPath, m.lit, &failed, &where);
    if (w.empty()) {
        if (opt_.verbose) say("%s: no player LEDs padd knows", m.event.c_str());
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

void Daemon::armLedTimer() {
    int64_t next = -1;
    for (const auto& m : mirrors_) {
        if (m && m->ledAgainAt > 0 && (next < 0 || m->ledAgainAt < next)) next = m->ledAgainAt;
    }
    armTimer(ledTimer_, next);
}

void Daemon::ledTimer() {
    const int64_t now = nowNs();
    for (auto& m : mirrors_) {
        if (!m || m->ledAgainAt <= 0 || m->ledAgainAt > now) continue;
        m->ledAgainAt = 0;
        showLights(*m);
    }
    armLedTimer();
}

void Daemon::syncMirror(size_t i) {
    MirrorSlot& m = *mirrors_[i];
    std::set<uint16_t> keys;
    std::map<uint16_t, int32_t> abs;
    if (!m.src->currentState(&keys, &abs)) return;
    router_.syncExternal(static_cast<int>(i), keys, abs, nowNs());
}

void Daemon::emitMirror(size_t i, const std::vector<OutEvent>& evs) {
    if (evs.empty()) return;
    MirrorSlot& m = *mirrors_[i];
    if (!m.sink->write(evs, Dev::Pad)) say("%s's mirror: write: %s", m.event.c_str(), strerror(errno));
    if (tap_) tap_->send(evs, m.player, static_cast<int>(padCodesOf(m.src->info())));
}

void Daemon::closeMirror(size_t i, const char* why, bool restore) {
    MirrorSlot& m = *mirrors_[i];
    say("%s (player %d): %s", m.event.c_str(), m.player, why);
    // Its held buttons let go (on its mirror, or on Thimsy Gamepad while merged), the hotkey layer
    // forgets it, its mirror goes (destroyMirror), its number is free (nobody else moves; OA-77), its
    // handle is never given again, the players are published again.
    router_.padLeft(static_cast<int>(i), nowNs());
    if (mirrors_[i]) releaseSlot(i, restore, restore);
}

void Daemon::releaseSlot(size_t i, bool putBack, bool retry) {
    MirrorSlot& m = *mirrors_[i];
    const HiddenNode node = m.node;
    const bool restore = putBack && m.hidden;
    forgetRumble(m.src.get());
    epoll_ctl(ep_, EPOLL_CTL_DEL, m.src->fd(), nullptr);
    if (m.sink) epoll_ctl(ep_, EPOLL_CTL_DEL, m.sink->fd(), nullptr);
    mirrorEvents_.erase(m.event);
    mirrors_[i].reset();  // UI_DEV_DESTROY if a mirror was left; closing its node ends the grab
    rejected_.clear();
    // The pad is still there: games get its node back at once (nothing rescans until the next
    // inotify wake otherwise). With retry, padd takes it again after a second (the rescan timer; the
    // inotify wake the node's return makes skips it until then); an abandoned pad is skipped by
    // scan for as long as it stays (abandoned_).
    if (restore && !restoreNode(opt_.sysDir, opt_.devInputDir, node)) {
        say("%s: its node was not put back (gone, or mknod failed)", node.event.c_str());
    }
    if (!putBack) scans_.gone();
    if (!retry) return;
    scans_.failed(node.event, nowNs());
    armRescan();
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
        case Router::RumbleTarget::Kind::Merged: {
            MirrorSlot* m = slot(t.id);
            return m ? m->src.get() : nullptr;
        }
        case Router::RumbleTarget::Kind::Direct:
            if (motor && motor->info().name == t.name) return motor;
            for (auto& m : mirrors_) {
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
            for (auto& m : mirrors_) {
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

// Every setting the controls follow, read again on any change (Control's fd): the router applies
// them; a pad newly named in Devices to Capture is taken at once.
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
        if (router_.merger()) scan();
    }
}

void Daemon::writeMappings(const Layout& layout) {
    thimsy::AtomicWriteOptions o;
    o.durable = false;  // tmpfs
    const std::string dir = opt_.inputDir;
    std::string err;
    if (!thimsy::makeDirs(dir + "/autoconfig/udev") ||
        !thimsy::writeFileAtomic(dir + "/" + kSdlMappingFile, sdlMapping(layout), o, &err) ||
        !thimsy::writeFileAtomic(dir + "/" + kRetroarchAutoconfigFile, retroarchAutoconfig(layout), o,
                                 &err)) {
        say("%s: can't write the pad's mappings: %s", dir.c_str(), err.empty() ? strerror(errno) : err.c_str());
    }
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
    if (open) return;
    // Closed (the overlay quit, crashed or was killed): its lease goes at once (guard 3).
    epoll_ctl(ep_, EPOLL_CTL_DEL, fd, nullptr);
    tap_->dropClient(fd);
    router_.tapGone(fd, nowNs());
}

void Daemon::reapTap() {
    if (!tap_) return;
    for (int fd : tap_->takeGone()) router_.tapGone(fd, nowNs());  // closed by takeGone (out of epoll)
}

void Daemon::grabKeyboards() {
    EvdevSource::Paths paths;
    paths.devInputDir = opt_.devInputDir;
    paths.privateDir = opt_.privateDir;
    for (const NodeEntry& n : listNodes(opt_.sysDir)) {
        if (openEvents_.count(n.event) || mirrorEvents_.count(n.event) || !isKeyboardNode(n.cls)) continue;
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
        if (openEvents_.count(n.event) || mirrorEvents_.count(n.event) || !isTouchscreenNode(n.cls)) continue;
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
    ledTimer_ = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (ep_ < 0 || sig_ < 0 || waitTimer_ < 0 || rumbleTimer_ < 0 || chordTimer_ < 0 || rescanTimer_ < 0 ||
        ledTimer_ < 0) {
        say("setup: %s", strerror(errno));
        return 1;
    }
    add(sig_, tag(kSignal));
    add(waitTimer_, tag(kWaitTimer));
    add(rumbleTimer_, tag(kRumbleTimer));
    add(chordTimer_, tag(kChordTimer));
    add(rescanTimer_, tag(kRescanTimer));
    add(ledTimer_, tag(kLedTimer));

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
    // Merge Controllers before the first pad is placed, so a pad present at start goes straight to
    // its place; a reassignment request an earlier padd left in the store is not acted on.
    router_.begin(nowNs());

    armTimer(waitTimer_, nowNs() + static_cast<int64_t>(opt_.waitMs) * 1000000);
    scan();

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
                case kLedTimer:
                    while (read(ledTimer_, &ticks, sizeof ticks) > 0) {
                    }
                    ledTimer();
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
                case kMirrorSource: {
                    size_t i = idx;
                    if (i >= mirrors_.size() || !mirrors_[i]) break;
                    MirrorSlot& m = *mirrors_[i];
                    std::vector<SourceEvent> in;
                    EvdevSource::Read r = m.src->readEvents(0, &in);
                    int readErr = errno;
                    for (const SourceEvent& e : in) {
                        // To its mirror, or to Thimsy Gamepad while merged (core/Router.h).
                        router_.externalEvent(static_cast<int>(i), e, nowNs());
                        if (!mirrors_[i]) break;
                        if (router_.externalNeedsSync(static_cast<int>(i))) syncMirror(i);
                    }
                    if (!mirrors_[i]) break;
                    if (r == EvdevSource::Read::Gone) closeMirror(i, "gone");
                    else if (r == EvdevSource::Read::Error) closeMirror(i, strerror(readErr), true);
                    break;
                }
                case kMirrorSink: {
                    size_t i = idx;
                    if (i >= mirrors_.size() || !mirrors_[i] || !mirrors_[i]->sink) break;
                    if (!mirrors_[i]->sink->handleRequests(mirrors_[i].get())) {
                        say("%s's mirror: uinput read: %s", mirrors_[i]->event.c_str(), strerror(errno));
                    }
                    break;
                }
            }
        }
        // Tap clients a send found gone: their leases go too.
        reapTap();
        // A node went: its number may be another device's by now (core/ScanPlan.h).
        if (scans_.due() && !failed_) scan();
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
    // Each mirror goes (UI_DEV_DESTROY) and its grab ends; then each external pad's node is put
    // back, so games keep the pad while padd is down (controls.md 4.9). The built-in sources stay
    // hidden, as before: padd's restart re-opens them through the private node.
    std::vector<HiddenNode> back;
    for (const auto& m : mirrors_) {
        if (m && m->hidden) back.push_back(m->node);
    }
    mirrors_.clear();
    for (const HiddenNode& h : back) {
        if (!restoreNode(opt_.sysDir, opt_.devInputDir, h)) say("%s: its node was not put back", h.event.c_str());
    }
    if (control_) control_->setReady(false);
    // Last: a flip still being written waits for the disk, and S02padd kills padd after 2 s.
    stopShaderWorker();
    return failed_ ? 1 : 0;
}

void usage() {
    fprintf(stderr,
            "usage: thimsy-padd [--device FILE] [--wait-ms N] [--no-hide] [--verbose]\n"
            "       thimsy-padd --check [--device FILE]\n"
            "  --device FILE   device.json (default $THIMSY_DEVICE_JSON or /usr/share/thimsy/device.json)\n"
            "  --wait-ms N     how long to wait for required sources before starting without them\n"
            "  --sys DIR, --dev-input DIR, --uinput PATH, --tap PATH, --stage-sock PATH, --input-dir DIR   for tests\n");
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
    Daemon d(o, std::move(spec));
    return d.run();
}
