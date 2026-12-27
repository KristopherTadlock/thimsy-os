// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/UsbIo.h"

#include <errno.h>
#include <fcntl.h>
#include <mqueue.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <string>
#include <utility>
#include <vector>

#include "core/NanoJail.h"
#include "io/Mounter.h"
#include "io/Privileges.h"
#include "io/Proc.h"
#include "io/RunPaths.h"
#include "io/Sysfs.h"
#include "thimsy/atomic_file.h"

namespace thimsy {
namespace session {
namespace usb {

namespace {

bool makeDirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); i++) {
        if (i < path.size() && path[i] != '/') continue;
        const std::string part = path.substr(0, i);
        if (mkdir(part.c_str(), 0755) != 0 && errno != EEXIST) return false;
    }
    return true;
}

bool writeText(const std::string& path, const std::string& value, std::string* err) {
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) {
        if (err) *err = path + ": " + strerror(errno);
        return false;
    }
    const ssize_t n = write(fd, value.data(), value.size());
    const int e = errno;
    close(fd);
    if (n != static_cast<ssize_t>(value.size())) {
        if (err) *err = path + ": " + strerror(n < 0 ? e : EIO);
        return false;
    }
    return true;
}

bool isMountPoint(const std::string& path) {
    struct stat a, b;
    if (stat(path.c_str(), &a) != 0 || stat((path + "/..").c_str(), &b) != 0) return false;
    return a.st_dev != b.st_dev;
}

std::string hex4(unsigned v) {
    char buf[8];
    snprintf(buf, sizeof buf, "0x%04x", v & 0xffff);
    return buf;
}

std::string hex2(unsigned v) {
    char buf[8];
    snprintf(buf, sizeof buf, "0x%02x", v & 0xff);
    return buf;
}

class SystemUsbIo : public UsbIo {
 public:
    explicit SystemUsbIo(Context& ctx) : ctx_(ctx), fake_(ctx.fakeHw()) {}

    bool udcExists(const std::string& udc) override {
        struct stat st;
        return stat(ctx_.path("/sys/class/udc/" + udc).c_str(), &st) == 0;
    }

    bool prepare(const Gadget& g, const std::string& model, const std::string& serial, bool debug,
                 std::string* err) override {
        const GadgetPlan plan = gadgetPlan(debug);
        if (!runDirIsOurs(true, err)) return false;
        if (!mountConfigfs(err)) return false;
        const std::string gd = ctx_.path(kGadgetDir);
        if (!makeDirs(gd)) {
            *err = gd + ": " + strerror(errno);
            return false;
        }
        bool ok = writeText(gd + "/idVendor", hex4(kVendorId), err) && writeText(gd + "/idProduct", hex4(plan.productId), err) &&
                  writeText(gd + "/bcdUSB", "0x0200", err) && writeText(gd + "/bcdDevice", "0x0100", err) &&
                  makeDirs(gd + "/strings/0x409") && writeText(gd + "/strings/0x409/manufacturer", kManufacturer, err) &&
                  writeText(gd + "/strings/0x409/product", model.empty() ? kFallbackName : model, err) &&
                  makeDirs(gd + "/configs/c.1/strings/0x409") && writeText(gd + "/configs/c.1/MaxPower", "500", err) &&
                  writeText(gd + "/configs/c.1/bmAttributes", "0xc0", err) &&
                  writeText(gd + "/configs/c.1/strings/0x409/configuration", plan.configuration, err) &&
                  // Misc/IAD while composite (Windows binds NCM beside MTP by it), 0 otherwise.
                  writeText(gd + "/bDeviceClass", hex2(plan.deviceClass), err) &&
                  writeText(gd + "/bDeviceSubClass", hex2(plan.deviceSubClass), err) &&
                  writeText(gd + "/bDeviceProtocol", hex2(plan.deviceProtocol), err);
        if (!ok) return false;
        if (!serial.empty()) writeText(gd + "/strings/0x409/serialnumber", serial, nullptr);
        // Older kernels have no max_speed attribute; the controller's own limit then holds.
        std::string e;
        if (!writeText(gd + "/max_speed", g.maxSpeed, &e)) ctx_.log("max_speed not set: " + e);
        const std::string fn = gd + "/functions/ffs." + kFfsName;
        if (!makeDirs(fn)) {
            *err = fn + ": " + strerror(errno);
            return false;
        }
        const std::string link = gd + "/configs/c.1/ffs." + kFfsName;
        struct stat st;
        if (lstat(link.c_str(), &st) != 0 && symlink(fn.c_str(), link.c_str()) != 0) {
            *err = link + ": " + strerror(errno);
            return false;
        }
        // USB Debugging's NCM function beside MTP (parity-14), linked only while it is on.
        const std::string ncmFn = gd + "/functions/ncm." + kNcmName;
        const std::string ncmLink = gd + "/configs/c.1/ncm." + kNcmName;
        if (debug) {
            if (!makeDirs(ncmFn)) {
                *err = ncmFn + ": " + strerror(errno);
                return false;
            }
            if (lstat(ncmLink.c_str(), &st) != 0 && symlink(ncmFn.c_str(), ncmLink.c_str()) != 0) {
                *err = ncmLink + ": " + strerror(errno);
                return false;
            }
        } else if (lstat(ncmLink.c_str(), &st) == 0) {
            unlink(ncmLink.c_str());
        }
        return mountFfs(err) && makeSlotRoot(err);
    }

