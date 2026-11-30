// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-padd: merges the device's input nodes (device.json's pad section) into one virtual pad,
// "Thimsy Gamepad" (IMPLEMENTATION.md F.2; decisions D23, I12, I13), and passes every external
// pad through its own uinput device, its mirror, so ABXY Swap, the hotkeys and menu blocking apply
// to every pad as on Android (docs/linux/controls.md, OA-69 Q14). One epoll loop, one thread (plus
// the config store's watcher thread, which only wakes the loop).
//
//   thimsy-padd [--device FILE] [--wait-ms N] [--no-hide] [--verbose]
//   thimsy-padd --check [--device FILE]     read device.json's pad section and exit
//
// S02padd starts it in the background at boot; it runs until SIGTERM or SIGINT.

#include <dirent.h>
#include <errno.h>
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

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "core/Chords.h"
#include "core/Mappings.h"
#include "core/Merger.h"
#include "core/Mirror.h"
#include "core/PadClass.h"
#include "core/PadSpec.h"
#include "core/Players.h"
#include "core/Rumble.h"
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
};
uint64_t tag(Kind k, uint32_t i = 0) { return (static_cast<uint64_t>(k) << 32) | i; }

// How long a pad whose node failed a read waits before padd mirrors it again, so a node that keeps
// failing cannot spin the loop.
constexpr int64_t kRetryNs = 1000 * 1000000LL;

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
    if (mknod(path.c_str(), S_IFCHR | (h.mode & 07777), makedev(h.major, h.minor)) != 0) {
        return errno == EEXIST;  // already back (the kernel, or someone else): left as it is
    }
    if (chown(path.c_str(), h.uid, h.gid) != 0) say("%s: chown: %s", path.c_str(), strerror(errno));
    // chmod past the umask.
    if (chmod(path.c_str(), h.mode & 07777) != 0) say("%s: chmod: %s", path.c_str(), strerror(errno));
    return true;
}

// One external pad: its node, grabbed and hidden, and its mirror (controls.md 4.2). A game's
// force feedback on the mirror is passed to the pad (4.4).
struct MirrorSlot : UinputSink::FfPassHandler {
    std::string event;
    HiddenNode node;      // its /dev/input node as it was, for restoreNode
    bool hidden = false;  // padd unlinked it (or an earlier padd had)
    int player = 0;
    std::unique_ptr<EvdevSource> src;
    std::unique_ptr<UinputSink> sink;
    std::unique_ptr<Mirror> core;

    int upload(const struct ff_effect& e) override { return src->ffUpload(e); }
    int erase(int id) override { return src->ffErase(id); }
    void play(int id, int count) override { src->ffPlay(id, count); }
    void gain(uint16_t g) override { src->ffWrite(FF_GAIN, g); }
    void autocenter(uint16_t v) override { src->ffWrite(FF_AUTOCENTER, v); }
};

class Daemon : public UinputSink::FfHandler {
 public:
    Daemon(const Options& o, PadSpec spec) : opt_(o), spec_(std::move(spec)), open_(spec_.sources.size()) {}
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

 private:
    bool add(int fd, uint64_t t) {
        struct epoll_event ev;
        memset(&ev, 0, sizeof ev);
        ev.events = EPOLLIN;
        ev.data.u64 = t;
        return epoll_ctl(ep_, EPOLL_CTL_ADD, fd, &ev) == 0;
    }
    void scan();
    bool takeSource(const NodeEntry& n, const EvdevSource::Paths& paths, std::vector<bool>* taken);
    void openMirror(const NodeEntry& n, const EvdevSource::Paths& paths);
    // restore: the pad is still there (a read error, not its removal): its node is put back and it
    // is mirrored again after kRetryNs.
    void closeMirror(size_t i, const char* why, bool restore = false);
    void armRescan();
    void syncMirror(size_t i);
    void emitMirror(size_t i, const std::vector<OutEvent>& evs);
    void present(bool timedOut);
    void syncFrom(int i);
    void closeSource(int i, const char* why);
    void emit(const std::vector<OutEvent>& evs);
    void vibrate(const std::vector<VibCommand>& cmds);
    void rearmRumble() { armTimer(rumbleTimer_, rumble_.nextDeadlineNs()); }
    void applyControl();
    void stopAllRumble();
    void runActions();
    void summon(const ChordAction& a);
    std::string padIdentity(int player) const;
    void publishPlayers(bool clear = false);
    void writeMappings();
    bool stickClicks() const;
    KeyHook hookFor(int controller) {
        return [this, controller](const std::vector<KeyEdge>& edges) {
            return chords_.keys(controller, edges, nowNs(), &actions_);
        };
    }

