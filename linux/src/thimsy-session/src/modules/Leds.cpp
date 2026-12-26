// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Leds module (Leds.h).
#include "modules/Leds.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "io/Sysfs.h"

namespace thimsy {
namespace session {

namespace {

using leds::Frame;
using leds::Rgb;

constexpr int kTimerTick = 1;
// A zone's LED count in a serial block, as the schema allows.
constexpr int kMaxZoneLeds = 64;
// An LED class node's max_brightness when it cannot be read.
constexpr int kDefaultMax = 255;

bool isSysPath(const std::string& p) {
    return p.compare(0, 5, "/sys/") == 0 && p.find("..") == std::string::npos;
}

bool isDevPath(const std::string& p) {
    return p.compare(0, 5, "/dev/") == 0 && p.size() > 5 && p.find("..") == std::string::npos;
}

bool bytesOf(const json::Value& v, std::vector<uint8_t>* out) {
    out->clear();
    if (v.isNull()) return true;
    if (!v.isArray()) return false;
    for (const json::Value& b : v.elements()) {
        if (!b.isInt() || b.asInt() < 0 || b.asInt() > 255) return false;
        out->push_back(static_cast<uint8_t>(b.asInt()));
    }
    return true;
}

speed_t baudConstant(int baud) {
    switch (baud) {
        case 9600: return B9600;
        case 19200: return B19200;
        case 38400: return B38400;
        case 57600: return B57600;
        case 115200: return B115200;
        case 230400: return B230400;
        case 460800: return B460800;
        case 921600: return B921600;
        case 1000000: return B1000000;
        case 1500000: return B1500000;
        default: return B0;
    }
}

uint8_t channel(const Rgb& c, int ch) {
    return ch == 0 ? c.r : ch == 1 ? c.g : ch == 2 ? c.b : 0;
}

// 0-255 onto 0-max, rounded.
int onto(int v, int max) {
    return (v * max + 127) / 255;
}

class LedsModule : public Module {
 public:
    const char* name() const override { return "Leds"; }

    void declare(Declarations& d) override {
        d.verb("leds:");
        // The RGB keys one by one (not the persist.gammaos.rgb. prefix, which would also bring back
        // the module's own effect<N>.supported writes).
        for (const char* k : {leds::kKeyEnable, leds::kKeyEffect, leds::kKeySpeed, leds::kKeyLedBrightness,
                              leds::kKeyMinLed, leds::kKeyScale, leds::kKeySplit, leds::kKeyColorSplit,
                              leds::kKeyLeft, leds::kKeyRight, leds::kKeyFade, leds::kKeyFadeFps,
                              leds::kKeyFollowFps}) {
            d.watch(k);
        }
        d.watch(leds::kKeyPrimary)
            .watch(leds::kKeyPrimaryCustom)
            .watch(leds::kKeyControl)
            .watch(leds::kKeyStartSelectLed)
            .watch(leds::kKeyPanelBrightness)
            .watch(leds::kKeyPowerState)
            .watch(leds::kKeyFollow)
            .watch(leds::kKeyStartSelect)
            // After the backlight goes off, before the suspend; after the backlight comes back.
            .sleepStep(SleepPhase::PreSuspend, sleeprank::kBacklight, "leds-off")
            .sleepStep(SleepPhase::PostWake, sleeprank::kWakeBacklight, "leds-on");
    }

    bool start(Context& ctx) override {
        std::string why;
        if (!parseLedDevice(ctx.device()["leds"], &dev_, &why)) {
            ctx.log("no RGB LEDs to drive: " + why);
            return false;
        }
        readHardware(ctx);
        markEffects(ctx);
        settings_ = leds::readSettings([&ctx](const std::string& k) { return ctx.store().get(k); });
        follow_ = leds::parseFollow(ctx.store().get(leds::kKeyFollow));
        screenOn_ = ctx.store().get(leds::kKeyPowerState) != "sleeping";
        startSelect_ = ctx.store().get(leds::kKeyStartSelect) == "1";
        effectKey_ = effectKey();
        effectStart_ = ctx.now();
        shown_ = leds::blank(dev_.layout);
        base_ = shown_;
        written_ = false;
        ctx.log(std::to_string(dev_.layout.total()) + " LEDs in " + std::to_string(dev_.layout.zoneNames.size()) +
                " zone(s), " + backendName());
        apply(ctx, false);
        return true;
    }

