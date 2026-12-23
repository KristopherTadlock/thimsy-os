// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// GameStore (DECISIONS.md ROOT-ORDERS-3): the few settings a game's process reads, copied out of
// the store for it. A game and an app are not nano and not in its group (ROOT-ORDERS-1), so they
// open neither /run/thimsy/props, whose keys are also how the session is asked for things, nor
// persist.props, which holds the user's accounts. What runs inside a game still reads settings
// there while it plays: the plane hook's shader, BFI and refresh rate, the equalizer's and the
// speaker effects' switches, the ALSA plugin's card. This module keeps those keys, and no others,
// in a second store of the same layout that everyone may read and only root may write:
//
//   /run/thimsy/game/props/<sys.* key>   and   /run/thimsy/game/persist.props
//
// and gives each launch THIMSY_RUN_DIR and THIMSY_PERSIST_FILE, which every reader of the store
// already follows. A key is written again when it changes, and all are checked when a launch is
// prepared, so a game never starts on an older value than Nano's last. Nothing written there comes
// back: the session reads only the real store.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <string_view>

#include "core/Module.h"

namespace thimsy {
namespace session {
namespace gamestore {

// S00base makes the folder, before anything runs as nano (/run/thimsy is group nano's).
constexpr const char kDir[] = "/run/thimsy/game";
constexpr const char kRunDir[] = "/run/thimsy/game/props";
constexpr const char kPersistFile[] = "/run/thimsy/game/persist.props";

// True for a key a game may read.
bool shown(std::string_view key);
// The persist file's text for these keys (the persist.* ones; ConfigStore's own format).
std::string persistText(const std::map<std::string, std::string>& keys);

}  // namespace gamestore

std::unique_ptr<Module> makeGameStoreModule();

}  // namespace session
}  // namespace thimsy