    Options opt_;
    PadSpec spec_;
    std::vector<std::unique_ptr<EvdevSource>> open_;
    std::map<std::string, int> openEvents_;  // eventN -> source
    std::set<std::string> rejected_;         // nodes already reported as not ours
    std::unique_ptr<Merger> merger_;
    std::unique_ptr<UinputSink> pad_, keys_;
    Rumble rumble_;
    std::unique_ptr<Control> control_;
    std::unique_ptr<TapServer> tap_;
    std::unique_ptr<NodeWatch> watch_;
    int ep_ = -1, sig_ = -1, waitTimer_ = -1, rumbleTimer_ = -1, chordTimer_ = -1, rescanTimer_ = -1;

    // External pads (controls.md 4).
    std::vector<std::unique_ptr<MirrorSlot>> mirrors_;  // index = the epoll tag's
    std::map<std::string, size_t> mirrorEvents_;        // eventN -> mirrors_ index
    std::map<std::string, int64_t> retryAt_;            // eventN -> when it may be mirrored again
    Players players_;
    std::string devicesToCapture_;

    // The hotkey layer (controls.md 6).
    Chords chords_;
    std::vector<ChordAction> actions_;
    int32_t summonSeq_ = 0;
    bool intercept_ = false;
};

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
    if (src.hide && opt_.hide && !s->hide()) {
        say("%s: can't hide: %s", s->path().c_str(), strerror(errno));
    }
    if (!add(s->fd(), tag(kSource, static_cast<uint32_t>(i)))) {
        say("%s: epoll: %s", n.event.c_str(), strerror(errno));
        return false;
    }
    if (opt_.verbose) say("%s -> %s", n.event.c_str(), src.id.c_str());
    (*taken)[i] = true;
    openEvents_[n.event] = i;
    open_[i] = std::move(s);
    if (merger_) {
        merger_->attachSource(i, open_[i]->caps());
        syncFrom(i);
    }
    return true;
}

