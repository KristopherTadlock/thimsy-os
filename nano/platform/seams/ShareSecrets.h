/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// Network Shares' platform parts (SHARES; docs/linux/DECISIONS.md CU-SHARES): how a share's password
// is stored, which key holds the reason its last connection failed, and where shares are mounted. Everything else about a
// share (its keys, its checks, the editor) is shared code: NanoShareConfig.h and NanoMenuShares.cpp.
//
// The stored password is persist.gammaos.share.<n>.pass. Whatever the platform, the stored form is
// two hex digits per byte of the password, so the length rule NanoShareConfig.h's shareTooLong
// applies (at most 45 bytes in a 91-byte value) is the same on both builds.
//
//   firmware  The gammaos-sharefs daemon's own encoding (share_config.cpp's encryptSecret and
//             decryptSecret, linked from libgammaos_sharecfg): the password XORed with a keystream
//             made from the head of /system/build.prop, then hex. The daemon, Settings and
//             TvSettings decode the same, so it must stay byte for byte as it is.
//   linux     The password's bytes as lowercase hex, without a key. The value lives in the config
//             store's persist file (/storage/.config/thimsy/persist.props, mode 0600, readable by
//             root only), which is where thimsy-session, the reader that mounts the share, reads it
//             back (an MIT program: it decodes the hex itself, I5). A key derived from the image
//             would protect nothing: every unit of an image would share it. Encryption at rest is
//             SECRETS' (the fscrypt store); it moves the value, not its form.
//   host      As Linux.
//
// The error key: sys.gammaos.share.<n>.error on both builds. On Android the share's daemon writes it
// after each failed attempt; on Linux thimsy-session's Shares module does. Its values are
// NanoShareConfig.h's shareErrorKey names.
//
// Any thread; none of these blocks (the firmware's encode reads build.prop's first 127 bytes).
#pragma once

#include <string>

namespace nanoseam {
namespace sharesecrets {

// The stored form of `plain` (an empty password stores as "").
std::string encode(const std::string& plain);

// The password a stored value holds; "" for "". Linux and the host also give "" for a value that is
// not in the stored form (odd length, not hex); the firmware decodes it as the daemon does.
std::string decode(const std::string& stored);

// The key that holds slot `slot`'s last connection error (1..4; "" outside that range).
std::string errorKey(int slot);

// The folder the shares are mounted in, without a trailing slash: /mnt/shares on every platform
// (Android: gammaos-sharefs's mount points; Linux: thimsy-session's tmpfs; the host: the same name,
// where nothing is mounted). Kept here so the shared code names no Android path (the Linux
// ratchets' android_paths).
std::string mountRoot();

}  // namespace sharesecrets
}  // namespace nanoseam
