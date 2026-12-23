/* Copyright 2026 Thimsy OS
 *
 * This file is part of YabaSanshiro (Thimsy's Linux frontend).
 *
 * YabaSanshiro is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * Players follow their device: the Linux form of patch 0012 (build 8).
 *
 * On Android the app stores a device for player 1 and one for player 2
 * (Thimsy's provisioning writes its Thimsy Player 1 and 2 devices there),
 * and 0012 keeps every other gamepad out. On Linux thimsy-padd presents the
 * pads and numbers the players, so nothing is stored here: a player's device
 * is the pad padd gives that number, read from the pad's phys. padd puts the
 * number there when it makes the device and makes the device again when the
 * number changes, so a pad connected mid-game carries its own.
 *
 * Pure: no SDL and no core headers, so a host test can compile it.
 */
#ifndef YABA_LINUX_PLAYERS_H
#define YABA_LINUX_PLAYERS_H

#include <cstddef>
#include <string>
#include <vector>

/* The Saturn's two control ports. */
constexpr int kYabaPlayers = 2;

/* padd's devices: libthimsy's padd_protocol.h kPhysPrefix, then "p<N>"
 * (Thimsy Gamepad "thimsy-padd/p1", an external pad "thimsy-padd/p<N>/...").
 * A copy, as this folder builds on its own; test_yabasanshiro2_linux.py
 * holds it to padd's. */
constexpr char kYabaPlayerPhys[] = "thimsy-padd/p";

/* The player padd gave the device with this phys; 0 when padd did not make
 * it (or it is padd's keyboard or mouse). */
inline int yabaPlayerFromPhys(const std::string& phys) {
  const size_t start = sizeof kYabaPlayerPhys - 1;
  if (phys.compare(0, start, kYabaPlayerPhys) != 0) return 0;
  size_t i = start;
  int n = 0;
  for (; i < phys.size() && phys[i] >= '0' && phys[i] <= '9' && i < start + 4; i++)
    n = n * 10 + (phys[i] - '0');
  if (i == start || (i < phys.size() && phys[i] != '/' && phys[i] != '\n')) return 0;
  return n;
}

/* The sysfs file holding an input node's phys ("/dev/input/event5" ->
 * "/sys/class/input/event5/device/phys"); "" for any other path. */
inline std::string yabaPhysFile(const std::string& node) {
  const std::string dir = "/dev/input/";
  if (node.compare(0, dir.size(), dir) != 0) return "";
  const std::string name = node.substr(dir.size());
  if (name.empty()) return "";
  for (char c : name)
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return "";
  return "/sys/class/input/" + name + "/device/phys";
}

/* A connected pad: SDL's instance id (never given to another pad while the
 * game runs) and padd's player number for it, 0 for a pad padd did not make. */
struct YabaPad {
  int id = -1;
  int player = 0;
};

/* The pad each player's port reads (an index into `pads`, connection order;
 * -1: none), given the pads the ports read until now (their ids, -1: none).
 *
 * With any of padd's pads connected (always, on a Thimsy image):
 *   - player N's port reads padd's player N;
 *   - with player 1's pad missing, player 1 gets the first pad that is not
 *     player 2's until its own is back (0012's fallback);
 *   - every other pad drives nobody.
 * With none of them (padd is not running), a pad keeps the port it has and
 * the free ports take the other pads in order, player 1 first. */
inline void yabaAssignPads(const std::vector<YabaPad>& pads, const int current[kYabaPlayers],
                           int out[kYabaPlayers]) {
  bool numbered = false;
  for (const YabaPad& pad : pads) numbered = numbered || pad.player > 0;
  for (int p = 0; p < kYabaPlayers; p++) {
    out[p] = -1;
    for (size_t i = 0; i < pads.size() && out[p] < 0; i++)
      if (numbered ? pads[i].player == p + 1 : current[p] >= 0 && pads[i].id == current[p]) out[p] = (int)i;
  }
  if (numbered) {
    for (size_t i = 0; i < pads.size() && out[0] < 0; i++)
      if (pads[i].player != 2) out[0] = (int)i;
    return;
  }
  for (int p = 0; p < kYabaPlayers; p++)
    for (size_t i = 0; i < pads.size() && out[p] < 0; i++) {
      bool taken = false;
      for (int q = 0; q < kYabaPlayers; q++) taken = taken || out[q] == (int)i;
      if (!taken) out[p] = (int)i;
    }
}

#endif