    void stop(Context& ctx) override {
        ctx.cancelTimer(kTimerTick);
        flashing_ = false;
        fade_.stop();
        output(ctx, leds::blank(dev_.layout));
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }

    std::string onRequest(Context& ctx, const Request& r) override {
        if (r.arg == "flash") {
            startFlash(ctx);
            return "ok";
        }
        if (r.arg == "refresh") {
            settings_ = leds::readSettings([&ctx](const std::string& k) { return ctx.store().get(k); });
            follow_ = leds::parseFollow(ctx.store().get(leds::kKeyFollow));
            written_ = false;   // write every LED again
            apply(ctx, false);
            return "ok";
        }
        return "error:unknown leds request '" + r.arg + "'";
    }

    void onKeyChanged(Context& ctx, const std::string& key, const std::string& value) override {
        if (key == leds::kKeyStartSelect) {
            const bool down = value == "1";
            if (down && !startSelect_ && settings_.startSelectLed && screenOn_ && !asleep_) startFlash(ctx);
            startSelect_ = down;
            return;
        }
        if (key == leds::kKeyPowerState) {
            // A wake kept dark also ends in "awake", with the screen still off.
            screenOn_ = value != "sleeping" && !ctx.screenKeptOff();
            apply(ctx, false);
            return;
        }
        if (key == leds::kKeyFollow) {
            follow_ = leds::parseFollow(value);
            if (settings_.mode == leds::Mode::Follow && leds::lit(settings_)) apply(ctx, true);
            return;
        }
        // The effect<N>.supported keys are the module's own writes (markEffects).
        if (key.size() > 10 && key.compare(key.size() - 10, 10, ".supported") == 0) return;
        settings_ = leds::readSettings([&ctx](const std::string& k) { return ctx.store().get(k); });
        apply(ctx, true);
    }

    void onTimer(Context& ctx, int id) override {
        if (id != kTimerTick) return;
        render(ctx);
        schedule(ctx);
    }

    void onSleepStep(Context& ctx, SleepPhase phase, const std::string& /*id*/) override {
        if (phase == SleepPhase::PreSuspend) {
            asleep_ = true;
            flashing_ = false;
            fade_.stop();
            ctx.cancelTimer(kTimerTick);
            base_ = leds::blank(dev_.layout);
            output(ctx, base_);   // a few sysfs writes or one UART frame: well under a second
            return;
        }
        // The wake: the screen is coming back (sys.thimsy.power.state turns "awake" after this
        // step, and the module would not hear of it as a change: the value it last saw is "awake").
        // Not when PlugWake keeps this wake dark (a charger pulled or put back): the device sleeps
        // again, and the next wake step or "awake" with the screen lit turns the LEDs on.
        asleep_ = false;
        screenOn_ = !ctx.screenKeptOff();
        written_ = false;
        apply(ctx, false);
    }

 private:
    std::string backendName() const {
        switch (dev_.backend) {
            case LedDevice::Backend::Multicolor: return "multicolor";
            case LedDevice::Backend::RgbNodes: return "rgb-nodes";
            case LedDevice::Backend::Serial: return "serial " + dev_.serial.device;
            default: return "none";
        }
    }

    // The effect and its speed: a change restarts the effect's cycle; any other change keeps it.
    std::string effectKey() const {
        return std::to_string(static_cast<int>(settings_.mode)) + ":" + std::to_string(settings_.effect) + ":" +
               std::to_string(settings_.speed);
    }

    // The nodes' max_brightness and multi_index, read once (device facts).
    void readHardware(Context& ctx) {
        const std::vector<int> fallback = channelOrder(dev_.colorOrder);
        auto maxOf = [&ctx](const std::string& node) {
            std::string text;
            int64_t v = 0;
            if (ctx.sysfs().readLine(node + "/max_brightness", &text) && parseInt64(text, &v) && v > 0) {
                return static_cast<int>(std::min<int64_t>(v, 1 << 20));
            }
            return kDefaultMax;
        };
        if (!dev_.power.empty()) powerMax_ = maxOf(dev_.power);
        if (dev_.backend == LedDevice::Backend::Multicolor) {
            for (const std::string& node : dev_.nodes) {
                nodeMax_.push_back(maxOf(node));
                std::string text;
                std::vector<int> order;
                if (ctx.sysfs().readLine(node + "/multi_index", &text)) order = parseMultiIndex(text);
                if (order.empty()) order = fallback;
                multiIndex_.push_back(order);
            }
            nodeOn_.assign(dev_.nodes.size(), false);
        } else if (dev_.backend == LedDevice::Backend::RgbNodes) {
            for (const LedDevice::RgbNode& n : dev_.rgbNodes) {
                rgbMax_.push_back({maxOf(n.red), maxOf(n.green), maxOf(n.blue)});
            }
        }
    }