    std::string udcState(const std::string& udc) override {
        std::string s;
        ctx_.sysfs().readLine("/sys/class/udc/" + udc + "/state", &s);
        return s;
    }

    std::string extconState() override {
        const Sysfs& fs = ctx_.sysfs();
        std::vector<std::string> texts;
        for (const std::string& n : fs.list("/sys/class/extcon")) {
            std::string text;
            if (fs.readAll("/sys/class/extcon/" + n + "/state", &text)) texts.push_back(text);
        }
        return pickExtcon(texts);
    }

    std::string unitSerial() override {
        std::string s;
        if (publishedSerial(&s) && !s.empty()) return s;
        if (ctx_.sysfs().readAll(kDeviceTreeSerial, &s) && !s.empty()) return s;
        return "";
    }

    BindResult bind(const std::string& udc) override {
        const std::string file = ctx_.path(std::string(kGadgetDir) + "/UDC");
        const int fd = open(file.c_str(), O_WRONLY | O_CLOEXEC | (fake_ ? O_CREAT | O_TRUNC : 0), 0644);
        if (fd < 0) {
            ctx_.log("cannot open the gadget's UDC: " + std::string(strerror(errno)));
            return BindResult::Error;
        }
        const ssize_t n = write(fd, udc.data(), udc.size());
        const int e = errno;
        close(fd);
        if (n == static_cast<ssize_t>(udc.size())) return BindResult::Ok;
        if (n < 0 && e == EBUSY) return BindResult::Busy;
        ctx_.log("cannot bind " + udc + ": " + strerror(n < 0 ? e : EIO));
        return BindResult::Error;
    }

    void unbind() override {
        const std::string file = ctx_.path(std::string(kGadgetDir) + "/UDC");
        std::string cur;
        if (!ctx_.sysfs().readLine(std::string(kGadgetDir) + "/UDC", &cur) || cur.empty()) return;
        std::string err;
        // configfs takes "" (a newline alone) as unbind.
        if (!writeText(file, fake_ ? "" : "\n", &err)) ctx_.log("cannot unbind: " + err);
    }

    // The NCM function's network device: the kernel names it usb%d when the function binds and
    // reports the name in functions/ncm.<instance>/ifname. The instance name is not the device's
    // name: a USB Ethernet adapter in the host socket whose driver also uses usb%d (cdc_ether,
    // rndis_host) may hold usb0 already. kNcmName when the file cannot be read.
    std::string ncmIfname() {
        std::string text;
        if (!readFile(ctx_.path(std::string(kGadgetDir) + "/functions/ncm." + kNcmName + "/ifname"), &text))
            return kNcmName;
        size_t e = text.find_first_of(" \t\r\n");
        if (e != std::string::npos) text.resize(e);
        // A network device name: at most 15 characters, no '/', nothing that is not printable.
        if (text.empty() || text.size() > 15) return kNcmName;
        for (char c : text)
            if (c == '/' || c <= ' ' || c > '~') return kNcmName;
        return text;
    }

