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

// Syncthing's platform parts (SYNCTHING; docs/linux/DECISIONS.md CU-SYNCTHING): where the daemon
// is, where its config lives, where new folders go by default, and how a folder the user picks
// becomes a path the daemon can use. Everything else (the REST client, the screens, the keys
// persist.gammaos.syncthing.enabled and sys.gammaos.syncthing.restart) is shared code:
// NanoSyncthing.cpp and NanoMenuSyncthing.cpp.
//
//   firmware  As before the seam, verbatim: init starts /system/bin/syncthing (syncthing.rc) as
//             system with the media_rw groups, home /data/misc/syncthing. The daemon runs outside
//             the app sandbox, so a folder must be on a raw storage mount: internal storage is
//             /data/media/<user>/..., a removable card /mnt/media_rw/<volume>/... (what vold mounts
//             under the FUSE views at /storage). New folders go to /data/media/0/Syncthing, and a
//             folder Nano makes is media_rw:media_rw with the setgid bit, as internal storage is.
//   linux     thimsy-session's Syncthing module starts the daemon from the Syncthing pack
//             (/storage/thimsy/packs/syncthing.erofs, OQ-SYNCTHING, OA-83), home
//             /storage/.config/thimsy/syncthing. Drives are mounted at /storage/<id> with no FUSE
//             layer, so /storage paths are used as they are (/mnt/media_rw/<id> and /data/media/0
//             are only links there, and the daemon's own mount namespace does not show them). New
//             folders go to the boot card's games drive (<drive>/Syncthing), else internal storage.
//   host      Linux's path rules in the headless jail; installed when the jail's pack file is there.
//
// Any thread. None blocks: installed() and the folder rules are a stat or two; defaultFolderRoot()
// reads Linux's volume list, which is cached until the session's serial key changes.
#pragma once

#include <string>

namespace nanoseam {
namespace syncthingpaths {

// Whether this image can run the daemon at all (the Settings > Syncthing root shows "Not Installed"
// otherwise). Firmware: /system/bin/syncthing exists (existence only: nano may not execute it under
// SELinux). Linux: the Syncthing pack is on the card; the session mounts it when Syncthing is
// turned on.
bool installed();

// The daemon's config.xml, which holds the REST API key.
std::string configXml();

// The folder a new folder is put in by default ("<root>/<label>"), without a trailing slash.
std::string defaultFolderRoot();

// The name a freshly made config gives this device: the daemon takes the hostname. Android's is
// "localhost", Linux's the image's hostname ("thimsy"). The client renames a device that still has
// it to the product model, once.
std::string factoryDeviceName();

// Whether a path has a ".." part. Such a folder is refused on every platform before the rules below:
// they look at a path's beginning, and ".." would lead out of the place they allowed.
inline bool climbs(const std::string& path) {
    for (size_t at = 0; at <= path.size();) {
        size_t end = path.find('/', at);
        if (end == std::string::npos) end = path.size();
        if (end - at == 2 && path.compare(at, 2, "..") == 0) return true;
        at = end + 1;
    }
    return false;
}

// The folder name for a label another device offered (its folder's id when the label has nothing
// usable): one path part that FAT and exFAT take too, never hidden, "." or "..".
inline std::string folderNameFor(const std::string& label, const std::string& id) {
    for (const std::string* from : {&label, &id}) {
        std::string name;
        for (char c : *from) {
            const unsigned char u = (unsigned char)c;
            const bool bad = u < 0x20 || u == 0x7f || std::string("/\\:*?\"<>|").find(c) != std::string::npos;
            name += bad ? '_' : c;
        }
        name.erase(0, name.find_first_not_of(" ."));   // all of it when there is nothing else
        if (name.size() > 120) {
            size_t cut = 120;
            while (cut > 0 && ((unsigned char)name[cut] & 0xC0) == 0x80) cut--;   // a whole UTF-8 character
            name.resize(cut);
        }
        while (!name.empty() && (name.back() == ' ' || name.back() == '.')) name.pop_back();
        if (!name.empty()) return name;
    }
    return "folder";
}

// The path the daemon is given for a folder the user picked or typed: the raw storage path on the
// firmware, the path as it is on Linux (with the links resolved: /sdcard, /storage/self/primary,
// /data/media/<u>, /mnt/user/<u>/emulated/<u> and /mnt/media_rw/<id> to /storage/...). Repeated
// slashes are collapsed and a trailing one dropped. Anything else is returned as it is.
std::string canonicalFolderPath(const std::string& path);

// Whether the canonical path is a place the daemon may sync: the user's internal storage, or a
// removable drive.
bool isSupportedFolderPath(const std::string& path);

// Whether the canonical path is on a removable drive (FAT and exFAT keep no permission bits, and a
// pulled card leaves the folder missing until the next rescan).
bool isRemovableFolderPath(const std::string& path);

// Makes the missing tail of `path` (an existing folder is left exactly as it is) so the daemon can
// write into it. Firmware: mode 02775 and media_rw:media_rw. Linux: mode 0775; the daemon runs as
// Nano's user, so what Nano makes is the daemon's.
void prepareFolderDir(const std::string& path);

// Why the service is not running, in English, when the platform knows and Syncthing is switched
// on: "" on the firmware (init says nothing); Linux: what the session's Syncthing module published
// in sys.thimsy.syncthing.error ("" while it runs or starts).
std::string serviceProblem();

}  // namespace syncthingpaths
}  // namespace nanoseam
