// FinalBurn Neo input dump for the Button Map overlay's per-game table (arcade_controls_plan.md §9).
//
// This file is compiled into the same unit as FBNeo's own src/burner/libretro/retro_input.cpp (it
// includes it), so it can call that file's static RefreshControllers. build_fbneo_dump.sh copies it
// next to retro_input.cpp and links it with the rest of the libretro core's objects, without the
// link.T export list. It never loads a ROM: retro_load_game builds the inputs before any ROM is read
// (nMaxPlayers, SetDefaultDeviceTypes, InputInit, SetControllerInfo; BurnDrvInit comes later), so
// this does the same per driver and stops there.
//
// For every driver, in a forked child (a crash costs one driver), with the load path's
// BurnDrvIsWorking gate skipped so non-working sets are covered too:
//   nBurnDrvActive = i; nMaxPlayers = BurnDrvGetMaxPlayers(); SetDefaultDeviceTypes(); InputInit();
//   SetControllerInfo();
// then for Classic (5), Modern (517) and the 6-Button Panel (261):
//   retro_set_controller_port_device(0, id); RefreshControllers();
// and a stub environment callback captures RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS.
//
// Output, one record per line, tab-separated (merge.py reads it):
//   V  <GIT_VERSION> <nBurnDrvCount>
//   S  <set> <parent|-> <hardware code, hex> <flags, hex> <max players>
//   I  <input index> <type> <szInfo> <szName>            the driver's inputs (dip switches left out)
//   M  <macro index> <name>                              the macros the libretro layer added
//   D  <device id> <port> <device> <index> <id> <ref> <description>
//        ref is I<n> or M<n> (the input or macro the descriptor came from, by the description's
//        pointer, which is the input's own name), else "-"; port 0 only (player 1)
//   E  <set>                                             the driver's records are complete
//   X  <set> <reason>                                    the child failed (signal, timeout)
//
// This harness is built from FBNeo code, so it is published with the build repository, as FBNeo's
// licence asks for changes to its source (src/license.txt). It is a build-host tool only; nothing of
// it ships.

#include "retro_input.cpp"

#include <algorithm>
#include <cerrno>
#include <signal.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

// FBNeo builds as C++98 (-std=gnu++98), and its libretro layer turns the stdio file calls into
// libretro VFS calls, so this file uses neither C++11 nor stdio streams: write(2) and snprintf only.