    // The ip calls are each waited on for at most a second (the module rule: a tool run on the
    // loop stays under a second); ip answers in milliseconds.
    void debugLink(bool up) override {
        if (up == debugLinkUp_) return;
        debugLinkUp_ = up;
        if (up) debugIf_ = ncmIfname();
        if (fake_) {
            fakeLog(up ? "debuglink up " + debugIf_ + " " + kDebugAddress + " udhcpd " + kDebugPeer
                       : "debuglink down " + debugIf_,
                    nullptr);
            return;
        }
        if (!up) {
            if (udhcpdPid_ > 0) kill(-udhcpdPid_, SIGTERM);
            udhcpdPid_ = 0;
            unlink(ctx_.path(kUdhcpdPid).c_str());
            SpawnSpec s;
            s.argv = {ctx_.tool("ip"), "link", "set", debugIf_, "down"};
            runWait(s, 1000);
            return;
        }
        // The fixed address on the cable's /30, then udhcpd serving the one computer.
        SpawnSpec addr;
        addr.argv = {ctx_.tool("ip"), "addr", "add", kDebugAddress, "dev", debugIf_};
        runWait(addr, 1000);   // EEXIST on a link that stayed up is fine
        SpawnSpec link;
        link.argv = {ctx_.tool("ip"), "link", "set", debugIf_, "up"};
        if (runWait(link, 1000) != 0) ctx_.log("cannot bring " + debugIf_ + " up");
        std::string err;
        if (!makeDirs(ctx_.path(kRunDir)) ||
            !writeText(ctx_.path(kUdhcpdConf), renderUdhcpdConf(debugIf_), &err)) {
            ctx_.log("cannot write udhcpd.conf: " + err);
            return;
        }
        SpawnSpec dhcp;
        dhcp.argv = {ctx_.tool("udhcpd"), "-f", ctx_.path(kUdhcpdConf)};
        dhcp.logFile = ctx_.path("/run/thimsy/log/udhcpd.log");
        udhcpdPid_ = ctx_.spawn(std::move(dhcp), nullptr);
        if (udhcpdPid_ <= 0) {
            ctx_.log("cannot start udhcpd for the debug link");
            return;
        }
        // For the session after this one (adoptDebugLink).
        if (!writeText(ctx_.path(kUdhcpdPid), std::to_string(udhcpdPid_) + "\n", &err)) ctx_.log(err);
    }

    bool adoptDebugLink() override {
        if (fake_ || debugLinkUp_ || !runDirIsOurs(false, nullptr)) return false;
        const pid_t pid = readPidFile(ctx_.path(kUdhcpdPid));
        if (pid <= 0 || !alive(pid) || cmdline(pid).find("udhcpd") == std::string::npos) return false;
        udhcpdPid_ = pid;
        debugIf_ = ncmIfname();
        debugLinkUp_ = true;
        return true;
    }

    bool bindSlot(size_t slot, const SlotFill& fill, std::string* err) override {
        const std::string to = ctx_.path(slotPath(slot));
        if (fake_) return fakeLog("bind " + fill.path + " " + slotPath(slot) + (fill.readOnly ? " ro" : " rw"), err);
        if (mount(fill.path.c_str(), to.c_str(), nullptr, MS_BIND, nullptr) != 0) {
            *err = "bind " + fill.path + " on " + to + ": " + strerror(errno);
            return false;
        }
        // A bind takes its flags only on a remount.
        if (mount(nullptr, to.c_str(), nullptr, MS_REMOUNT | MS_BIND | slotMountFlags(fill.readOnly), nullptr) != 0) {
            *err = "remount " + to + ": " + strerror(errno);
            umount2(to.c_str(), MNT_DETACH);
            return false;
        }
        return true;
    }

    void unbindSlot(size_t slot) override {
        const std::string to = ctx_.path(slotPath(slot));
        if (fake_) {
            fakeLog("unbind " + slotPath(slot), nullptr);
            return;
        }
        // Not a mount point, or no such folder (a gadget that could not be made has none): nothing to detach.
        if (umount2(to.c_str(), MNT_DETACH) != 0 && errno != EINVAL && errno != ENOENT) {
            ctx_.log("cannot detach " + to + ": " + strerror(errno));
        }
    }

    bool slotIsCurrent(size_t slot, const std::string& path) override {
        return fake_ || bindIsOf(ctx_.path(slotPath(slot)), ctx_.path(path));
    }