    // Nano's Effect chooser offers effect N only while persist.gammaos.rgb.effect<N>.supported is
    // "1". Written only when it differs: a persist write is a durable file replace.
    void markEffects(Context& ctx) {
        const unsigned bits = leds::effectsSupported(dev_.layout);
        for (int n = 1; n <= leds::kEffectCount; ++n) {
            const std::string key = leds::effectSupportedKey(n);
            const std::string want = (bits & (1u << n)) ? "1" : "0";
            if (ctx.store().get(key) != want) ctx.store().set(key, want);
        }
    }

    void startFlash(Context& ctx) {
        flashing_ = true;
        flashStart_ = ctx.now();
        render(ctx);
        schedule(ctx);
    }

    // The settings, the follow colour or the screen changed: what to show from now on.
    void apply(Context& ctx, bool mayFade) {
        const Ms now = ctx.now();
        if (!screenOn_ || asleep_) {
            flashing_ = false;
            fade_.stop();
            base_ = leds::blank(dev_.layout);
            output(ctx, base_);
            ctx.cancelTimer(kTimerTick);
            return;
        }
        const std::string key = effectKey();
        if (key != effectKey_) {
            effectKey_ = key;
            effectStart_ = now;
        }
        if (leds::animated(settings_)) {
            fade_.stop();
        } else {
            const Frame target = leds::steadyFrame(settings_, dev_.layout, follow_);
            // The next fade starts from where this one stands now, not from the last tick's frame.
            // Follow Screen's samples can come faster than the tick (Sampling FPS over 25, or over
            // Fade FPS), and each puts the tick off: the LEDs would stay at the first frame for as
            // long as the picture moves.
            if (fade_.started()) base_ = fade_.at(now);
            fade_.start(base_, target, now, mayFade ? leds::fadeLengthMs(settings_) : 0);
        }
        render(ctx);
        schedule(ctx);
    }

    // Writes what the LEDs show at this moment.
    void render(Context& ctx) {
        const Ms now = ctx.now();
        if (!screenOn_ || asleep_) {
            base_ = leds::blank(dev_.layout);
        } else if (leds::animated(settings_)) {
            base_ = leds::effectFrame(settings_, dev_.layout, now - effectStart_);
        } else {
            base_ = fade_.at(now);
        }
        if (flashing_ && now - flashStart_ >= leds::kFlashTotalMs) flashing_ = false;
        if (flashing_) {
            output(ctx, leds::flashOn(now - flashStart_) ? leds::flashFrame(dev_.layout) : leds::blank(dev_.layout));
            return;
        }
        output(ctx, base_);
    }

    // The next tick, only while something moves.
    void schedule(Context& ctx) {
        const Ms now = ctx.now();
        const bool awake = screenOn_ && !asleep_;
        Ms step = kNever;
        if (flashing_) step = std::min(step, leds::kTickMs);
        if (awake && leds::animated(settings_)) step = std::min(step, leds::kTickMs);
        if (awake && fade_.active(now)) step = std::min(step, leds::fadeStepMs(settings_));
        if (step == kNever) {
            ctx.cancelTimer(kTimerTick);
        } else {
            ctx.setTimer(kTimerTick, now + step);
        }
    }

    // ---- The hardware --------------------------------------------------------------------------

    void writeError(Context& ctx, const std::string& what, const std::string& err) {
        if (failed_.insert(what).second) ctx.log("cannot write " + what + ": " + err);
    }

    void sysfsWrite(Context& ctx, const std::string& path, const std::string& value) {
        std::string err;
        if (!ctx.sysfs().write(path, value, &err)) writeError(ctx, path, err);
    }

    void setPower(Context& ctx, bool on) {
        if (dev_.power.empty() || (powerKnown_ && on == powered_)) return;
        sysfsWrite(ctx, dev_.power + "/brightness", on ? std::to_string(powerMax_) : "0");
        powered_ = on;
        powerKnown_ = true;
    }