namespace {

struct Captured {
    unsigned port, device, index, id;
    const char* ptr;
    std::string text;
};
std::vector<Captured> g_desc;

void quietLog(enum retro_log_level, const char*, ...) {}

bool dumpEnv(unsigned cmd, void* data) {
    switch (cmd) {
        case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS: {
            g_desc.clear();
            for (const retro_input_descriptor* d = (const retro_input_descriptor*)data; d && d->description; d++) {
                Captured c;
                c.port = d->port;
                c.device = d->device;
                c.index = d->index;
                c.id = d->id;
                c.ptr = d->description;
                c.text = d->description;
                g_desc.push_back(c);
            }
            return true;
        }
        case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
            ((retro_log_callback*)data)->log = quietLog;
            return true;
        case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS:
        case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO:
            return true;
        default:
            return false;
    }
}

std::string num(unsigned long v) {
    char b[24];
    snprintf(b, sizeof(b), "%lu", v);
    return b;
}

std::string hex(unsigned v) {
    char b[16];
    snprintf(b, sizeof(b), "%08x", v);
    return b;
}

// Tabs and line ends never reach the output.
std::string clean(const char* s) {
    std::string out = s ? s : "";
    for (size_t i = 0; i < out.size(); i++)
        if (out[i] == '\t' || out[i] == '\n' || out[i] == '\r') out[i] = ' ';
    return out;
}

void put(std::string* out, const std::string& line) { *out += line + "\n"; }

void emit(const std::string& s) {
    for (size_t at = 0; at < s.size();) {
        const ssize_t n = write(1, s.data() + at, s.size() - at);
        if (n <= 0) _exit(3);
        at += (size_t)n;
    }
}

// The input or macro a descriptor came from: GameInpAutoOne passes the input's name, or its name
// after "P1 ", as the description.
std::string refOf(const char* ptr) {
    struct BurnInputInfo bii;
    for (UINT32 i = 0; i < nGameInpCount; i++) {
        memset(&bii, 0, sizeof(bii));
        if (BurnDrvGetInputInfo(&bii, i) || !bii.szName) continue;
        if (ptr == bii.szName || (strlen(bii.szName) > 3 && ptr == bii.szName + 3)) return "I" + num(i);
    }
    for (UINT32 m = 0; m < nMacroCount; m++) {
        const char* n = GameInp[nGameInpCount + m].Macro.szName;
        if (ptr == n || ptr == n + 3) return "M" + num(m);
    }
    return "-";
}

void dumpDriver(UINT32 drv) {
    std::string out;
    nBurnDrvActive = drv;
    const char* set = BurnDrvGetTextA(DRV_NAME);
    const char* parent = BurnDrvGetTextA(DRV_PARENT);
    const unsigned hw = (unsigned)BurnDrvGetHardwareCode();
    put(&out, "S\t" + clean(set) + "\t" + (parent ? clean(parent) : std::string("-")) + "\t" + hex(hw) + "\t" +
                  hex((unsigned)BurnDrvGetFlags()) + "\t" + num(BurnDrvGetMaxPlayers()));

#ifdef BUILD_NEOGEO
    bIsNeogeoCartGame = ((hw & HARDWARE_PUBLIC_MASK) == HARDWARE_SNK_NEOGEO);
#endif
    nMaxPlayers = BurnDrvGetMaxPlayers();
    SetDefaultDeviceTypes();
    InputInit();
    SetControllerInfo();

    struct BurnInputInfo bii;
    for (UINT32 i = 0; i < nGameInpCount; i++) {
        memset(&bii, 0, sizeof(bii));
        if (BurnDrvGetInputInfo(&bii, i) || !bii.szName) continue;
        if (bii.nType == BIT_DIPSWITCH || (bii.nType & BIT_GROUP_CONSTANT)) continue;
        put(&out, "I\t" + num(i) + "\t" + num(bii.nType) + "\t" + clean(bii.szInfo) + "\t" + clean(bii.szName));
    }
    for (UINT32 m = 0; m < nMacroCount; m++)
        put(&out, "M\t" + num(m) + "\t" + clean(GameInp[nGameInpCount + m].Macro.szName));

    static const unsigned kDevices[] = {RETROPAD_CLASSIC, RETROPAD_MODERN, RETROPAD_6PANEL};
    for (size_t k = 0; k < sizeof(kDevices) / sizeof(kDevices[0]); k++) {
        const unsigned dev = kDevices[k];
        g_desc.clear();
        retro_set_controller_port_device(0, dev);
        // The port call refreshes only after a first refresh, and not at all for the device already
        // set (Classic, the default): refresh in any case.
        bControllersNeedRefresh = true;
        RefreshControllers();
        for (size_t j = 0; j < g_desc.size(); j++) {
            const Captured& d = g_desc[j];
            if (d.port != 0) continue;
            put(&out, "D\t" + num(dev) + "\t" + num(d.port) + "\t" + num(d.device) + "\t" + num(d.index) + "\t" +
                          num(d.id) + "\t" + refOf(d.ptr) + "\t" + clean(d.text.c_str()));
        }
    }
    put(&out, "E\t" + clean(set));
    emit(out);
}

}  // namespace

int main(int argc, char** argv) {
    // Optional: only the named sets (for checks by hand).
    std::vector<std::string> only(argv + 1, argv + argc);
    retro_set_environment(dumpEnv);
    retro_init();
    emit(std::string("V\t") + GIT_VERSION + "\t" + num(nBurnDrvCount) + "\n");
    for (UINT32 drv = 0; drv < nBurnDrvCount; drv++) {
        nBurnDrvActive = drv;
        const std::string set = clean(BurnDrvGetTextA(DRV_NAME));
        if (!only.empty() && std::find(only.begin(), only.end(), set) == only.end()) continue;
        const pid_t pid = fork();
        if (pid < 0) {
            emit("X\t" + set + "\tfork\n");
            continue;
        }
        if (pid == 0) {
            alarm(30);
            dumpDriver(drv);
            _exit(0);
        }
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
            emit("X\t" + set + "\t" + (WIFSIGNALED(status) ? "signal " + num(WTERMSIG(status)) : std::string("exit")) + "\n");
    }
    return 0;
}
