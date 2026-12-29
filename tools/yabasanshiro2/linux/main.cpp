/* Copyright 2026 Thimsy OS
 *
 * This file is part of YabaSanshiro (Thimsy's Linux frontend).
 *
 * YabaSanshiro is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * The Linux frontend: SDL2 (Thimsy's, KMSDRM + OpenGL ES) in place of the
 * Android app's Java UI and JNI layer. The core is the same build-8 tree
 * the APK is built from (tools/yabasanshiro2/patches, applied whole), so
 * the fork's core work carries over: square-screen centring (0008),
 * fast forward as a core state (0009) and custom shaders (0010). The
 * app-side patches get their Linux form here: the universal hotkeys
 * F2/F4/F6/F8 (0005), a game started by its path with its settings
 * applied (0007: there is no per-game settings store to miss, the one
 * settings file always applies), no free-game cap (0011: there is no
 * game list; Nano is the library) and players that follow their device
 * (0012: yaba_linux_players.h, padd's player numbers in place of the app's
 * stored devices; there is no in-game menu for an extra pad to move in).
 *
 * Usage: yabasanshiro2 <game file>
 * Settings, saves and states live under $XDG_CONFIG_HOME/yabasanshiro2
 * (Nano launches with HOME=/storage, so /storage/.config/yabasanshiro2);
 * bios/, the .ram files and states/ in the folder THIMSY_CARD_FILES names
 * instead, when Nano keeps them on the card:
 *   yabasanshiro2.ini   settings (written with the app's defaults)
 *   bios/               a BIOS file the settings name, else built-in
 *   memory.ram          backup RAM (memory_filebios.ram with a file BIOS)
 *   dram32.ram          the 32 Mbit DRAM cartridge (cart<N>.ram for another type)
 *   states/<code>/      save states, <code>_<time>.yss as the app names,
 *                       the 10 newest kept, as the app keeps
 *   keymap_v2.json      the pad map in SDL game-controller names, written
 *                       once with the defaults and read at every start, so
 *                       an edit takes effect and Nano's Button Map (which
 *                       reads it, never edits it) shows the map in use
 */
#include <SDL.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <vector>

#include "yaba_linux_config.h"
#include "yaba_linux_players.h"

extern "C" {
#include "../cdbase.h"
#include "../cs0.h"
#include "../cs2.h"
#include "../m68kcore.h"
#include "../memory.h"
#include "../osdcore.h"
#include "../peripheral.h"
#include "../scsp.h"
#include "../sh2core.h"
#include "../sh2int.h"
#include "../smpc.h"
#include "../sndsdl.h"
#include "../vdp1.h"
#include "../vdp2.h"
#include "../vidogl.h"
#include "../vidsoft.h"
#include "../yabause.h"
#include "../crt/crt_gl.h"
#include "../nanovg/nanovg_osdcore.h"
#include "../retroachievements/yabause_ra_integration_cwrapper.h"
}

/* The core lists the frontend must provide (the Android JNI layer's, with
 * SDL sound in Oboe's place). */
extern "C" {
M68K_struct* M68KCoreList[] = {&M68KDummy,
#ifdef HAVE_MUSASHI
                               &M68KMusashi,
#endif
                               NULL};
SH2Interface_struct* SH2CoreList[] = {&SH2Interpreter, &SH2DebugInterpreter,
#if DYNAREC_DEVMIYAX
                                      &SH2Dyn,
#endif
                                      NULL};
PerInterface_struct* PERCoreList[] = {&PERDummy, NULL};
CDInterface* CDCoreList[] = {&DummyCD, &ISOCD, NULL};
SoundInterface_struct* SNDCoreList[] = {&SNDDummy, &SNDSDL, NULL};
VideoInterface_struct* VIDCoreList[] = {&VIDDummy, &VIDSoft, &VIDOGL, NULL};
OSD_struct* OSDCoreList[] = {&OSDNnovg, NULL};
}

