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

#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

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

/* The cartridge's file: the default 32 Mbit DRAM's, else one per type, so a
 * backup RAM cartridge never reads or overwrites another type's contents. */
inline std::string yabaCartFile(int cart) {
  return cart == 7 ? "dram32.ram" : "cart" + std::to_string(cart) + ".ram";
}

/* Where the saves, states and BIOS files are: the folder on the card the launch
 * names (Nano has moved them there), else beside the settings. */
inline std::string yabaDataHome(const char* card_files, const std::string& home) {
  return card_files && card_files[0] == '/' ? card_files : home;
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

/* Every key of yabaDefaultConfigText() that `text` does not set, appended
 * (the file the BIOS installer made holds bios= alone; the owner edits the
 * file in place, so every key belongs in it). What is there is kept byte for
 * byte; returns `text` unchanged when nothing is missing. */
inline std::string yabaCompleteConfig(const std::string& text) {
  /* The keys a settings text sets, as "\nkey\n...". */
  auto keysOf = [](const std::string& t) {
    std::string keys = "\n";
    size_t pos = 0;
    while (pos < t.size()) {
      size_t nl = t.find('\n', pos);
      std::string line = yabaTrim(t.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos));
      pos = nl == std::string::npos ? t.size() : nl + 1;
      size_t eq = line.find('=');
      if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
      keys += yabaTrim(line.substr(0, eq)) + "\n";
    }
    return keys;
  };
  const std::string have = keysOf(text);
  const std::string defaults = yabaDefaultConfigText();
  std::string missing;
  size_t pos = 0;
  while (pos < defaults.size()) {
    size_t nl = defaults.find('\n', pos);
    std::string line = defaults.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
    pos = nl == std::string::npos ? defaults.size() : nl + 1;
    size_t eq = line.find('=');
    if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
    if (have.find("\n" + line.substr(0, eq) + "\n") == std::string::npos) missing += line + "\n";
  }
  if (missing.empty()) return text;
  std::string out = text;
  if (!out.empty() && out.back() != '\n') out += '\n';
  return out + missing;
}

/* The pad keys of the app's keymap_v2.json the frontend plays (MENU is the
 * app's in-game menu, which the Linux frontend does not have), in the app's
 * order (PadManagerV16 loadSettings), and their defaults as SDL
 * game-controller names (C the right shoulder, Z the left, as loadDefault). */
enum YabaPadSlot {
  kYabaUp, kYabaDown, kYabaLeft, kYabaRight, kYabaLTrig, kYabaRTrig, kYabaStart,
  kYabaA, kYabaB, kYabaC, kYabaX, kYabaY, kYabaZ,
  kYabaAnX, kYabaAnY, kYabaAnL, kYabaAnR, kYabaPadSlots
};
inline const char* yabaPadKey(int slot) {
  static const char* const kKeys[kYabaPadSlots] = {
      "BUTTON_UP", "BUTTON_DOWN", "BUTTON_LEFT", "BUTTON_RIGHT", "BUTTON_LEFT_TRIGGER",
      "BUTTON_RIGHT_TRIGGER", "BUTTON_START", "BUTTON_A", "BUTTON_B", "BUTTON_C", "BUTTON_X",
      "BUTTON_Y", "BUTTON_Z", "PERANALOG_AXIS_X", "PERANALOG_AXIS_Y", "PERANALOG_AXIS_LTRIGGER",
      "PERANALOG_AXIS_RTRIGGER"};
  return slot >= 0 && slot < kYabaPadSlots ? kKeys[slot] : "";
}
inline const char* yabaPadDefault(int slot) {
  static const char* const kDefaults[kYabaPadSlots] = {
      "dpup", "dpdown", "dpleft", "dpright", "lefttrigger", "righttrigger", "start",
      "a", "b", "rightshoulder", "x", "y", "leftshoulder",
      "leftx", "lefty", "lefttrigger", "righttrigger"};
  return slot >= 0 && slot < kYabaPadSlots ? kDefaults[slot] : "";
}

/* An SDL game-controller button or axis name (SDL_GameControllerGetButtonFromString's and
 * ...GetAxisFromString's), the values keymap_v2.json may hold. */