    pid_t startResponder(const std::string& conf, Services::ExitFn onExit) override {
        const std::string confPath = ctx_.path(kConfFile);
        AtomicWriteOptions o;
        o.durable = false;
        if (!makeDirs(ctx_.path(kRunDir)) || !writeFileAtomic(confPath, conf, o)) {
            ctx_.log("cannot write " + confPath);
            return -1;
        }
        if (!fake_ && mq_unlink(kQueueName) != 0 && errno != ENOENT) {
            ctx_.log("cannot remove the old queue: " + std::string(strerror(errno)));
        }
        allowQueueLength();
        makeDirs(ctx_.path("/run/thimsy/log"));
        SpawnSpec s;
        s.argv = {ctx_.tool(kResponderPath), "-conf", confPath};
        s.logFile = ctx_.path(kLogFile);
        s.newSession = true;
        if (!fake_) {
            std::vector<std::string> mask, dirs;
            ctx_.launchJail(&mask, &dirs);
            // The jail as root, then Nano's user with no other group and no_new_privs
            // (io/Privileges.h; kRunAsNano's comment says why). The log is already open.
            s.preExec = [mask, dirs](std::string* err) {
                if (!(mask.empty() && dirs.empty()) && !applyJail(mask, dirs, err)) return false;
                return !kRunAsNano || dropPrivileges(true, kNanoUid, kNanoGid, err);
            };
        }
        const pid_t pid = ctx_.spawn(std::move(s), std::move(onExit));
        if (pid > 0) {
            std::string e;
            if (!writeText(ctx_.path(kPidFile), std::to_string(pid) + "\n", &e)) ctx_.log(e);
        }
        return pid;
    }

    void stopResponder(pid_t pid) override {
        if (pid <= 0) return;
        if (!fake_) kill(-pid, SIGTERM);
        unlink(ctx_.path(kPidFile).c_str());
    }

    std::string responderLastLine() override { return lastLogLine(ctx_.path(kLogFile)); }

    ReleaseResult releaseSlot(size_t slot) override {
        const std::string to = ctx_.path(slotPath(slot));
        if (fake_) {
            struct stat st;
            if (stat(ctx_.path(kFakeBusy).c_str(), &st) == 0) return ReleaseResult::Busy;
            return fakeLog("release " + slotPath(slot), nullptr) ? ReleaseResult::Ok : ReleaseResult::Error;
        }
        if (umount2(to.c_str(), 0) == 0 || errno == EINVAL) return ReleaseResult::Ok;
        if (errno == EBUSY) return ReleaseResult::Busy;
        ctx_.log("cannot unmount " + to + ": " + strerror(errno));
        return ReleaseResult::Error;
    }

