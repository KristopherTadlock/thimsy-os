"""gammapad's rumble once its chosen Vibration Device is gone: as with Auto, not to a node that is no more, and to
that device again when it is back. The same while it is another player's pad. The real ForceFeedback.cpp runs over
fake nodes."""
from tests import util
from tests.unit import test_dual_screen as dual
from tests.unit import test_padmerge56_fix_r6_native as r6
from tests.unit import test_screen_arrangement as arrangement
from tests.unit.test_gammapad import HEADERS, PLANNER, texts_or_skip

RUMBLE = r'''
#include "ForceFeedback.h"
#include "GamepadManager.h"
#include <android-base/logging.h>
#include <android-base/properties.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace gammapad {
static std::map<std::string, std::string> gFiles;   // the nodes in /dev/input and their names
static std::map<int, std::string> gOpen;
static int gNextFd = 500000;                        // never a real descriptor
static std::vector<std::string> gPlayed;            // where an effect was started, by name
static std::map<int, std::string> gPads;            // the captured pads' descriptors
static int gMotor = 0;                              // rumble sent to the handheld's motor

static int open(const char* path, int) {
    const auto it = gFiles.find(path);
    if (it == gFiles.end()) return -1;
    gOpen[++gNextFd] = it->second;
    return gNextFd;
}
static int close(int fd) { return gOpen.erase(fd) ? 0 : -1; }
static int ioctl(int fd, unsigned long request, void* out) {
    const int nr = static_cast<int>(_IOC_NR(request));
    if (_IOC_TYPE(request) == 'U') {
        if (nr == 200) {   // UI_BEGIN_FF_UPLOAD
            struct ff_effect& effect = static_cast<struct uinput_ff_upload*>(out)->effect;
            effect.type = FF_RUMBLE;
            effect.id = 0;
            effect.u.rumble.strong_magnitude = 0xffff;
            effect.u.rumble.weak_magnitude = 0xffff;
            effect.replay.length = 500;
        }
        return 0;
    }
    if (nr == 0x06) std::strcpy(static_cast<char*>(out), gOpen[fd].c_str());                // EVIOCGNAME
    if (nr == 0x20 + EV_FF) static_cast<uint8_t*>(out)[FF_RUMBLE / 8] |= 1 << (FF_RUMBLE % 8);   // EVIOCGBIT
    if (nr == 0x80 && static_cast<struct ff_effect*>(out)->id < 0) static_cast<struct ff_effect*>(out)->id = 3;
    return 0;
}
static int ioctl(int, unsigned long, int) { return 0; }   // EVIOCRMFF
static ssize_t write(int fd, const struct input_event* ev, size_t size) {
    if (ev->type == EV_FF && ev->value != 0) gPlayed.push_back(gPads.count(fd) ? gPads[fd] : gOpen[fd]);
    return static_cast<ssize_t>(size);
}
static int socket(int, int, int) { return ++gNextFd; }
static int connect(int, struct sockaddr*, socklen_t) { return 0; }
// MSG_NOSIGNAL is an enum in glibc, so libc's own send() is found too: this one has to fit better.
static ssize_t send(int, const void* data, size_t size, decltype(MSG_NOSIGNAL)) {
    if (size == sizeof(VibrationMessage)) {
        VibrationMessage msg;
        std::memcpy(&msg, data, sizeof(msg));
        if (msg.duration != 0) ++gMotor;
    }
    return static_cast<ssize_t>(size);
}
}  // namespace gammapad

#include "ForceFeedback.cpp"

using namespace gammapad;
static int failed = 0;
#define EXPECT(c) do { if (!(c)) { ++failed; std::printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)

struct Rumble {
    ForceFeedback ff;
    std::unordered_map<int, PhysicalDevice> devices;
    explicit Rumble(const char* vibrationDevice) {
        gFiles = {{"/dev/input/event3", "sc27xx:vibrator"}, {"/dev/input/event5", "retrogame_joypad"}};
        gPlayed.clear();
        gPads.clear();
        gMotor = 0;
        android::base::SetProperty("persist.gammaos.gamepad.ff_vibrate_device", vibrationDevice);
    }
    void grab(int fd, const char* name, const char* path, bool hasFF = true) {   // captured, its node hidden
        PhysicalDevice dev;
        dev.fd = fd;
        dev.name = name;
        dev.path = path;
        dev.hasFF = hasFF;
        dev.pad = true;
        dev.builtIn = std::string(name) == "retrogame_joypad";
        dev.nodeHidden = true;
        devices[fd] = dev;
        gPads[fd] = name;
        gFiles.erase(path);
    }
    void unplug(int fd) {   // releaseDevice
        ff.cancelDevice(fd, devices[fd]);
        devices.erase(fd);
    }
    void press(int fd) { ff.setLastPad(fd, devices[fd]); }
    std::string play(int otherPlayers = -1) {   // where a game's rumble on player 1 goes ("": to no input device)
        std::set<int> fds;
        for (const auto& [fd, dev] : devices) if (fd != otherPlayers) fds.insert(fd);
        ff.setCurrentSlot(1, /*playAll=*/false, fds);
        ff.handleUpload(1, devices, 0);
        gPlayed.clear();
        struct input_event ev = {};
        ev.type = EV_FF;
        ev.code = 0;
        ev.value = 1;
        ff.handlePlayStop(ev, devices);
        return gPlayed.empty() ? "" : gPlayed.back();
    }
};

static void theChosenControllerIsUnplugged() {
    Rumble r("Pad A");
    gFiles["/dev/input/event7"] = "Pad A";
    r.ff.loadConfig();
    r.grab(10, "retrogame_joypad", "/dev/input/event5", false);
    r.grab(11, "Pad A", "/dev/input/event7");
    r.press(10);
    EXPECT(r.play() == "Pad A");
    r.unplug(11);
    r.grab(12, "Pad B", "/dev/input/event8");
    r.press(12);
    EXPECT(r.play() == "Pad B" && gMotor == 0);   // as with Auto; it went to the handheld's motor
    gFiles["/dev/input/event7"] = "Pad A";        // back again
    r.ff.nodeAdded("/dev/input/event7");
    r.grab(13, "Pad A", "/dev/input/event7");
    EXPECT(r.play() == "Pad A");
    r.unplug(13);
    EXPECT(r.play() == "Pad B" && gMotor == 0);
}

static void theChosenControllerIsAnotherPlayers() {
    for (const bool atBoot : {true, false}) {   // there at boot, or connected later
        Rumble r("Pad A");
        if (atBoot) gFiles["/dev/input/event7"] = "Pad A";
        r.ff.loadConfig();
        r.grab(12, "Pad B", "/dev/input/event8");
        gFiles["/dev/input/event7"] = "Pad A";
        r.ff.nodeAdded("/dev/input/event7");
        r.grab(13, "Pad A", "/dev/input/event7");
        r.press(12);
        EXPECT(r.play(/*otherPlayers=*/13) == "Pad B" && gMotor == 0);   // its node is hidden: nothing to open
        EXPECT(r.play() == "Pad A");                                    // player 1's too now
    }
}

static void theHandheldsMotorIsNotLostWithAController() {
    Rumble r("sc27xx:vibrator");
    r.ff.loadConfig();
    r.grab(11, "Pad A", "/dev/input/event7");
    r.press(11);
    EXPECT(r.play() == "sc27xx:vibrator");
    r.unplug(11);
    r.ff.nodeRemoved("/dev/input/event9");
    EXPECT(r.play() == "sc27xx:vibrator");
}

static void aDeviceGammapadDoesNotHold() {   // found by name or by path; its node is deleted, then made again
    for (const char* setting : {"Buzzer", "/dev/input/event7"}) {
        Rumble r(setting);
        gFiles["/dev/input/event7"] = "Buzzer";
        r.ff.loadConfig();
        r.grab(12, "Pad B", "/dev/input/event8");
        r.press(12);
        EXPECT(r.play() == "Buzzer");
        gFiles.erase("/dev/input/event7");
        r.ff.nodeRemoved("/dev/input/event7");
        EXPECT(r.play() == "Pad B");
        gFiles["/dev/input/event9"] = "Another";
        r.ff.nodeAdded("/dev/input/event9");
        EXPECT(r.play() == "Pad B" && gMotor == 0);
        gFiles["/dev/input/event7"] = "Buzzer";
        r.ff.nodeAdded("/dev/input/event7");
        EXPECT(r.play() == "Buzzer");
    }
}

int main() {
    theChosenControllerIsUnplugged();
    theChosenControllerIsAnotherPlayers();
    theHandheldsMotorIsNotLostWithAController();
    aDeviceGammapadDoesNotHold();
    std::printf("done, %d failed\n", failed);
    return failed ? 1 : 0;
}
'''


class Rumble(r6.HostCase):
    def test_a_vibration_device_that_is_gone_is_auto(self):
        rels = HEADERS + ("ForceFeedback.cpp",)
        files = dict(zip(rels, texts_or_skip(self, rels)))
        files["NanoPadMerge.h"] = arrangement.new_file(util.thimsy_patch(text=True), PLANNER)
        files["rumble.cpp"] = RUMBLE
        self.run_program(files, ["rumble.cpp"], ["-Wno-extra", "-Wno-unused-result"])


class Wiring(dual.Sections):
    def test_the_manager_tells_of_nodes(self):
        """handleInotifyEvent waits for a real node. A device that is back is looked for before the grab hides it."""
        left = self.left("frameworks/native/services/gammapad/GamepadManager.cpp")
        self.assertEqual(2, left.count("usleep(HOTPLUG_SETTLE_MS * 1000);\n                    "
                                       "mForceFeedback->nodeAdded(path);\n                    if (grabDevice(path)) {"))
        self.assertIn("if (!tracked) mForceFeedback->nodeRemoved(path);", left)
