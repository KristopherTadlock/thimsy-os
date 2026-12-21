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
 * Android app's Java UI and JNI layer. The core is the same build-7 tree
 * the APK is built from (tools/yabasanshiro2/patches, applied whole), so
 * the fork's core work carries over: square-screen centring (0008),
 * fast forward as a core state (0009) and custom shaders (0010). The
 * app-side patches get their Linux form here: the universal hotkeys
 * F2/F4/F6/F8 (0005), a game started by its path with its settings
 * applied (0007: there is no per-game settings store to miss, the one
 * settings file always applies) and no free-game cap (0011: there is
 * no game list; Nano is the library).
 *
 * Usage: yabasanshiro2 <game file>
 * Settings, saves and states live under $XDG_CONFIG_HOME/yabasanshiro2
 * (Nano launches with HOME=/storage, so /storage/.config/yabasanshiro2):
 *   yabasanshiro2.ini   settings (written with the app's defaults)
 *   bios/               a BIOS file the settings name, else built-in
 *   memory.ram          backup RAM (memory_filebios.ram with a file BIOS)
 *   dram32.ram          the 32 Mbit DRAM cartridge
 *   states/<code>/      save states, <code>_<time>.yss as the app names
 *   keymap_v2.json      written once: the pad map in SDL button names,
 *                       which Nano's Button Map reads (it never edits it)
 */
#include <SDL.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <dirent.h>
#include <sys/stat.h>
#include <vector>

#include "yaba_linux_config.h"

extern "C" {
#include "../config.h"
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
std::string g_states;  /* states/<code>, once the game code is known */
std::string g_code;    /* the disc's item number, sanitised for paths */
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

bool readFile(const std::string& path, std::string* out) {
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return false;
  char buf[8192];
  size_t n;
  out->clear();
  while ((n = fread(buf, 1, sizeof buf, f)) > 0) out->append(buf, n);
  fclose(f);
  return true;
}

bool writeFileIfAbsent(const std::string& path, const std::string& text) {
  struct stat st;
  if (stat(path.c_str(), &st) == 0) return true;
  FILE* f = fopen(path.c_str(), "wb");
  if (!f) return false;
  bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
  fclose(f);
  return ok;
}

std::string configHome() {
  const char* xdg = getenv("XDG_CONFIG_HOME");
  if (xdg && *xdg) return joinPath(xdg, "yabasanshiro2");
  const char* home = getenv("HOME");
  return joinPath(home && *home ? home : "/storage", ".config/yabasanshiro2");
}

/* The pad map Nano's Button Map reads: the same keys as the app's
 * keymap_v2.json, values are SDL game-controller button/axis names.
 * Written once; the frontend's own map below is the same table, so what
 * the Button Map shows is what the pad does. C is the right shoulder and
 * Z the left, as the app's defaults (loadDefault in PadManagerV16). */
const char* kKeymapText =
    "{\n"
    "  \"BUTTON_UP\": \"dpup\",\n"
    "  \"BUTTON_DOWN\": \"dpdown\",\n"
    "  \"BUTTON_LEFT\": \"dpleft\",\n"
    "  \"BUTTON_RIGHT\": \"dpright\",\n"
    "  \"BUTTON_LEFT_TRIGGER\": \"lefttrigger\",\n"
    "  \"BUTTON_RIGHT_TRIGGER\": \"righttrigger\",\n"
    "  \"BUTTON_START\": \"start\",\n"
    "  \"BUTTON_A\": \"a\",\n"
    "  \"BUTTON_B\": \"b\",\n"
    "  \"BUTTON_C\": \"rightshoulder\",\n"
    "  \"BUTTON_X\": \"x\",\n"
    "  \"BUTTON_Y\": \"y\",\n"
    "  \"BUTTON_Z\": \"leftshoulder\",\n"
    "  \"PERANALOG_AXIS_X\": \"leftx\",\n"
    "  \"PERANALOG_AXIS_Y\": \"lefty\",\n"
    "  \"PERANALOG_AXIS_LTRIGGER\": \"lefttrigger\",\n"
    "  \"PERANALOG_AXIS_RTRIGGER\": \"righttrigger\",\n"
    "  \"MENU\": \"back\"\n"
    "}\n";

struct PadBind {
  SDL_GameControllerButton sdl;
  int saturn; /* PERPAD_* */
};
const PadBind kPadBinds[] = {
    {SDL_CONTROLLER_BUTTON_DPAD_UP, PERPAD_UP},
    {SDL_CONTROLLER_BUTTON_DPAD_DOWN, PERPAD_DOWN},
    {SDL_CONTROLLER_BUTTON_DPAD_LEFT, PERPAD_LEFT},
    {SDL_CONTROLLER_BUTTON_DPAD_RIGHT, PERPAD_RIGHT},
    {SDL_CONTROLLER_BUTTON_START, PERPAD_START},
    {SDL_CONTROLLER_BUTTON_A, PERPAD_A},
    {SDL_CONTROLLER_BUTTON_B, PERPAD_B},
    {SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, PERPAD_C},
    {SDL_CONTROLLER_BUTTON_X, PERPAD_X},
    {SDL_CONTROLLER_BUTTON_Y, PERPAD_Y},
    {SDL_CONTROLLER_BUTTON_LEFTSHOULDER, PERPAD_Z},
};

void setupPads(int players) {
  PerPortReset();
  for (int p = 0; p < players; p++) {
    PortData_struct* port = p == 0 ? &PORTDATA1 : &PORTDATA2;
    void* bits = g_cfg.analog_pad ? (void*)Per3DPadAdd(port) : (void*)PerPadAdd(port);
    for (const PadBind& b : kPadBinds) PerSetKey((p << 24) | b.saturn, b.saturn, bits);
    PerSetKey((p << 24) | PERPAD_LEFT_TRIGGER, PERPAD_LEFT_TRIGGER, bits);
    PerSetKey((p << 24) | PERPAD_RIGHT_TRIGGER, PERPAD_RIGHT_TRIGGER, bits);
    if (g_cfg.analog_pad) {
      PerSetKey((p << 24) | PERANALOG_AXIS1, PERANALOG_AXIS1, bits);
      PerSetKey((p << 24) | PERANALOG_AXIS2, PERANALOG_AXIS2, bits);
      PerSetKey((p << 24) | PERANALOG_AXIS3, PERANALOG_AXIS3, bits);
      PerSetKey((p << 24) | PERANALOG_AXIS4, PERANALOG_AXIS4, bits);
    }
  }
}

void saveState() {
  if (g_states.empty()) return;
  makeDirs(g_states);
  char name[512];
  snprintf(name, sizeof name, "%s/%s_%ld.yss", g_states.c_str(), g_code.c_str(),
           (long)time(nullptr));
  int r = YabSaveState(name);
  fprintf(stderr, "yabasanshiro2: save state %s: %s\n", name, r == 0 ? "ok" : "failed");
}

void loadNewestState();

void exitGame() {
  VDP2ThimsySetFastForward(0, "exit");
  if (g_cfg.auto_state_save) saveState();
  g_quit = true;
}

void onKey(SDL_Keycode key, bool down) {
  if (!down) return;
  switch (key) {
    case SDLK_F2: saveState(); break;
    case SDLK_F4: loadNewestState(); break;
    case SDLK_F6: VDP2ThimsySetFastForward(!VDP2ThimsyFastForward(), "F6"); break;
    case SDLK_F8: exitGame(); break;
    default: break;
  }
}

}  // namespace

namespace {
void loadNewestStateImpl() {
  if (g_states.empty()) return;
  DIR* d = opendir(g_states.c_str());
  if (!d) return;
  std::string best;
  time_t best_time = 0;
  while (dirent* e = readdir(d)) {
    std::string name = e->d_name;
    if (name.size() < 4 || name.compare(name.size() - 4, 4, ".yss") != 0) continue;
    std::string path = joinPath(g_states, name);
    struct stat st;
    if (stat(path.c_str(), &st) != 0) continue;
    if (best.empty() || st.st_mtime > best_time) {
      best = path;
      best_time = st.st_mtime;
    }
  }
  closedir(d);
  if (best.empty()) return;
  int r = YabLoadState(best.c_str());
  fprintf(stderr, "yabasanshiro2: load state %s: %s\n", best.c_str(), r == 0 ? "ok" : "failed");
}
}  // namespace

namespace {
void loadNewestState() { loadNewestStateImpl(); }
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

extern "C" int YuiRevokeOGLOnThisThread(void) {
  /* Async rendering draws on a second thread with a shared context. */
  if (g_sub_ctx) return SDL_GL_MakeCurrent(g_window, g_sub_ctx) == 0 ? 0 : -1;
  return 0;
}

extern "C" const char* YuiGetShaderCachePath(void) {
  static std::string path;
  if (path.empty()) {
    path = joinPath(g_home, "shadercache");
    makeDirs(path);
  }
  return path.c_str();
}

int main(int argc, char** argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: yabasanshiro2 <game file>\n");
    return 2;
  }
  const char* game = argv[1];

  g_home = configHome();
  makeDirs(g_home);
  makeDirs(joinPath(g_home, "bios"));
  makeDirs(joinPath(g_home, "states"));
  std::string ini = joinPath(g_home, "yabasanshiro2.ini");
  writeFileIfAbsent(ini, yabaDefaultConfigText());
  writeFileIfAbsent(joinPath(g_home, "keymap_v2.json"), kKeymapText);
  std::string text;
  if (readFile(ini, &text)) yabaParseConfig(text, &g_cfg);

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
  int width = 720, height = 720;
  SDL_GL_GetDrawableSize(g_window, &width, &height);

  std::vector<SDL_GameController*> pads;
  for (int i = 0; i < SDL_NumJoysticks() && pads.size() < 2; i++)
    if (SDL_IsGameController(i)) pads.push_back(SDL_GameControllerOpen(i));

  /* The app's defaults (readPreferences), folded into the init struct. */
  std::string bios_path;
  if (!g_cfg.bios.empty() && g_cfg.bios != "builtin")
    bios_path = joinPath(joinPath(g_home, "bios"), g_cfg.bios);
  std::string bup = joinPath(g_home, bios_path.empty() ? "memory.ram" : "memory_filebios.ram");
  std::string cart = joinPath(g_home, "dram32.ram");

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
  setupPads(2);
  VIDOGL.Resize(0, 0, (unsigned)width, (unsigned)height, 1, g_cfg.aspect_rate);
  OSDChangeCore(OSDCORE_NANOVG);

  const char* code = Cs2GetCurrentGmaecode();
  g_code = yabaStateDirName(code ? code : "");
  g_states = joinPath(joinPath(g_home, "states"), g_code);

  /* Indexed by kPadBinds position, not by the PERPAD_* value: those are
   * the core's numbers, and nothing here bounds them under an array
   * size this file picks. */
  bool prev[2][sizeof(kPadBinds) / sizeof(kPadBinds[0])] = {};
  bool prev_trig[2][2] = {};
  while (!g_quit) {
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
      if (ev.type == SDL_QUIT) exitGame();
      else if (ev.type == SDL_KEYDOWN) onKey(ev.key.keysym.sym, true);
      else if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_RESIZED) {
        SDL_GL_GetDrawableSize(g_window, &width, &height);
        VDP2ThimsySetFastForward(0, "window");
        VIDOGL.Resize(0, 0, (unsigned)width, (unsigned)height, 1, g_cfg.aspect_rate);
      }
    }
    for (size_t p = 0; p < pads.size(); p++) {
      for (size_t i = 0; i < sizeof(kPadBinds) / sizeof(kPadBinds[0]); i++) {
        const PadBind& b = kPadBinds[i];
        bool down = SDL_GameControllerGetButton(pads[p], b.sdl) != 0;
        if (down != prev[p][i]) {
          if (down) PerKeyDown((u32)((p << 24) | b.saturn));
          else PerKeyUp((u32)((p << 24) | b.saturn));
          prev[p][i] = down;
        }
      }
      const struct { SDL_GameControllerAxis axis; int saturn; } trigs[2] = {
          {SDL_CONTROLLER_AXIS_TRIGGERLEFT, PERPAD_LEFT_TRIGGER},
          {SDL_CONTROLLER_AXIS_TRIGGERRIGHT, PERPAD_RIGHT_TRIGGER}};
      for (int t = 0; t < 2; t++) {
        Sint16 v = SDL_GameControllerGetAxis(pads[p], trigs[t].axis);
        bool down = v > 8000;
        if (down != prev_trig[p][t]) {
          if (down) PerKeyDown((u32)((p << 24) | trigs[t].saturn));
          else PerKeyUp((u32)((p << 24) | trigs[t].saturn));
          prev_trig[p][t] = down;
        }
        if (g_cfg.analog_pad)
          PerAxisValue((u32)((p << 24) | (t == 0 ? PERANALOG_AXIS3 : PERANALOG_AXIS4)),
                       (u8)(v >> 7 > 255 ? 255 : (v < 0 ? 0 : v >> 7)));
      }
      if (g_cfg.analog_pad) {
        Sint16 x = SDL_GameControllerGetAxis(pads[p], SDL_CONTROLLER_AXIS_LEFTX);
        Sint16 y = SDL_GameControllerGetAxis(pads[p], SDL_CONTROLLER_AXIS_LEFTY);
        PerAxisValue((u32)((p << 24) | PERANALOG_AXIS1), (u8)((x >> 8) + 128));
        PerAxisValue((u32)((p << 24) | PERANALOG_AXIS2), (u8)((y >> 8) + 128));
      }
    }
    YabauseExec();
  }

  YabFlushBackups();
  YabauseDeInit();
  for (SDL_GameController* pad : pads) SDL_GameControllerClose(pad);
  if (g_sub_ctx) SDL_GL_DeleteContext(g_sub_ctx);
  SDL_GL_DeleteContext(g_ctx);
  SDL_DestroyWindow(g_window);
  SDL_Quit();
  return 0;
}