    void pause(Ms ms) override {
        if (fake_ || ms <= 0) return;
        struct timespec ts;
        ts.tv_sec = ms / 1000;
        ts.tv_nsec = (ms % 1000) * 1000000L;
        while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
        }
    }

    pid_t writeOut(const std::string& dev, Services::ExitFn onExit) override {
        if (fake_) fakeLog("writeout " + dev, nullptr);
        SpawnSpec s;
        // Never executed: preExec does the work and ends the child.
        s.argv = {"thimsy-write-out", dev};
        s.ioprioIdle = true;
        const std::string path = ctx_.path(dev);
        const bool fake = fake_;
        s.preExec = [path, fake](std::string*) -> bool {
            closeInherited();
            std::string why;
            if (fake || writeOutDrive(path, &why)) _exit(0);
            dprintf(1, "write-out: %s\n", why.c_str());
            _exit(1);
        };
        return ctx_.spawn(std::move(s), std::move(onExit));
    }

    pid_t liveConnection(const std::string& udc) override {
        std::string bound;
        if (!ctx_.sysfs().readLine(std::string(kGadgetDir) + "/UDC", &bound) || bound != udc) return 0;
        if (!runDirIsOurs(false, nullptr)) return 0;
        const pid_t pid = readPidFile(ctx_.path(kPidFile));
        if (pid <= 0 || !alive(pid) || cmdline(pid).find("umtprd") == std::string::npos) return 0;
        return pid;
    }

    int watchExit(pid_t pid) override { return pidfdOpen(pid); }

    std::string readKept() override {
        std::string text;
        if (!readFile(ctx_.path(kKeptFile), &text)) return "";
        return text;
    }

    void writeKept(const std::string& text) override {
        const std::string path = ctx_.path(kKeptFile);
        if (text.empty()) {
            unlink(path.c_str());
            return;
        }
        AtomicWriteOptions o;
        o.durable = false;
        if (!makeDirs(ctx_.path(kRunDir)) || !writeFileAtomic(path, text, o)) ctx_.log("cannot write " + path);
    }

    SendResult send(const std::string& text) override {
        if (fake_) return fakeLog("mq " + text, nullptr) ? SendResult::Ok : SendResult::Error;
        const mqd_t q = mq_open(kQueueName, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        if (q == static_cast<mqd_t>(-1)) {
            // Not made yet: the responder makes it at its start.
            if (errno == ENOENT) return SendResult::Again;
            ctx_.log("cannot open the responder's queue: " + std::string(strerror(errno)));
            return SendResult::Error;
        }
        const int r = mq_send(q, text.c_str(), text.size() + 1, 0);
        const int e = errno;
        mq_close(q);
        if (r == 0) return SendResult::Ok;
        if (e == EAGAIN) return SendResult::Again;
        ctx_.log("cannot send " + text + ": " + strerror(e));
        return SendResult::Error;
    }

    void clearLeftover() override {
        unbind();
        // A pid file in a folder nano made names nothing of the session's.
        const pid_t pid = runDirIsOurs(false, nullptr) ? readPidFile(ctx_.path(kPidFile)) : 0;
        if (pid > 0 && alive(pid) && cmdline(pid).find("umtprd") != std::string::npos) {
            ctx_.log("stopping the umtprd a session before left (" + std::to_string(pid) + ")");
            if (!fake_) kill(-pid, SIGTERM);
        }
        if (adoptDebugLink()) debugLink(false);
        unlink(ctx_.path(kPidFile).c_str());
        unlink(ctx_.path(kKeptFile).c_str());
        if (!fake_) {
            for (size_t s = 0; s < kSlotCount; ++s) unbindSlot(s);
        }
    }

 private:
    // The sysctl holds for the whole image, and only umtprd uses a message queue on it.
    void allowQueueLength() {
        std::string text, err;
        int64_t now = 0;
        if (!ctx_.sysfs().readLine(kQueueMaxSysctl, &text) || !parseInt64(text, &now)) {
            if (!fake_) ctx_.log(std::string("cannot read ") + kQueueMaxSysctl);
            return;
        }
        if (now >= kQueueMessages) return;
        if (!ctx_.sysfs().write(kQueueMaxSysctl, std::to_string(kQueueMessages), &err)) {
            ctx_.log(std::string("cannot raise ") + kQueueMaxSysctl + ": " + err);
        }
    }

    // The run folder (the config umtprd reads, the pid file, FunctionFS's mount point) is in
    // /run/thimsy, where Nano's user can make a name: only a folder that is root's alone is used,
    // never one nano made first or a link (io/RunPaths.h). The fake hardware's root is the test's.
    bool runDirIsOurs(bool make, std::string* err) {
        if (fake_) return true;
        const std::string dir = ctx_.path(kRunDir);
        if (make && !makeDirs(dir.substr(0, dir.rfind('/')))) {
            if (err) *err = dir + ": " + strerror(errno);
            return false;
        }
        return trustedDir(dir, make, err);
    }

    // The published serial (kUnitSerialDir is /run/thimsy, where Nano's user can make a name): read
    // only when it is a regular file of the session's own user. A link or a FIFO is never opened
    // through or waited on (readRegularIn), and a file nano planted is not this unit's serial.
    // /run/thimsy's sticky bit keeps a file that passed the owner test in place for the read.
    bool publishedSerial(std::string* out) {
        const std::string dir = ctx_.path(kUnitSerialDir);
        const std::string path = dir + "/" + kUnitSerialName;
        struct stat st;
        if (lstat(path.c_str(), &st) != 0) return false;
        std::string why;
        if (!S_ISREG(st.st_mode) || st.st_uid != geteuid()) {
            why = path + " is not the session's own regular file";
        } else if (readRegularIn(dir, kUnitSerialName, kUnitSerialMax, out, &why)) {
            return true;
        }
        ctx_.log("unit serial not read: " + why);
        return false;
    }

    bool mountConfigfs(std::string* err) {
        const std::string root = ctx_.path(std::string(kConfigfs) + "/usb_gadget");
        struct stat st;
        if (stat(root.c_str(), &st) == 0) return true;
        if (fake_) return makeDirs(root) || (*err = root + ": " + strerror(errno), false);
        if (mount("none", ctx_.path(kConfigfs).c_str(), "configfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, nullptr) != 0 && errno != EBUSY) {
            *err = std::string("mount configfs: ") + strerror(errno);
            return false;
        }
        if (stat(root.c_str(), &st) != 0) {
            *err = "configfs has no usb_gadget (CONFIG_USB_CONFIGFS)";
            return false;
        }
        return true;
    }

    bool mountFfs(std::string* err) {
        const std::string dir = ctx_.path(kFfsDir);
        if (!makeDirs(dir)) {
            *err = dir + ": " + strerror(errno);
            return false;
        }
        if (fake_ || isMountPoint(dir)) return true;
        // For the responder's user (ffsMountData): a nano umtprd must open ep0 and the endpoints.
        const std::string data = ffsMountData(kRunAsNano, kNanoUid, kNanoGid);
        if (mount(kFfsName, dir.c_str(), "functionfs", MS_NOSUID | MS_NODEV | MS_NOEXEC,
                  data.empty() ? nullptr : data.c_str()) != 0) {
            *err = std::string("mount functionfs: ") + strerror(errno);
            return false;
        }
        return true;
    }

    bool makeSlotRoot(std::string* err) {
        const std::string root = ctx_.path(kSlotRoot);
        // Under /run/thimsy, as the run folder: the tmpfs is mounted, and the slots are made, only on
        // a folder that is the session's alone, never on a link or on one nano made first
        // (io/RunPaths.h). The session's own tmpfs from a run before this one passes the same test.
        if (!makeDirs(root.substr(0, root.rfind('/')))) {
            *err = root + ": " + strerror(errno);
            return false;
        }
        if (!trustedDir(root, true, err)) return false;
        if (fake_) {
            for (size_t s = 0; s < kSlotCount; ++s) makeDirs(ctx_.path(slotPath(s)));
            return true;
        }
        if (isMountPoint(root)) return true;
        const unsigned long flags = MS_NOSUID | MS_NODEV | MS_NOEXEC;
        if (mount("tmpfs", root.c_str(), "tmpfs", flags, "size=64k,mode=0755") != 0) {
            *err = std::string("mount the slots' tmpfs: ") + strerror(errno);
            return false;
        }
        for (size_t s = 0; s < kSlotCount; ++s) {
            const std::string dir = ctx_.path(slotPath(s));
            if (mkdir(dir.c_str(), 0755) != 0 && errno != EEXIST) {
                *err = dir + ": " + strerror(errno);
                return false;
            }
        }
        if (mount(nullptr, root.c_str(), nullptr, MS_REMOUNT | flags | MS_RDONLY, "size=64k,mode=0755") != 0 ||
            mount(nullptr, root.c_str(), nullptr, MS_SHARED, nullptr) != 0) {
            *err = std::string("make the slots' tmpfs read-only and shared: ") + strerror(errno);
            return false;
        }
        return true;
    }

    bool fakeLog(const std::string& line, std::string* err) {
        const std::string path = ctx_.path(kFakeLog);
        makeDirs(path.substr(0, path.rfind('/')));
        const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
        if (fd < 0) {
            if (err) *err = path + ": " + strerror(errno);
            return false;
        }
        const std::string l = line + "\n";
        const bool ok = write(fd, l.data(), l.size()) == static_cast<ssize_t>(l.size());
        close(fd);
        return ok;
    }

    Context& ctx_;
    bool fake_;
    bool debugLinkUp_ = false;
    std::string debugIf_ = kNcmName;   // the NCM network device the link is on
    pid_t udhcpdPid_ = 0;
};

}  // namespace