void Daemon::scan() {
    std::vector<bool> taken(spec_.sources.size());
    for (size_t i = 0; i < open_.size(); ++i) taken[i] = open_[i] != nullptr;
    EvdevSource::Paths paths;
    paths.devInputDir = opt_.devInputDir;
    paths.privateDir = opt_.privateDir;
    const std::vector<std::string> capture = parseDeviceList(devicesToCapture_);
    for (const NodeEntry& n : listNodes(opt_.sysDir)) {
        if (openEvents_.count(n.event) || mirrorEvents_.count(n.event)) continue;
        // device.json's sources first, by a cheap match on the sysfs name.
        bool candidate = false;
        for (size_t i = 0; i < spec_.sources.size(); ++i) {
            if (!taken[i] && spec_.sources[i].match.name == n.name) candidate = true;
        }
        if (candidate && takeSource(n, paths, &taken)) continue;
        // Any other gamepad is an external pad (controls.md 4.1), decided from sysfs, so nothing
        // else (keyboards, the power key, padd's own devices, a port's uinput pad) is opened.
        Classified c = classifyNode(n.cls, capture);
        if (c.cls != NodeClass::External) {
            if (opt_.verbose && rejected_.insert(n.event + c.why).second) {
                say("%s (%s): not a pad padd takes: %s", n.event.c_str(), n.name.c_str(), c.why.c_str());
            }
            continue;
        }
        // Its mirror failed a moment ago: the rescan timer retries it.
        if (retryAt_.count(n.event)) continue;
        openMirror(n, paths);
    }
    if (!merger_) {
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
    m->player = players_.take();
    const int faceTag = faceTagForExternal(s->info());
    const int effects = s->caps().ffEffectsMax > 0 ? s->caps().ffEffectsMax : 16;
    m->sink = UinputSink::create(opt_.uinput, mirrorSetup(s->info(), s->caps(), m->player, faceTag, effects), &err);
    if (!m->sink) {
        say("%s (%s): can't create its mirror: %s; left to games unmirrored", n.event.c_str(), n.name.c_str(),
            err.c_str());
        players_.give(m->player);
        return;  // closing the node ends the grab
    }
    m->core.reset(new Mirror(s->caps(), faceTag));
    m->core->setKeyHook(hookFor(m->player));
    std::vector<OutEvent> none;  // nothing is held yet: no output
    m->core->setSwap(control_ && control_->swap(), &none);
    m->core->setIntercept(intercept_, &none);
    m->src = std::move(s);

    size_t i = 0;
    while (i < mirrors_.size() && mirrors_[i]) ++i;
    if (i == mirrors_.size()) mirrors_.emplace_back();
    if (!add(m->src->fd(), tag(kMirrorSource, static_cast<uint32_t>(i))) ||
        !add(m->sink->fd(), tag(kMirrorSink, static_cast<uint32_t>(i)))) {
        say("%s: epoll: %s", n.event.c_str(), strerror(errno));
        epoll_ctl(ep_, EPOLL_CTL_DEL, m->src->fd(), nullptr);
        players_.give(m->player);
        return;  // not hidden yet: closing the node ends the grab and leaves the pad to games
    }
    // Hidden only once the mirror stands and is read, so no failure above loses a pad to games.
    if (opt_.hide) {
        struct stat st;
        if (stat(m->src->path().c_str(), &st) == 0 && S_ISCHR(st.st_mode)) {
            m->node.mode = st.st_mode & 07777;
            m->node.uid = st.st_uid;
            m->node.gid = st.st_gid;
        }
        m->hidden = m->src->hide();
        if (!m->hidden) say("%s: can't hide: %s", m->src->path().c_str(), strerror(errno));
    }
    say("%s (%s, %04x:%04x): mirrored as player %d", n.event.c_str(), n.name.c_str(),
        static_cast<unsigned>(m->src->info().vendor & 0xffff),
        static_cast<unsigned>(m->src->info().product & 0xffff), m->player);
    mirrors_[i] = std::move(m);
    mirrorEvents_[n.event] = i;
    syncMirror(i);
    publishPlayers();
}

void Daemon::syncMirror(size_t i) {
    MirrorSlot& m = *mirrors_[i];
    std::set<uint16_t> keys;
    std::map<uint16_t, int32_t> abs;
    if (!m.src->currentState(&keys, &abs)) return;
    std::vector<OutEvent> evs;
    m.core->sync(keys, abs, &evs);
    emitMirror(i, evs);
}

void Daemon::emitMirror(size_t i, const std::vector<OutEvent>& evs) {
    if (evs.empty()) return;
    MirrorSlot& m = *mirrors_[i];
    if (!m.sink->write(evs, Dev::Pad)) say("%s's mirror: write: %s", m.event.c_str(), strerror(errno));
    if (tap_) tap_->send(evs, m.player);
}

void Daemon::closeMirror(size_t i, const char* why, bool restore) {
    MirrorSlot& m = *mirrors_[i];
    say("%s (player %d): %s", m.event.c_str(), m.player, why);
    const HiddenNode node = m.node;
    const bool putBack = restore && m.hidden;
    std::vector<OutEvent> evs;
    m.core->drop(&evs);  // the game sees every held button let go before the pad goes
    emitMirror(i, evs);
    chords_.controllerGone(m.player);
    epoll_ctl(ep_, EPOLL_CTL_DEL, m.src->fd(), nullptr);
    epoll_ctl(ep_, EPOLL_CTL_DEL, m.sink->fd(), nullptr);
    mirrorEvents_.erase(m.event);
    players_.give(m.player);
    mirrors_[i].reset();  // UI_DEV_DESTROY: the game sees the pad go; closing its node ends the grab
    rejected_.clear();
    publishPlayers();
    if (!restore) return;
    // The pad is still there: games get its node back at once (nothing rescans until the next
    // inotify wake otherwise), and padd mirrors it again after kRetryNs (the rescan timer; the
    // inotify wake the node's return makes skips it until then).
    if (putBack && !restoreNode(opt_.sysDir, opt_.devInputDir, node)) {
        say("%s: its node was not put back (gone, or mknod failed)", node.event.c_str());
    }
    retryAt_[node.event] = nowNs() + kRetryNs;
    armRescan();
}

void Daemon::armRescan() {
    int64_t next = -1;
    for (const auto& r : retryAt_) {
        if (next < 0 || r.second < next) next = r.second;
    }
    armTimer(rescanTimer_, next);
}

void Daemon::present(bool timedOut) {
    if (merger_) return;
    std::vector<std::optional<SourceCaps>> caps(spec_.sources.size());
    for (size_t i = 0; i < open_.size(); ++i) {
        if (open_[i]) caps[i] = open_[i]->caps();
        else if (timedOut && spec_.sources[i].required) say("%s: not found; the pad starts without it",
                                                              spec_.sources[i].id.c_str());
    }
    merger_.reset(new Merger(spec_, caps));
    merger_->setFaceTag(faceTagFor(spec_));
    merger_->setKeyHook(hookFor(Chords::kBuiltIn));
    std::string err;
    pad_ = UinputSink::create(opt_.uinput, padSetup(merger_->layout(), rumble_.maxEffects()), &err);
    if (!pad_) {
        say("can't create the pad: %s", err.c_str());
        exit(1);
    }
    add(pad_->fd(), tag(kPad));
    if (!merger_->layout().keysKeys.empty()) {
        keys_ = UinputSink::create(opt_.uinput, keysSetup(merger_->layout()), &err);
        if (!keys_) say("can't create the keyboard: %s", err.c_str());
    }
    armTimer(waitTimer_, 0);
    writeMappings();
    std::vector<OutEvent> evs;
    if (control_ && control_->intercept()) merger_->setIntercept(true, &evs);
    if (control_ && control_->swap()) merger_->setSwap(true, &evs);
    emit(evs);
    for (size_t i = 0; i < open_.size(); ++i) {
        if (open_[i]) syncFrom(static_cast<int>(i));
    }
    if (control_) control_->setReady(true);
    applyControl();  // the hotkey layer's settings, now that the pad's layout is known
    publishPlayers();
    say("%s ready", kPadName);
}

void Daemon::syncFrom(int i) {
    std::set<uint16_t> keys;
    std::map<uint16_t, int32_t> abs;
    if (!open_[i]->currentState(&keys, &abs)) return;
    std::vector<OutEvent> evs;
    merger_->syncSource(i, keys, abs, &evs);
    emit(evs);
}

void Daemon::closeSource(int i, const char* why) {
    say("%s: %s", spec_.sources[i].id.c_str(), why);
    epoll_ctl(ep_, EPOLL_CTL_DEL, open_[i]->fd(), nullptr);
    for (auto it = openEvents_.begin(); it != openEvents_.end();) {
        it = it->second == i ? openEvents_.erase(it) : std::next(it);
    }
    open_[i].reset();
    rejected_.clear();
    if (merger_) {
        std::vector<OutEvent> evs;
        merger_->dropSource(i, &evs);
        emit(evs);
    }
}

void Daemon::emit(const std::vector<OutEvent>& evs) {
    if (evs.empty()) return;
    if (pad_ && !pad_->write(evs, Dev::Pad)) say("pad write: %s", strerror(errno));
    if (keys_ && !keys_->write(evs, Dev::Keys)) say("keyboard write: %s", strerror(errno));
    if (tap_) tap_->send(evs, Players::kBuiltIn);
}

void Daemon::vibrate(const std::vector<VibCommand>& cmds) {
    int s = spec_.rumbleSource;
    for (const VibCommand& c : cmds) {
        if (s >= 0 && open_[s] && !open_[s]->rumble(c) && opt_.verbose) {
            say("%s: rumble: %s", spec_.sources[s].id.c_str(), strerror(errno));
        }
    }
    rearmRumble();
}

void Daemon::stopAllRumble() {
    std::vector<VibCommand> c;
    rumble_.stopAll(nowNs(), &c);
    vibrate(c);
    for (auto& m : mirrors_) {
        if (m) m->src->ffStopAll();
    }
}

bool Daemon::stickClicks() const {
    if (!merger_) return false;
    const std::set<uint16_t>& k = merger_->layout().padKeys;
    return k.count(BTN_THUMBL) && k.count(BTN_THUMBR);
}

// Every setting the controls follow, read again on any change (Control's fd).
void Daemon::applyControl() {
    if (!control_) return;
    const bool on = control_->intercept();
    const bool swap = control_->swap();
    chords_.setConfig(chordConfigFrom([this](const std::string& k) { return control_->get(k); }, spec_.hotkey,
                                      stickClicks()));
    chords_.setGameRunning(control_->gameRunning());
    chords_.setMenuShown(on);
    if (on != intercept_) {
        say("intercept %s", on ? "on" : "off");
        // The game is paused under the menu: its rumble would run on unattended (controls.md
        // P-38, question Q3).
        if (on) stopAllRumble();
        intercept_ = on;
    }
    if (merger_) {
        std::vector<OutEvent> out;
        merger_->setIntercept(on, &out);
        merger_->setSwap(swap, &out);
        emit(out);
    }
    for (size_t i = 0; i < mirrors_.size(); ++i) {
        if (!mirrors_[i]) continue;
        std::vector<OutEvent> out;
        mirrors_[i]->core->setIntercept(on, &out);
        mirrors_[i]->core->setSwap(swap, &out);
        emitMirror(i, out);
    }
    std::string devices = control_->get(kDevicesKey);
    if (devices != devicesToCapture_) {
        devicesToCapture_ = devices;
        if (merger_) scan();  // a pad newly named in Devices to Capture is taken now
    }
    runActions();
}

std::string Daemon::padIdentity(int player) const {
    // Android's bmap_dev form: vendor:product:descriptor:name (no descriptor on Linux).
    char ids[24];
    if (player == Players::kBuiltIn) {
        std::snprintf(ids, sizeof ids, "%04x:%04x", static_cast<unsigned>(kVendor),
                      static_cast<unsigned>(kPadProduct));
        return std::string(ids) + "::" + kPadName;
    }
    for (const auto& m : mirrors_) {
        if (!m || m->player != player) continue;
        const NodeInfo& n = m->src->info();
        std::snprintf(ids, sizeof ids, "%04x:%04x", static_cast<unsigned>(n.vendor & 0xffff),
                      static_cast<unsigned>(n.product & 0xffff));
        return std::string(ids) + "::" + n.name;
    }
    return "";
}

void Daemon::summon(const ChordAction& a) {
    const int player = a.controller == Chords::kBuiltIn ? Players::kBuiltIn : a.controller;
    say("summon %d (player %d)", a.summon, player);
    if (control_) {
        // Android's keys, so the overlay's overlayPoll reads them unchanged (overlay.md 4.2).
        if (a.summon == 3) control_->set("sys.gammaos.nano.bmap_dev", padIdentity(player).substr(0, 91));
        control_->set("sys.gammaos.nano.qs_summon", std::to_string(a.summon));
        control_->set("sys.gammaos.nano.show_overlay", "1");
    }
    if (tap_) tap_->sendSummon(player, a.summon, ++summonSeq_);
}

void Daemon::runActions() {
    std::vector<ChordAction> acts;
    acts.swap(actions_);
    for (const ChordAction& a : acts) {
        switch (a.kind) {
            case ChordAction::Kind::Summon:
                summon(a);
                break;
            case ChordAction::Kind::Hotkey:
                // The router (overlay.md 5.2) is not built yet: the chord is kept from the game and
                // logged.
                say("hotkey %s (controller %d): no router yet", a.hotkey.c_str(), a.controller);
                break;
            case ChordAction::Kind::Quit:
                // Until the stage's close exists, the session's quit-game (controls.md 6.3).
                say("quit (controller %d)", a.controller);
                if (control_) control_->set("sys.thimsy.session.request", "quit-game");
                break;
            case ChordAction::Kind::Emergency:
                // The 10 s hold: the pad goes back to the game whatever the menu does (overlay.md 5.3).
                say("emergency hold (controller %d): intercept off", a.controller);
                if (control_) control_->set(kInterceptKey, "");
                break;
        }
    }
    armTimer(chordTimer_, chords_.nextDeadlineNs());
}

void Daemon::publishPlayers(bool clear) {
    if (!control_) return;
    for (int n = 1; n <= kMaxPublishedPlayers; ++n) {
        std::string v;
        if (!clear && n == Players::kBuiltIn && pad_) {
            v = playerValue(eventNodeOf(opt_.sysDir, pad_->sysName()), kVendor, kPadProduct, kPadName);
        }
        for (const auto& m : mirrors_) {
            if (clear || !m || m->player != n) continue;
            const NodeInfo& info = m->src->info();
            v = playerValue(eventNodeOf(opt_.sysDir, m->sink->sysName()), info.vendor, info.product, info.name);
        }
        std::string key = std::string(kPlayerKeyPrefix) + std::to_string(n);
        if (control_->get(key) != v) control_->set(key, v);
    }
}

void Daemon::writeMappings() {
    thimsy::AtomicWriteOptions o;
    o.durable = false;  // tmpfs
    const std::string dir = opt_.inputDir;
    std::string err;
    if (!thimsy::makeDirs(dir + "/autoconfig/udev") ||
        !thimsy::writeFileAtomic(dir + "/" + kSdlMappingFile, sdlMapping(merger_->layout()), o, &err) ||
        !thimsy::writeFileAtomic(dir + "/" + kRetroarchAutoconfigFile, retroarchAutoconfig(merger_->layout()), o,
                                 &err)) {
        say("%s: can't write the pad's mappings: %s", dir.c_str(), err.empty() ? strerror(errno) : err.c_str());
    }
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
    if (ep_ < 0 || sig_ < 0 || waitTimer_ < 0 || rumbleTimer_ < 0 || chordTimer_ < 0 || rescanTimer_ < 0) {
        say("setup: %s", strerror(errno));
        return 1;
    }
    add(sig_, tag(kSignal));
    add(waitTimer_, tag(kWaitTimer));
    add(rumbleTimer_, tag(kRumbleTimer));
    add(chordTimer_, tag(kChordTimer));
    add(rescanTimer_, tag(kRescanTimer));

    std::string err;
    control_ = Control::create(thimsy::ConfigStore::defaultRoots(), nullptr, &err);
    if (control_) {
        add(control_->fd(), tag(kControl));
        devicesToCapture_ = control_->get(kDevicesKey);
    } else {
        say("no config store (%s): intercept, ABXY Swap and the hotkeys are unavailable", err.c_str());
    }
    tap_ = TapServer::create(opt_.tapPath, &err);
    if (tap_) add(tap_->listenFd(), tag(kTapListen));
    else say("no intercept tap: %s", err.c_str());
    watch_ = NodeWatch::create(opt_.devInputDir);
    if (watch_) add(watch_->fd(), tag(kWatch));
    else say("%s: can't watch: hotplug is off", opt_.devInputDir.c_str());

    armTimer(waitTimer_, nowNs() + static_cast<int64_t>(opt_.waitMs) * 1000000);
    scan();

    bool running = true;
    while (running) {
        struct epoll_event evs[16];
        int n = epoll_wait(ep_, evs, 16, -1);
        if (n < 0) {
            if (errno == EINTR) continue;
            say("epoll_wait: %s", strerror(errno));
            break;
        }
        for (int k = 0; k < n; ++k) {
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
                    chords_.tick(nowNs(), &actions_);
                    runActions();
                    break;
                case kRescanTimer: {
                    while (read(rescanTimer_, &ticks, sizeof ticks) > 0) {
                    }
                    const int64_t now = nowNs();
                    for (auto it = retryAt_.begin(); it != retryAt_.end();) {
                        it = it->second <= now ? retryAt_.erase(it) : std::next(it);
                    }
                    scan();
                    armRescan();
                    break;
                }
                case kWatch:
                    if (watch_->drain()) scan();
                    break;
                case kControl:
                    control_->drain();
                    applyControl();
                    break;
                case kTapListen:
                    tap_->acceptClients();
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
                    if (merger_) {
                        std::vector<OutEvent> out;
                        for (const SourceEvent& e : in) {
                            merger_->process(e, &out);
                            if (merger_->needsSync(i)) {
                                emit(out);
                                out.clear();
                                syncFrom(i);
                            }
                        }
                        emit(out);
                    }
                    if (r == EvdevSource::Read::Gone) closeSource(i, "gone");
                    else if (r == EvdevSource::Read::Error) closeSource(i, strerror(readErr));
                    runActions();
                    break;
                }
                case kMirrorSource: {
                    size_t i = idx;
                    if (i >= mirrors_.size() || !mirrors_[i]) break;
                    MirrorSlot& m = *mirrors_[i];
                    std::vector<SourceEvent> in;
                    EvdevSource::Read r = m.src->readEvents(0, &in);
                    int readErr = errno;
                    std::vector<OutEvent> out;
                    for (const SourceEvent& e : in) {
                        m.core->process(e, &out);
                        if (m.core->needsSync()) {
                            emitMirror(i, out);
                            out.clear();
                            syncMirror(i);
                        }
                    }
                    emitMirror(i, out);
                    if (r == EvdevSource::Read::Gone) closeMirror(i, "gone");
                    else if (r == EvdevSource::Read::Error) closeMirror(i, strerror(readErr), true);
                    runActions();
                    break;
                }
                case kMirrorSink: {
                    size_t i = idx;
                    if (i >= mirrors_.size() || !mirrors_[i]) break;
                    if (!mirrors_[i]->sink->handleRequests(mirrors_[i].get())) {
                        say("%s's mirror: uinput read: %s", mirrors_[i]->event.c_str(), strerror(errno));
                    }
                    break;
                }
            }
        }
    }

    std::vector<VibCommand> c;
    rumble_.stopAll(nowNs(), &c);
    vibrate(c);
    publishPlayers(true);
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
    return 0;
}

void usage() {
    fprintf(stderr,
            "usage: thimsy-padd [--device FILE] [--wait-ms N] [--no-hide] [--verbose]\n"
            "       thimsy-padd --check [--device FILE]\n"
            "  --device FILE   device.json (default $THIMSY_DEVICE_JSON or /usr/share/thimsy/device.json)\n"
            "  --wait-ms N     how long to wait for required sources before starting without them\n"
            "  --sys DIR, --dev-input DIR, --uinput PATH, --tap PATH, --input-dir DIR   for tests\n");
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