    void output(Context& ctx, const Frame& frame) {
        if (frame.size() != static_cast<size_t>(dev_.layout.total())) return;
        if (written_ && frame == shown_) return;
        bool anyLit = false;
        for (const Rgb& c : frame) anyLit = anyLit || !c.black();
        if (anyLit) setPower(ctx, true);
        bool ok = true;
        switch (dev_.backend) {
            case LedDevice::Backend::Multicolor: writeMulticolor(ctx, frame); break;
            case LedDevice::Backend::RgbNodes: writeRgbNodes(ctx, frame); break;
            case LedDevice::Backend::Serial: ok = writeSerial(ctx, frame); break;
            default: break;
        }
        if (!anyLit) setPower(ctx, false);
        shown_ = frame;
        // A frame the UART did not take is sent whole with the next change (or the next refresh).
        written_ = ok;
    }

    void writeMulticolor(Context& ctx, const Frame& frame) {
        for (size_t i = 0; i < frame.size() && i < dev_.nodes.size(); ++i) {
            if (written_ && i < shown_.size() && frame[i] == shown_[i]) continue;
            const std::string& node = dev_.nodes[i];
            const int max = nodeMax_[i];
            if (frame[i].black()) {
                if (!written_ || nodeOn_[i]) sysfsWrite(ctx, node + "/brightness", "0");
                nodeOn_[i] = false;
                continue;
            }
            // The kernel scales each intensity by brightness / max_brightness: brightness stays at
            // max while lit, the colour goes into the intensities (written first, so a node turned on
            // shows the new colour at once).
            std::string intensities;
            for (int ch : multiIndex_[i]) {
                if (!intensities.empty()) intensities += ' ';
                intensities += std::to_string(ch < 0 ? 0 : onto(channel(frame[i], ch), max));
            }
            sysfsWrite(ctx, node + "/multi_intensity", intensities);
            if (!written_ || !nodeOn_[i]) sysfsWrite(ctx, node + "/brightness", std::to_string(max));
            nodeOn_[i] = true;
        }
    }

    void writeRgbNodes(Context& ctx, const Frame& frame) {
        for (size_t i = 0; i < frame.size() && i < dev_.rgbNodes.size(); ++i) {
            const LedDevice::RgbNode& n = dev_.rgbNodes[i];
            const std::array<int, 3>& max = rgbMax_[i];
            const std::string* paths[3] = {&n.red, &n.green, &n.blue};
            for (int ch = 0; ch < 3; ++ch) {
                const uint8_t v = channel(frame[i], ch);
                if (written_ && i < shown_.size() && channel(shown_[i], ch) == v) continue;
                sysfsWrite(ctx, *paths[ch] + "/brightness", std::to_string(onto(v, max[static_cast<size_t>(ch)])));
            }
        }
    }