unsigned long slotMountFlags(bool readOnly) {
    unsigned long f = MS_NOSUID | MS_NODEV | MS_NOEXEC;
    f |= kNoSymFollow;
    if (readOnly) f |= MS_RDONLY;
    return f;
}

bool bindIsOf(const std::string& bind, const std::string& source) {
    struct stat b, s;
    if (stat(source.c_str(), &s) != 0) return true;
    return stat(bind.c_str(), &b) == 0 && b.st_dev == s.st_dev;
}

bool writeOutDrive(const std::string& dev, std::string* err) {
    // O_NONBLOCK: a name that is no drive is never waited on.
    const int fd = open(dev.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        *err = dev + ": " + strerror(errno);
        return false;
    }
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISBLK(st.st_mode)) {
        *err = dev + " is not a block device";
        close(fd);
        return false;
    }
    // BLKFLSBUF writes out the filesystem mounted from the device, as syncfs(2) does, but syncfs needs
    // a file of the drive open, and that makes an eject's umount fail. fsync then has the drive empty
    // its own cache.
    const bool ok = ioctl(fd, BLKFLSBUF, 0) == 0 && fsync(fd) == 0;
    if (!ok) *err = dev + ": " + strerror(errno);
    close(fd);
    return ok;
}

std::unique_ptr<UsbIo> makeUsbIo(Context& ctx) { return std::unique_ptr<UsbIo>(new SystemUsbIo(ctx)); }

}  // namespace usb
}  // namespace session
}  // namespace thimsy
