/* Copyright 2026 Thimsy OS
 *
 * This file is part of YabaSanshiro (Thimsy's Linux frontend).
 *
 * YabaSanshiro is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * The Linux frontend's settings file: key=value lines, '#' comments.
 * The defaults are the Android app's (readPreferences in Yabause.kt), so a
 * game runs the same on both builds until the owner changes a setting.
 * Pure parsing, no SDL and no core headers, so a host test can compile it.
 */
#ifndef YABA_LINUX_CONFIG_H
#define YABA_LINUX_CONFIG_H

#include <cstdlib>
#include <string>

struct YabaLinuxConfig {
  int filter = 0;             /* pref_filter: 0 none .. 6 CRT NewPixie, 7 custom (patch 0010) */
  std::string custom_shader;  /* pref_custom_shader: a RetroArch shader/preset path */
  int aspect_rate = 0;        /* 0 original, 1 4:3, 2 16:9, 3 full */
  int resolution = 0;         /* 0 native, 1 4x, 2 2x, 3 original, 4 720p, 5 1080p */
  int rbg_resolution = 0;
  int frame_limit = 0;        /* 0 60 Hz, 1 unlimited, 2 120 Hz */
  bool frameskip = true;      /* auto frame skip (the struct's frameskip stays 0) */
  bool analog_pad = false;    /* 3D pad instead of the digital pad */
  bool fps = false;
  std::string bios;           /* a file name in the bios folder; empty: the built-in BIOS */
  int cart = 7;               /* CART_DRAM32MBIT */
  int volume = 100;           /* percent, handed to ScspSetVolume */
  bool auto_state_save = false; /* F8 saves a state first, as the app's Exit does */
};

inline std::string yabaTrim(const std::string& s) {
  size_t b = s.find_first_not_of(" \t\r\n");
  if (b == std::string::npos) return "";
  size_t e = s.find_last_not_of(" \t\r\n");
  return s.substr(b, e - b + 1);
}

/* An integer in [lo, hi], or the fallback when the text is not one. */
inline int yabaConfigInt(const std::string& text, int lo, int hi, int fallback) {
  if (text.empty()) return fallback;
  char* end = nullptr;
  long v = std::strtol(text.c_str(), &end, 10);
  if (!end || *end || v < lo || v > hi) return fallback;
  return (int)v;
}

inline bool yabaConfigBool(const std::string& text, bool fallback) {
  if (text == "1" || text == "true" || text == "yes" || text == "on") return true;
  if (text == "0" || text == "false" || text == "no" || text == "off") return false;
  return fallback;
}

/* Parse settings text into cfg (starting from the defaults). Unknown keys
 * are ignored, so a file written by a newer build still loads. */
inline void yabaParseConfig(const std::string& text, YabaLinuxConfig* cfg) {
  size_t pos = 0;
  while (pos <= text.size()) {
    size_t nl = text.find('\n', pos);
    std::string line = yabaTrim(text.substr(pos, nl == std::string::npos ? nl : nl - pos));
    pos = nl == std::string::npos ? text.size() + 1 : nl + 1;
    if (line.empty() || line[0] == '#' || line[0] == '[') continue;
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string key = yabaTrim(line.substr(0, eq));
    std::string val = yabaTrim(line.substr(eq + 1));
    if (key == "filter") cfg->filter = yabaConfigInt(val, 0, 7, cfg->filter);
    else if (key == "custom_shader") cfg->custom_shader = val;
    else if (key == "aspect_rate") cfg->aspect_rate = yabaConfigInt(val, 0, 3, cfg->aspect_rate);
    else if (key == "resolution") cfg->resolution = yabaConfigInt(val, 0, 5, cfg->resolution);
    else if (key == "rbg_resolution") cfg->rbg_resolution = yabaConfigInt(val, 0, 5, cfg->rbg_resolution);
    else if (key == "frame_limit") cfg->frame_limit = yabaConfigInt(val, 0, 2, cfg->frame_limit);
    else if (key == "frameskip") cfg->frameskip = yabaConfigBool(val, cfg->frameskip);
    else if (key == "analog_pad") cfg->analog_pad = yabaConfigBool(val, cfg->analog_pad);
    else if (key == "fps") cfg->fps = yabaConfigBool(val, cfg->fps);
    else if (key == "bios") cfg->bios = val;  /* "" or "builtin": the built-in BIOS */
    else if (key == "cart") cfg->cart = yabaConfigInt(val, 0, 16, cfg->cart);
    else if (key == "volume") cfg->volume = yabaConfigInt(val, 0, 100, cfg->volume);
    else if (key == "auto_state_save") cfg->auto_state_save = yabaConfigBool(val, cfg->auto_state_save);
  }
}

/* The settings file the frontend writes when there is none: every key at its
 * default, so the owner can edit it in place. */
inline std::string yabaDefaultConfigText() {
  return "# YabaSanshiro 2 on Linux (Thimsy's build). The defaults are the Android\n"
         "# app's; edit a value and restart the game.\n"
         "filter=0\n"
         "custom_shader=\n"
         "aspect_rate=0\n"
         "resolution=0\n"
         "rbg_resolution=0\n"
         "frame_limit=0\n"
         "frameskip=1\n"
         "analog_pad=0\n"
         "fps=0\n"
         "bios=\n"
         "cart=7\n"
         "volume=100\n"
         "auto_state_save=0\n";
}

/* A game code as a folder name: the disc's item number, with anything that
 * is not a plain file-name character replaced, never empty, never a dot
 * name. The app keeps states under the code as read; a code from a disc is
 * not trusted as a path on Linux. */
inline std::string yabaStateDirName(const std::string& code) {
  std::string out;
  for (char c : code) {
    bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
              c == '-' || c == '_';
    out += ok ? c : '_';
  }
  while (!out.empty() && out.front() == '_') out.erase(out.begin());
  while (!out.empty() && out.back() == '_') out.pop_back();
  return out.empty() ? "unknown" : out;
}

#endif