    bool openSerial(Context& ctx) {
        if (fd_ >= 0) return true;
        const std::string path = ctx.path(dev_.serial.device);
        fd_ = ::open(path.c_str(), O_WRONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
        if (fd_ < 0) {
            writeError(ctx, dev_.serial.device, strerror(errno));
            return false;
        }
        // A regular file stands in for the UART under --fake-hw: it gets the frames as they are.
        if (isatty(fd_)) {
            struct termios t;
            if (tcgetattr(fd_, &t) == 0) {
                cfmakeraw(&t);
                const speed_t sp = baudConstant(dev_.serial.baud);
                cfsetispeed(&t, sp);
                cfsetospeed(&t, sp);
                t.c_cflag |= CLOCAL;
                t.c_cflag &= ~static_cast<tcflag_t>(CRTSCTS);
                if (tcsetattr(fd_, TCSANOW, &t) != 0) writeError(ctx, dev_.serial.device + " (termios)", strerror(errno));
            }
        }
        return true;
    }

    // False when the frame did not go out whole.
    bool writeSerial(Context& ctx, const Frame& frame) {
        if (!openSerial(ctx)) return false;
        const std::vector<uint8_t> bytes = encodeSerialFrame(dev_.serial, dev_.colorOrder, frame);
        size_t done = 0;
        while (done < bytes.size()) {
            const ssize_t n = ::write(fd_, bytes.data() + done, bytes.size() - done);
            if (n > 0) {
                done += static_cast<size_t>(n);
                continue;
            }
            const int e = n < 0 ? errno : 0;
            if (e == EINTR) continue;
            // A full UART buffer (EAGAIN) drops the rest of this frame: the next change sends a whole
            // one. The module never waits on the UART.
            writeError(ctx, dev_.serial.device, e != 0 ? std::string(strerror(e)) : std::string("short write"));
            if (e != 0 && e != EAGAIN && e != EWOULDBLOCK) {
                ::close(fd_);
                fd_ = -1;
            }
            return false;
        }
        return true;
    }

    LedDevice dev_;
    leds::Settings settings_;
    leds::FollowColours follow_;
    bool screenOn_ = true;
    bool asleep_ = false;          // between the pre-suspend and the post-wake steps
    bool startSelect_ = false;     // sys.thimsy.padd.startselect as last seen
    std::string effectKey_;
    Ms effectStart_ = 0;
    leds::Fade fade_;
    bool flashing_ = false;
    Ms flashStart_ = 0;
    Frame base_;                   // what the settings show now, flash aside (a fade starts from it)
    Frame shown_;                  // what the LEDs were last given
    bool written_ = false;         // shown_ is on the LEDs (false: write every LED next time)
    std::vector<int> nodeMax_;
    std::vector<std::vector<int>> multiIndex_;
    std::vector<bool> nodeOn_;
    std::vector<std::array<int, 3>> rgbMax_;
    int powerMax_ = kDefaultMax;
    bool powered_ = false;
    bool powerKnown_ = false;
    int fd_ = -1;
    std::set<std::string> failed_;   // what was already logged as unwritable
};

}  // namespace

// ---- device.json -------------------------------------------------------------------------------

std::vector<int> channelOrder(const std::string& colorOrder) {
    if (colorOrder.size() != 3) return {};
    std::vector<int> out;
    for (char c : colorOrder) {
        const int ch = c == 'r' ? 0 : c == 'g' ? 1 : c == 'b' ? 2 : -1;
        if (ch < 0 || std::find(out.begin(), out.end(), ch) != out.end()) return {};
        out.push_back(ch);
    }
    return out;
}

std::vector<int> parseMultiIndex(const std::string& text) {
    std::vector<int> out;
    size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '\n' || text[i] == '\r')) ++i;
        size_t j = i;
        while (j < text.size() && !(text[j] == ' ' || text[j] == '\t' || text[j] == '\n' || text[j] == '\r')) ++j;
        if (j > i) {
            const std::string word = text.substr(i, j - i);
            out.push_back(word == "red" ? 0 : word == "green" ? 1 : word == "blue" ? 2 : -1);
        }
        i = j;
    }
    return out;
}