inline bool yabaPadName(const std::string& name) {
  static const char* const kNames[] = {
      "a", "b", "x", "y", "back", "guide", "start", "leftstick", "rightstick", "leftshoulder",
      "rightshoulder", "dpup", "dpdown", "dpleft", "dpright", "misc1", "paddle1", "paddle2",
      "paddle3", "paddle4", "touchpad", "leftx", "lefty", "rightx", "righty", "lefttrigger",
      "righttrigger"};
  for (const char* n : kNames)
    if (name == n) return true;
  return false;
}

/* A JSON string literal at text[*pos] (the opening quote), its value unescaped; false when there
 * is none. A \u escape past ASCII becomes a '?': no key or value of a keymap has one. */
inline bool yabaJsonString(const std::string& text, size_t* pos, std::string* out) {
  if (*pos >= text.size() || text[*pos] != '"') return false;
  out->clear();
  for (size_t i = *pos + 1; i < text.size(); i++) {
    char c = text[i];
    if (c == '"') {
      *pos = i + 1;
      return true;
    }
    if (c != '\\') {
      *out += c;
      continue;
    }
    if (++i >= text.size()) return false;
    switch (text[i]) {
      case '"': case '\\': case '/': *out += text[i]; break;
      case 'b': *out += '\b'; break;
      case 'f': *out += '\f'; break;
      case 'n': *out += '\n'; break;
      case 'r': *out += '\r'; break;
      case 't': *out += '\t'; break;
      case 'u': {
        const std::string hex = text.substr(i + 1, 4);
        if (hex.size() != 4 || hex.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
          return false;
        const unsigned long code = std::strtoul(hex.c_str(), nullptr, 16);
        *out += code < 0x80 ? static_cast<char>(code) : '?';
        i += 4;
        break;
      }
      default: return false;
    }
  }
  return false;
}

/* Past the JSON number, true, false or null at text[*pos]; false when there is none. */
inline bool yabaJsonSkipPlain(const std::string& text, size_t* pos) {
  for (const char* w : {"true", "false", "null"}) {
    const std::string word = w;
    if (text.compare(*pos, word.size(), word) == 0) {
      *pos += word.size();
      return true;
    }
  }
  size_t p = *pos;
  auto at = [&](char c) { return p < text.size() && text[p] == c; };
  auto digits = [&] {
    const size_t from = p;
    while (p < text.size() && text[p] >= '0' && text[p] <= '9') p++;
    return p > from;
  };
  if (at('-')) p++;
  if (at('0')) p++;
  else if (!digits()) return false;
  if (at('.')) {
    p++;
    if (!digits()) return false;
  }
  if (at('e') || at('E')) {
    p++;
    if (at('+') || at('-')) p++;
    if (!digits()) return false;
  }
  *pos = p;
  return true;
}

/* yabaParseKeymap's reading: names as read so far when it stops at text that is no keymap. It takes
 * and refuses what Nano's njson does (nano/NanoJson.cpp), since Nano's Button Map shows this file: a
 * comma too many or too few, a value without its quotes or text after the '}' refuses the whole file,
 * and a byte order mark in front is skipped. Only a list or an object as a value is refused here
 * alone: a keymap is flat. */
inline bool yabaReadKeymap(const std::string& text, std::string names[kYabaPadSlots]) {
  for (int s = 0; s < kYabaPadSlots; s++) names[s] = yabaPadDefault(s);
  size_t pos = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
  auto blanks = [&] {
    pos = text.find_first_not_of(" \t\r\n", pos);
    if (pos == std::string::npos) pos = text.size();
  };
  auto take = [&](char c) {
    blanks();
    if (pos >= text.size() || text[pos] != c) return false;
    pos++;
    return true;
  };
  if (!take('{')) return false;
  if (!take('}')) {
    do {
      std::string key, value;
      blanks();
      if (!yabaJsonString(text, &pos, &key) || !take(':')) return false;
      blanks();
      if (pos < text.size() && text[pos] == '"') {
        if (!yabaJsonString(text, &pos, &value)) return false;
        for (int s = 0; s < kYabaPadSlots; s++)
          if (key == yabaPadKey(s) && yabaPadName(value)) names[s] = value;
      } else if (!yabaJsonSkipPlain(text, &pos)) {
        return false;
      }
    } while (take(','));
    if (!take('}')) return false;
  }
  blanks();
  return pos == text.size();
}

/* The frontend's pad map from keymap_v2.json's text: names[slot] is the SDL name the slot reads.
 * Every slot starts at its default; a key whose value is a known SDL name replaces it (the last
 * such value of a repeated key wins, as org.json keeps); anything else -- an unknown name, a
 * number, a key the frontend does not play (MENU) -- keeps the default. Returns false, every slot at
 * its default, when the text is not a JSON object from its first to its last character. */
inline bool yabaParseKeymap(const std::string& text, std::string names[kYabaPadSlots]) {
  if (yabaReadKeymap(text, names)) return true;
  for (int s = 0; s < kYabaPadSlots; s++) names[s] = yabaPadDefault(s);
  return false;
}

/* The keymap the frontend writes when there is none: the defaults above. */
inline std::string yabaDefaultKeymapText() {
  std::string out = "{\n";
  for (int s = 0; s < kYabaPadSlots; s++) {
    out += "  \"";
    out += yabaPadKey(s);
    out += "\": \"";
    out += yabaPadDefault(s);
    out += s + 1 < kYabaPadSlots ? "\",\n" : "\"\n";
  }
  return out + "}\n";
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

/* A game keeps its 10 newest states, as the app does (StateListFragment's
 * checkMaxFileCount, by the file's time). */
constexpr size_t kYabaMaxStates = 10;

struct YabaStateFile {
  std::string name;     /* the file's name in states/<code>/ */
  long long mtime = 0;
};

inline bool yabaIsState(const std::string& name) {
  return name.size() >= 4 && name.compare(name.size() - 4, 4, ".yss") == 0;
}

/* The file's name in states/<code>/, as the app names it. */
inline std::string yabaStateName(const std::string& code, long long stamp) {
  return code + "_" + std::to_string(stamp) + ".yss";
}

/* The time a new state is given, its file's as well: now, or just past the
 * newest state's when the clock is behind it (a handheld whose battery ran
 * empty starts in the past until it is online; a clock once set ahead). With
 * the clock's own time F4 would go on loading the older state, and each save
 * would drop the one before it as the oldest. The name is one no file has. */
inline long long yabaStateStamp(const std::vector<YabaStateFile>& files, const std::string& code,
                                long long now) {
  long long stamp = now;
  for (const YabaStateFile& f : files)
    if (yabaIsState(f.name) && f.mtime >= stamp) stamp = f.mtime + 1;
  for (size_t i = 0; i < files.size(); i++)
    if (files[i].name == yabaStateName(code, stamp)) {
      stamp++;
      i = (size_t)-1; /* from the start again */
    }
  return stamp;
}

/* The states, oldest first (the name decides equal times). */
inline std::vector<YabaStateFile> yabaStatesByAge(const std::vector<YabaStateFile>& files) {
  std::vector<YabaStateFile> states;
  for (const YabaStateFile& f : files)
    if (yabaIsState(f.name)) states.push_back(f);
  std::sort(states.begin(), states.end(), [](const YabaStateFile& a, const YabaStateFile& b) {
    return a.mtime != b.mtime ? a.mtime < b.mtime : a.name < b.name;
  });
  return states;
}

/* The states in the order F4 tries them. */
inline std::vector<std::string> yabaStatesNewestFirst(const std::vector<YabaStateFile>& files) {
  std::vector<std::string> names;
  for (const YabaStateFile& f : yabaStatesByAge(files)) names.insert(names.begin(), f.name);
  return names;
}

/* The states to remove after `saved` was written: the oldest .yss files past
 * the limit. `saved` counts but is never removed. */
inline std::vector<std::string> yabaStatesToDrop(const std::vector<YabaStateFile>& files,
                                                 const std::string& saved) {
  const std::vector<YabaStateFile> states = yabaStatesByAge(files);
  size_t count = states.size();
  std::vector<std::string> drop;
  for (size_t i = 0; i < states.size() && count > kYabaMaxStates; i++) {
    if (states[i].name == saved) continue;
    drop.push_back(states[i].name);
    count--;
  }
  return drop;
}

#endif