namespace {

std::string g_home;    /* the settings folder */
std::string g_data;    /* saves, states and BIOS files: the card's folder, else g_home */
YabaLinuxConfig g_cfg;
SDL_Window* g_window = nullptr;
SDL_GLContext g_ctx = nullptr;
SDL_GLContext g_sub_ctx = nullptr; /* shared, for async rendering */
bool g_quit = false;
int g_swap_interval = 1;

std::string joinPath(const std::string& a, const std::string& b) {
  if (a.empty()) return b;
  return a.back() == '/' ? a + b : a + "/" + b;
}

void makeDirs(const std::string& path) {
  std::string cur;
  for (size_t i = 0; i <= path.size(); i++) {
    if (i == path.size() || path[i] == '/') {
      if (!cur.empty() && cur != "/") mkdir(cur.c_str(), 0755);
      if (i < path.size()) cur += '/';
    } else {
      cur += path[i];
    }
  }
}

/* The whole file, or false with errno (ENOENT: there is none). */
bool readFile(const std::string& path, std::string* out) {
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return false;
  char buf[8192];
  size_t n;
  out->clear();
  while ((n = fread(buf, 1, sizeof buf, f)) > 0) out->append(buf, n);
  const int failed = ferror(f) ? (errno ? errno : EIO) : 0;
  fclose(f);
  errno = failed;
  return failed == 0;
}

bool writeFile(const std::string& path, const std::string& text) {
  /* Beside, then renamed over: a cut write never leaves half a file. On the
   * drive before the rename, or a power cut could leave an empty one, which
   * would stay (the settings and the keymap are written once). */
  const std::string tmp = path + ".tmp";
  FILE* f = fopen(tmp.c_str(), "wb");
  if (!f) return false;
  bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
  ok = fflush(f) == 0 && fsync(fileno(f)) == 0 && ok;
  ok = fclose(f) == 0 && ok;
  if (ok) ok = rename(tmp.c_str(), path.c_str()) == 0;
  if (!ok) remove(tmp.c_str());
  return ok;
}

bool writeFileIfAbsent(const std::string& path, const std::string& text) {
  struct stat st;
  if (stat(path.c_str(), &st) == 0) return true;
  return writeFile(path, text);
}

std::string configHome() {
  const char* xdg = getenv("XDG_CONFIG_HOME");
  if (xdg && *xdg) return joinPath(xdg, "yabasanshiro2");
  const char* home = getenv("HOME");
  return joinPath(home && *home ? home : "/storage", ".config/yabasanshiro2");
}

/* The pad: each slot of keymap_v2.json (yaba_linux_config.h's YabaPadSlot)
 * read from the SDL button or axis it names. The digital slots press a
 * Saturn button; a 3D pad trigger slot (PERANALOG_AXIS_*TRIGGER) presses the
 * trigger too, as the app's onKeyDown turns it into BUTTON_*_TRIGGER, and in
 * the 3D pad mode gives the analog value; the stick slots give the 3D pad's
 * stick. */
struct PadInput {
  SDL_GameControllerButton button = SDL_CONTROLLER_BUTTON_INVALID;
  SDL_GameControllerAxis axis = SDL_CONTROLLER_AXIS_INVALID;
};
PadInput g_pad[kYabaPadSlots];

/* The Saturn button each slot presses (-1: none) and its 3D pad axis (-1: none). */
const struct { int saturn; int analog; } kSlotTargets[kYabaPadSlots] = {
    {PERPAD_UP, -1}, {PERPAD_DOWN, -1}, {PERPAD_LEFT, -1}, {PERPAD_RIGHT, -1},
    {PERPAD_LEFT_TRIGGER, -1}, {PERPAD_RIGHT_TRIGGER, -1}, {PERPAD_START, -1},
    {PERPAD_A, -1}, {PERPAD_B, -1}, {PERPAD_C, -1}, {PERPAD_X, -1}, {PERPAD_Y, -1}, {PERPAD_Z, -1},
    {-1, PERANALOG_AXIS1}, {-1, PERANALOG_AXIS2},
    {PERPAD_LEFT_TRIGGER, PERANALOG_AXIS3}, {PERPAD_RIGHT_TRIGGER, PERANALOG_AXIS4},
};
/* The Saturn buttons, each pressed while any slot on it is down. */
const int kSaturnButtons[] = {PERPAD_UP,    PERPAD_DOWN, PERPAD_LEFT, PERPAD_RIGHT,
                              PERPAD_START, PERPAD_A,    PERPAD_B,    PERPAD_C,
                              PERPAD_X,     PERPAD_Y,    PERPAD_Z,    PERPAD_LEFT_TRIGGER,
                              PERPAD_RIGHT_TRIGGER};
constexpr size_t kSaturnButtonCount = sizeof(kSaturnButtons) / sizeof(kSaturnButtons[0]);

PadInput padInput(const std::string& name) {
  PadInput in;
  in.button = SDL_GameControllerGetButtonFromString(name.c_str());
  if (in.button == SDL_CONTROLLER_BUTTON_INVALID)
    in.axis = SDL_GameControllerGetAxisFromString(name.c_str());
  return in;
}

/* keymap_v2.json into g_pad: written with the defaults when there is none,
 * then read; a slot whose name SDL does not know keeps its default. */
void loadKeymap() {
  const std::string path = joinPath(g_home, "keymap_v2.json");
  writeFileIfAbsent(path, yabaDefaultKeymapText());
  std::string names[kYabaPadSlots];
  std::string text;
  if (!readFile(path, &text) || !yabaParseKeymap(text, names))
    fprintf(stderr, "yabasanshiro2: %s is not a keymap; the default pad map is used\n", path.c_str());
  for (int s = 0; s < kYabaPadSlots; s++) {
    g_pad[s] = padInput(names[s]);
    if (g_pad[s].button == SDL_CONTROLLER_BUTTON_INVALID && g_pad[s].axis == SDL_CONTROLLER_AXIS_INVALID)
      g_pad[s] = padInput(yabaPadDefault(s));
  }
}

/* A player's port: the pad it reads (none: nullptr) and what it holds down in
 * the core, indexed by kSaturnButtons position, not by the PERPAD_* value:
 * those are the core's numbers, and nothing here bounds them under an array
 * size this file picks. */
struct Port {
  SDL_GameController* pad = nullptr;
  SDL_JoystickID id = -1;
  bool held[kSaturnButtonCount] = {};
};
Port g_ports[kYabaPlayers];

/* A slot's input held: a button down, or an axis past a third of its travel
 * (a trigger pulled, a stick pushed to its positive side). */
bool padDown(SDL_GameController* pad, const PadInput& in) {
  if (in.button != SDL_CONTROLLER_BUTTON_INVALID) return SDL_GameControllerGetButton(pad, in.button) != 0;
  if (in.axis != SDL_CONTROLLER_AXIS_INVALID) return SDL_GameControllerGetAxis(pad, in.axis) > 8000;
  return false;
}

/* A slot's input as an axis value: the axis itself, or a button as full or nothing. */
Sint16 padValue(SDL_GameController* pad, const PadInput& in) {
  if (in.axis != SDL_CONTROLLER_AXIS_INVALID) return SDL_GameControllerGetAxis(pad, in.axis);
  return padDown(pad, in) ? 32767 : 0;
}

/* The port's pad goes: what it held is let go in the core first, so no
 * Saturn button sticks (0012's thimsyReleaseHeld), its analog values rest. */
void closePort(int p) {
  Port& port = g_ports[p];
  for (size_t b = 0; b < kSaturnButtonCount; b++) {
    if (port.held[b]) PerKeyUp((u32)((p << 24) | kSaturnButtons[b]));
    port.held[b] = false;
  }
  if (port.pad && g_cfg.analog_pad) {
    for (int s : {kYabaAnL, kYabaAnR}) PerAxisValue((u32)((p << 24) | kSlotTargets[s].analog), 0);
    for (int s : {kYabaAnX, kYabaAnY}) PerAxisValue((u32)((p << 24) | kSlotTargets[s].analog), 128);
  }
  if (port.pad) SDL_GameControllerClose(port.pad);
  port.pad = nullptr;
  port.id = -1;
}

/* padd's player number for a joystick, from its node's phys; 0 when it is not
 * padd's. */
int playerOf(int index) {
  const char* node = SDL_GameControllerPathForIndex(index);
  const std::string file = yabaPhysFile(node ? node : "");
  std::string phys;
  if (file.empty() || !readFile(file, &phys)) return 0;
  return yabaPlayerFromPhys(phys);
}

/* Each player's pad, opened: at the start and whenever a pad comes or goes, so
 * a player joining mid-game plays at once. A port whose pad did not change is
 * left alone; a pad that drives nobody is not opened. */
void updatePads() {
  std::vector<YabaPad> pads;
  std::vector<int> indexes; /* SDL's device index for each, good until events are pumped */
  for (int i = 0; i < SDL_NumJoysticks(); i++) {
    if (!SDL_IsGameController(i)) continue;
    YabaPad pad;
    pad.id = SDL_JoystickGetDeviceInstanceID(i);
    pad.player = playerOf(i);
    pads.push_back(pad);
    indexes.push_back(i);
  }
  int current[kYabaPlayers], next[kYabaPlayers];
  for (int p = 0; p < kYabaPlayers; p++) current[p] = g_ports[p].id;
  yabaAssignPads(pads, current, next);
  /* Every port that changes is closed before any is opened: a pad may move
   * from one to the other. */
  for (int p = 0; p < kYabaPlayers; p++)
    if (g_ports[p].id != (next[p] < 0 ? -1 : pads[next[p]].id)) closePort(p);
  for (int p = 0; p < kYabaPlayers; p++) {
    if (next[p] < 0 || g_ports[p].pad) continue;
    g_ports[p].pad = SDL_GameControllerOpen(indexes[next[p]]);
    if (!g_ports[p].pad) {
      fprintf(stderr, "yabasanshiro2: player %d's pad: %s\n", p + 1, SDL_GetError());
      continue;
    }
    g_ports[p].id = pads[next[p]].id;
    const char* name = SDL_GameControllerName(g_ports[p].pad);
    fprintf(stderr, "yabasanshiro2: player %d: %s (padd's player %d)\n", p + 1, name ? name : "?",
            pads[next[p]].player);
  }
}

void setupPads(int players) {
  PerPortReset();
  for (int p = 0; p < players; p++) {
    PortData_struct* port = p == 0 ? &PORTDATA1 : &PORTDATA2;
    void* bits = g_cfg.analog_pad ? (void*)Per3DPadAdd(port) : (void*)PerPadAdd(port);
    for (int b : kSaturnButtons) PerSetKey((p << 24) | b, b, bits);
    if (g_cfg.analog_pad) {
      PerSetKey((p << 24) | PERANALOG_AXIS1, PERANALOG_AXIS1, bits);
      PerSetKey((p << 24) | PERANALOG_AXIS2, PERANALOG_AXIS2, bits);
      PerSetKey((p << 24) | PERANALOG_AXIS3, PERANALOG_AXIS3, bits);
      PerSetKey((p << 24) | PERANALOG_AXIS4, PERANALOG_AXIS4, bits);
    }
  }
}

/* The game's code as a folder name, asked at each save and load as the app
 * does: a code the core has not read yet must not put every game's states in
 * one folder. */
std::string gameCode() {
  const char* code = Cs2GetCurrentGmaecode();
  return yabaStateDirName(code ? code : "");
}

std::string statesDir(const std::string& code) {
  return joinPath(joinPath(g_data, "states"), code);
}

std::vector<YabaStateFile> listFiles(const std::string& dir) {
  std::vector<YabaStateFile> files;
  DIR* d = opendir(dir.c_str());
  if (!d) return files;
  while (dirent* e = readdir(d)) {
    struct stat st;
    if (lstat(joinPath(dir, e->d_name).c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
    YabaStateFile f;
    f.name = e->d_name;
    f.mtime = (long long)st.st_mtime;
    files.push_back(f);
  }
  closedir(d);
  return files;
}

/* The core does not look at what its writes return, so a state cut short by a
 * full drive counts as saved there. */
bool driveFull(const std::string& dir) {
  struct statvfs fs;
  return statvfs(dir.c_str(), &fs) == 0 &&
         (unsigned long long)fs.f_bavail * fs.f_frsize < 64 * 1024;
}

/* A new state, written beside and renamed when it is whole: one that was cut
 * (a full drive, a close that ran out of time) is never the newest, and the
 * older ones stay. */
void saveState() {
  const std::string code = gameCode();
  const std::string dir = statesDir(code);
  makeDirs(dir);
  const std::string part = joinPath(dir, "saving.part");
  int r = YabSaveState(part.c_str());
  const long long stamp = yabaStateStamp(listFiles(dir), code, (long long)time(nullptr));
  const std::string name = yabaStateName(code, stamp);
  if (r != 0) {
    fprintf(stderr, "yabasanshiro2: save state %s: failed\n", name.c_str());
  } else if (driveFull(dir)) {
    fprintf(stderr, "yabasanshiro2: save state %s: failed, the drive is full\n", name.c_str());
    r = -1;
  } else {
    /* The order of the states is their files' times (yabaStateStamp). */
    struct timespec times[2] = {};
    times[0].tv_sec = times[1].tv_sec = (time_t)stamp;
    if (utimensat(AT_FDCWD, part.c_str(), times, 0) != 0)
      fprintf(stderr, "yabasanshiro2: save state %s: its time: %s\n", name.c_str(), strerror(errno));
    r = rename(part.c_str(), joinPath(dir, name).c_str());
    fprintf(stderr, "yabasanshiro2: save state %s: %s\n", name.c_str(), r == 0 ? "ok" : strerror(errno));
  }
  if (r != 0) {
    remove(part.c_str());
    return;
  }
  for (const std::string& old : yabaStatesToDrop(listFiles(dir), name))
    if (remove(joinPath(dir, old).c_str()) != 0)
      fprintf(stderr, "yabasanshiro2: old save state %s not removed\n", old.c_str());
}

/* The newest state, or the newest the core takes: one it refuses (cut by a
 * power cut) must not keep the player from the one before. */
void loadNewestState() {
  const std::string dir = statesDir(gameCode());
  for (const std::string& name : yabaStatesNewestFirst(listFiles(dir))) {
    const int r = YabLoadState(joinPath(dir, name).c_str());
    fprintf(stderr, "yabasanshiro2: load state %s: %s\n", name.c_str(), r == 0 ? "ok" : "failed");
    if (r == 0) return;
  }
}

void exitGame() {
  VDP2ThimsySetFastForward(0, "exit");
  if (g_cfg.auto_state_save) saveState();
  g_quit = true;
}

void onKey(SDL_Keycode key) {
  switch (key) {
    case SDLK_F2: saveState(); break;
    case SDLK_F4: loadNewestState(); break;
    case SDLK_F6: VDP2ThimsySetFastForward(!VDP2ThimsyFastForward(), "F6"); break;
    case SDLK_F8: exitGame(); break;
    default: break;
  }
}

}  // namespace

extern "C" void YuiErrorMsg(const char* string) {
  fprintf(stderr, "yabasanshiro2: %s\n", string ? string : "");
}

extern "C" void YuiSwapBuffers(void) {
  /* Fast forward draws without waiting for the panel (patch 0009: the
   * frontend's half). KMS may refuse 0; the core throttle still applies. */
  int want = VDP2ThimsyFastForward() ? 0 : 1;
  if (want != g_swap_interval) {
    if (SDL_GL_SetSwapInterval(want) == 0) g_swap_interval = want;
    else g_swap_interval = want; /* do not retry every frame */
  }
  SDL_GL_SwapWindow(g_window);
  SetOSDToggle(g_cfg.fps ? 1 : 0);
}

extern "C" int YuiUseOGLOnThisThread(void) {
  return SDL_GL_MakeCurrent(g_window, g_ctx) == 0 ? 0 : -1;
}

/* The core draws on its own thread (YAB_ASYNC_RENDERING), which takes the
 * window and g_ctx. This thread keeps the shared context with no surface, as
 * the app's keeps a pbuffer: EGL lets one thread at a time have the window. */
extern "C" int YuiRevokeOGLOnThisThread(void) {
  if (SDL_GL_MakeCurrent(nullptr, g_sub_ctx) == 0) return 0;
  fprintf(stderr, "yabasanshiro2: the shared context without a surface: %s\n", SDL_GetError());
  return SDL_GL_MakeCurrent(g_window, nullptr) == 0 ? 0 : -1;
}

extern "C" const char* YuiGetShaderCachePath(void) {
  static std::string path;
  if (path.empty()) {
    path = joinPath(g_home, "shadercache");
    makeDirs(path);
  }
  return path.c_str();
}

/* What the core asks of every frontend for parts this one leaves out. */
extern "C" {
/* RetroAchievements: a save state holds an empty block, as the app's does with
 * nobody signed in, so states move between the two. */
size_t YabauseRA_GetProgressSize(void) { return 0; }
int YabauseRA_SerializeProgress(uint8_t*, size_t) { return 0; }
int YabauseRA_DeserializeProgress(const uint8_t*, size_t) { return 0; }
/* The input recorder (PlayRecorder.cpp), which runs only when
 * yabauseinit_struct names a recording: this frontend never does. */
int YabauseThread_IsUseBios() { return 0; }
const char* YabauseThread_getBackupPath() { return ""; }
void YabauseThread_setUseBios(int) {}
void YabauseThread_setBackupPath(const char*) {}
void YabauseThread_coldBoot() {}
void YabauseThread_resetPlaymode() {}
}

namespace {
/* The window's size, given to the core with the window taken back from the
 * drawing thread (the app's switchWindow): what Resize and the OSD create must
 * belong to the context that draws. */
void resizeCore(bool start) {
  int width = 720, height = 720;
  SDL_GL_GetDrawableSize(g_window, &width, &height);
  SDL_GL_MakeCurrent(g_window, nullptr);
  VdpRevoke();
  YuiUseOGLOnThisThread();
  if (start) OSDChangeCore(OSDCORE_NANOVG);
  VIDOGL.Resize(0, 0, (unsigned)width, (unsigned)height, 1, g_cfg.aspect_rate);
  SDL_GL_MakeCurrent(g_window, nullptr);
  VdpResume();
  YuiRevokeOGLOnThisThread();
}
}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: yabasanshiro2 <game file>\n");
    return 2;
  }
  const char* game = argv[1];