bool parseLedDevice(const json::Value& v, LedDevice* out, std::string* why) {
    *out = LedDevice();
    auto fail = [why](const std::string& w) {
        if (why) *why = w;
        return false;
    };
    if (v.isNull()) return fail("device.json has no leds block");
    if (v.isArray()) return fail("device.json's leds lists plain LEDs, not an RGB block");
    if (!v.isObject()) return fail("device.json's leds is not an object");
    const std::string backend = v["backend"].asString("");
    if (backend == "pending") {
        out->backend = LedDevice::Backend::Pending;
        return fail("the leds block is pending: its control facts wait for Phase 0 (TODO.md, RGB-LED)");
    }
    if (backend == "multicolor") {
        out->backend = LedDevice::Backend::Multicolor;
    } else if (backend == "rgb-nodes") {
        out->backend = LedDevice::Backend::RgbNodes;
    } else if (backend == "serial") {
        out->backend = LedDevice::Backend::Serial;
    } else {
        return fail("leds.backend '" + backend + "' is not multicolor, rgb-nodes, serial or pending");
    }
    if (!v["power"].isNull()) {
        out->power = v["power"].asString("");
        if (!isSysPath(out->power)) return fail("leds.power is not a /sys path");
    }
    if (!v["color_order"].isNull()) {
        out->colorOrder = v["color_order"].asString("");
        if (channelOrder(out->colorOrder).empty()) return fail("leds.color_order is not an order of r, g and b");
    }
    const json::Value& zones = v["zones"];
    if (!zones.isArray() || zones.size() == 0 || zones.size() > 2) return fail("leds.zones needs one or two zones");
    for (const json::Value& z : zones.elements()) {
        const std::string name = z["name"].asString("");
        if (name != "all" && name != "left" && name != "right") return fail("a leds zone is not all, left or right");
        if (out->layout.zone(name) >= 0) return fail("two leds zones named " + name);
        int count = 0;
        if (out->backend == LedDevice::Backend::Multicolor) {
            const json::Value& nodes = z["nodes"];
            if (!nodes.isArray() || nodes.size() == 0) return fail("leds zone " + name + " has no nodes");
            for (const json::Value& n : nodes.elements()) {
                const std::string p = n.asString("");
                if (!isSysPath(p)) return fail("a leds node is not a /sys path");
                out->nodes.push_back(p);
                ++count;
            }
        } else if (out->backend == LedDevice::Backend::RgbNodes) {
            const json::Value& list = z["leds"];
            if (!list.isArray() || list.size() == 0) return fail("leds zone " + name + " has no leds");
            for (const json::Value& l : list.elements()) {
                LedDevice::RgbNode node{l["red"].asString(""), l["green"].asString(""), l["blue"].asString("")};
                if (!isSysPath(node.red) || !isSysPath(node.green) || !isSysPath(node.blue)) {
                    return fail("an rgb-nodes LED needs red, green and blue /sys paths");
                }
                out->rgbNodes.push_back(node);
                ++count;
            }
        } else {
            const json::Value& c = z["count"];
            if (!c.isInt() || c.asInt() < 1 || c.asInt() > kMaxZoneLeds) {
                return fail("leds zone " + name + " needs a count of 1 to " + std::to_string(kMaxZoneLeds));
            }
            count = static_cast<int>(c.asInt());
        }
        out->layout.zoneNames.push_back(name);
        out->layout.zoneCounts.push_back(count);
    }
    if (out->layout.zone("all") >= 0 && zones.size() > 1) return fail("a zone named all must be the only one");
    if (out->backend == LedDevice::Backend::Serial) {
        const json::Value& s = v["serial"];
        if (!s.isObject()) return fail("a serial leds block needs its serial object");
        LedDevice::Serial& ser = out->serial;
        ser.device = s["device"].asString("");
        if (!isDevPath(ser.device)) return fail("leds.serial.device is not a /dev path");
        ser.baud = s["baud"].isInt() ? static_cast<int>(s["baud"].asInt()) : 0;
        if (baudConstant(ser.baud) == B0) return fail("leds.serial.baud is not a rate the UART takes");
        if (!bytesOf(s["header"], &ser.header) || !bytesOf(s["trailer"], &ser.trailer)) {
            return fail("leds.serial's header and trailer are lists of bytes");
        }
        if (!s["checksum"].isNull()) ser.checksum = s["checksum"].asString("");
        if (ser.checksum != "none" && ser.checksum != "sum8" && ser.checksum != "xor8") {
            return fail("leds.serial.checksum is not none, sum8 or xor8");
        }
        const json::Value& from = s["checksum_from"];
        if (!from.isNull()) {
            if (!from.isInt() || from.asInt() < 0 || from.asInt() > static_cast<int64_t>(ser.header.size())) {
                return fail("leds.serial.checksum_from is not inside the header");
            }
            ser.checksumFrom = static_cast<int>(from.asInt());
        }
    }
    return true;
}

std::vector<uint8_t> encodeSerialFrame(const LedDevice::Serial& serial, const std::string& colorOrder,
                                       const leds::Frame& frame) {
    std::vector<int> order = channelOrder(colorOrder);
    if (order.empty()) order = {0, 1, 2};
    std::vector<uint8_t> out(serial.header);
    for (const Rgb& c : frame) {
        for (int ch : order) out.push_back(channel(c, ch));
    }
    if (serial.checksum == "sum8" || serial.checksum == "xor8") {
        unsigned sum = 0;
        const size_t from = std::min(out.size(), static_cast<size_t>(std::max(0, serial.checksumFrom)));
        for (size_t i = from; i < out.size(); ++i) {
            if (serial.checksum == "sum8") {
                sum += out[i];
            } else {
                sum ^= out[i];
            }
        }
        out.push_back(static_cast<uint8_t>(sum & 0xFFu));
    }
    out.insert(out.end(), serial.trailer.begin(), serial.trailer.end());
    return out;
}

std::unique_ptr<Module> makeLedsModule() {
    return std::unique_ptr<Module>(new LedsModule());
}

}  // namespace session
}  // namespace thimsy