  g_home = configHome();
  makeDirs(g_home);
  g_data = yabaDataHome(getenv("THIMSY_CARD_FILES"), g_home);
  makeDirs(joinPath(g_data, "bios"));
  makeDirs(joinPath(g_data, "states"));
  std::string ini = joinPath(g_home, "yabasanshiro2.ini");
  std::string text;
  bool replace = true;
  if (!readFile(ini, &text)) {
    /* A file that is there keeps the player's settings: the defaults run
     * this game and are not written over it. */
    replace = errno == ENOENT;
    if (!replace) fprintf(stderr, "yabasanshiro2: %s could not be read: %s\n", ini.c_str(), strerror(errno));
    text.clear();
  }
  /* Every key in the file at its default, so the owner can edit it in
   * place: a file the BIOS installer made holds bios= alone. */
  const std::string complete = yabaCompleteConfig(text);
  if (replace && complete != text && !writeFile(ini, complete))
    fprintf(stderr, "yabasanshiro2: %s could not be written\n", ini.c_str());
  yabaParseConfig(complete, &g_cfg);
  loadKeymap();

  /* The built-in BIOS keeps its saves in a file of its own, so a BIOS file
   * that is gone ends the start: the built-in one in its place would show the
   * player none of their saves. */
  std::string bios_path;
  if (!g_cfg.bios.empty() && g_cfg.bios != "builtin") {
    bios_path = joinPath(joinPath(g_data, "bios"), g_cfg.bios);
    /* Without the card its BIOS may still be here, from before there was one. */
    const std::string own = joinPath(joinPath(g_home, "bios"), g_cfg.bios);
    if (access(bios_path.c_str(), R_OK) != 0 && access(own.c_str(), R_OK) == 0) bios_path = own;
    if (access(bios_path.c_str(), R_OK) != 0) {
      fprintf(stderr, "yabasanshiro2: the BIOS %s, which bios= in %s names: %s\n", bios_path.c_str(),
              ini.c_str(), strerror(errno));
      return 1;
    }
  }

  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
    fprintf(stderr, "yabasanshiro2: SDL_Init: %s\n", SDL_GetError());
    return 1;
  }
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
  SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
  SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 1);
  g_window = SDL_CreateWindow("YabaSanshiro 2", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
                              720, 720, SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN_DESKTOP);
  if (!g_window) {
    fprintf(stderr, "yabasanshiro2: SDL_CreateWindow: %s\n", SDL_GetError());
    return 1;
  }
  g_ctx = SDL_GL_CreateContext(g_window);
  if (!g_ctx) {
    fprintf(stderr, "yabasanshiro2: SDL_GL_CreateContext: %s\n", SDL_GetError());
    return 1;
  }
  SDL_GL_MakeCurrent(g_window, g_ctx);
  g_sub_ctx = SDL_GL_CreateContext(g_window); /* shared with g_ctx */
  SDL_GL_MakeCurrent(g_window, g_ctx);
  SDL_GL_SetSwapInterval(1);

  /* The app's defaults (readPreferences), folded into the init struct. */
  std::string bup = joinPath(g_data, bios_path.empty() ? "memory.ram" : "memory_filebios.ram");
  std::string cart = joinPath(g_data, yabaCartFile(g_cfg.cart));

  yabauseinit_struct init;
  memset(&init, 0, sizeof init);
  init.percoretype = PERCORE_DUMMY;
#if DYNAREC_DEVMIYAX
  init.sh2coretype = 3; /* the devMiyax dynarec, the app's default */
#else
  init.sh2coretype = 0;
#endif
  init.vidcoretype = VIDCORE_OGL;
  init.sndcoretype = SNDCORE_SDL;
  init.m68kcoretype = M68KCORE_MUSASHI;
  init.cdcoretype = CDCORE_ISO;
  init.carttype = g_cfg.cart;
  init.regionid = REGION_AUTODETECT;
  init.biospath = bios_path.empty() ? nullptr : bios_path.c_str();
  init.cdpath = game;
  init.buppath = bup.c_str();
  init.mpegpath = "";
  init.cartpath = cart.c_str();
  init.videoformattype = VIDEOFORMATTYPE_NTSC;
  init.frameskip = 0; /* auto frame skip is separate, below */
  init.framelimit = g_cfg.frame_limit;
  init.video_filter_type = g_cfg.filter;
  init.polygon_generation_mode = 0;
  init.use_new_scsp = 1;
  init.resolution_mode = g_cfg.resolution;
  init.rbg_resolution_mode = g_cfg.rbg_resolution;
  init.extend_backup = bios_path.empty() ? 1 : 0;
  init.scsp_sync_count_per_frame = 1;
  init.scsp_main_mode = 1;
  init.sync_shift = 0;
  init.use_cpu_affinity = 1;
  init.use_sh2_cache = 1;

  if (!g_cfg.custom_shader.empty()) YglCrtSetCustomPath(g_cfg.custom_shader.c_str());
  if (YabauseInit(&init) != 0) {
    fprintf(stderr, "yabasanshiro2: YabauseInit failed for %s\n", game);
    return 1;
  }
  if (g_cfg.frameskip) EnableAutoFrameSkip(); else DisableAutoFrameSkip();
  VideoSetSetting(VDP_SETTING_ASPECT_RATE_MODE, g_cfg.aspect_rate);
  VideoSetSetting(VDP_SETTING_FILTERMODE, g_cfg.filter);
  ScspSetVolume(g_cfg.volume);
  setupPads(kYabaPlayers); /* both always plugged in, so player 2 can join */
  updatePads();
  resizeCore(true);

  while (!g_quit) {
    SDL_Event ev;
    bool pads_changed = false;
    /* Nothing after the exit: a second one (F8, then the stage's SIGTERM)
     * would save the state again while the time to close runs out. */
    while (!g_quit && SDL_PollEvent(&ev)) {
      if (ev.type == SDL_QUIT) exitGame();
      else if (ev.type == SDL_KEYDOWN) {
        /* A held key's repeats are not presses: ten F2s drop every older state. */
        if (!ev.key.repeat) onKey(ev.key.keysym.sym);
      }
      else if (ev.type == SDL_JOYDEVICEADDED || ev.type == SDL_JOYDEVICEREMOVED) pads_changed = true;
      else if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_RESIZED) {
        VDP2ThimsySetFastForward(0, "window");
        resizeCore(false);
      }
    }
    if (g_quit) break;
    if (pads_changed) updatePads();
    for (int p = 0; p < kYabaPlayers; p++) {
      Port& port = g_ports[p];
      if (!port.pad) continue;
      bool now[kSaturnButtonCount] = {};
      for (int s = 0; s < kYabaPadSlots; s++) {
        if (kSlotTargets[s].saturn < 0 || !padDown(port.pad, g_pad[s])) continue;
        for (size_t b = 0; b < kSaturnButtonCount; b++)
          if (kSaturnButtons[b] == kSlotTargets[s].saturn) now[b] = true;
      }
      for (size_t b = 0; b < kSaturnButtonCount; b++) {
        if (now[b] == port.held[b]) continue;
        if (now[b]) PerKeyDown((u32)((p << 24) | kSaturnButtons[b]));
        else PerKeyUp((u32)((p << 24) | kSaturnButtons[b]));
        port.held[b] = now[b];
      }
      if (!g_cfg.analog_pad) continue;
      for (int s : {kYabaAnL, kYabaAnR}) {
        Sint16 v = padValue(port.pad, g_pad[s]);
        PerAxisValue((u32)((p << 24) | kSlotTargets[s].analog),
                     (u8)(v >> 7 > 255 ? 255 : (v < 0 ? 0 : v >> 7)));
      }
      for (int s : {kYabaAnX, kYabaAnY}) {
        Sint16 v = padValue(port.pad, g_pad[s]);
        PerAxisValue((u32)((p << 24) | kSlotTargets[s].analog), (u8)((v >> 8) + 128));
      }
    }
    YabauseExec();
  }

  for (int p = 0; p < kYabaPlayers; p++) closePort(p);
  YabFlushBackups();
  YabauseDeInit();
  if (g_sub_ctx) SDL_GL_DeleteContext(g_sub_ctx);
  SDL_GL_DeleteContext(g_ctx);
  SDL_DestroyWindow(g_window);
  SDL_Quit();
  return 0;
}
