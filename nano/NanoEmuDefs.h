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

// Emulator definitions (per_device_config_plan.md phase 0b; user_emulators_plan.md 1a's launch.linux
// block; LIBRARY-FORMAT.md 4.27; docs/linux/DECISIONS.md CU-EMU-DEFS). One JSON file per emulator says
// what the emulator is (kind), which Android packages it stands for, the systems and file types it
// opens, how Linux starts it (argv template, environment, the plane hook, display, SDL, rotation, the
// first frame's wait, how it is closed), which devices show it (OA-22), where its BIOS goes and where
// its settings are. The schema is linux/schema/emulator-def.schema.json; the shipped files are
// mods/emulators/*.json, installed in /usr/share/thimsy/emulators/.
//
// Pure: no Android or Linux platform code, no property reads (the caller passes the device facts and
// the safe-mode flag), so the host tests and every platform can use it. Files are read on demand, at
// Nano's start or when a caller asks, never per frame.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace android {
namespace nanoemudefs {

// Where the image's definitions are on Linux (LIBRARY-FORMAT.md 4.27, proposed path). The user's
// folder is the platform's to give (Linux: nanolinux::kUserDefinitionsDir).
inline constexpr const char* kImageDir = "/usr/share/thimsy/emulators";
// The one-boot safe mode (REG-SESSION's shared runtime key; SESSION-SYS publishes it): "1" while on.
inline constexpr const char* kSafeModeKey = "sys.thimsy.safe_mode";

// The schema version this reader takes.
constexpr int kSchema = 1;
// Limits no definition can loosen.
constexpr size_t kMaxFileBytes = 256 * 1024;
constexpr size_t kMaxFilesPerDir = 128;
constexpr size_t kMaxArgv = 64;
constexpr size_t kMaxEntries = 16;
constexpr size_t kMaxSharedFiles = 32;
constexpr int kMaxFirstFrameS = 300;

enum class Kind { RetroArch, Standalone, Port, App };
enum class Origin { Image, User };
// How the overlay's plane hook reaches the game (docs/linux/overlay.md 4): LD_PRELOAD'ed, linked into
// the program (RetroArch, Thimsy's SDL), or not at all (the emulator's own menu stays the only one).
enum class Hook { Preload, Linked, None };
// Where the game draws: bare KMS (the v1 path) or a Wayland compositor (O7, later).
enum class Display { Kms, Wayland };
// The first step of a close: SIGTERM to the game's group, RetroArch's QUIT network command, or a key
// the emulator quits on. The session's SIGKILL after the grace is always the last step.
enum class CloseStep { Sigterm, RetroarchQuit, Key };

// One setting a config rotation writes: `key` = `value` in the ini file's [`section`].
struct RotationSetting {
    std::string section;
    std::string key;
    std::string value;
};

struct Rotation {
    // How a portrait panel is turned for this game: "none" (the emulator turns it itself or needs
    // nothing), "sdl" (Thimsy's SDL rotation contract), "hook" (the plane hook's final pass),
    // "config" (the emulator's own rotation setting, written before each launch: `file`, `values`;
    // W40-D2e, image definitions only). "sdl" may have `file` and `values` too: a program that could
    // turn itself as well, whose own setting is written as off (CU-APPS-TURN-5).
    std::string mode = "none";
    std::string file;   // the ini file the values go in, a template ("{config}" when not given)
    // The settings for each launch rotation (0, 90, 180, 270: counter-clockwise degrees, as
    // RetroArch's video_rotation and launch.json's rotation), every one given.
    std::map<int, std::vector<RotationSetting>> values;
};

struct Close {
    CloseStep step = CloseStep::Sigterm;
    std::string key;    // CloseStep::Key: the evdev key name (KEY_ESC)
    int graceMs = 3000; // this step's wait; then SIGTERM, 3 s more and the kill (thimsy-stage's ladder)
    // The program writes the end of a finished save only as it ends: Close Game too asks it to end and
    // waits while it works, up to 6 s (Android's nanoappctl::kCleanClosePackages; CU-CLOSE58-1).
    bool clean = false;
};

// One launch.linux entry.
struct LinuxLaunch {
    std::string id;                    // unique in the definition
    std::string name;                  // shown where a choice is offered ("" = the definition's)
    std::vector<std::string> systems;  // "" = the definition's
    std::vector<std::string> argv;     // argv[0] absolute; tokens may hold {placeholders}
    std::vector<std::pair<std::string, std::string>> env;   // in file order; values may hold placeholders
    std::string cwd;                   // "" = unchanged
    std::string core;                  // a RetroArch entry's core ("snes9x"); "" for any core
    std::string coreFile;              // a template with {core}: "{core}_libretro.so"
    bool frontendLibretro = false;     // takes systems.json's libretro-core launches (image only)
    std::vector<std::string> extensions;   // "" = the definition's
    Hook hook = Hook::Preload;
    // The entry named its hook. Linux's launch.json leaves "hook" out when it did not, so
    // thimsy-session's default for the kind applies (linked for RetroArch; W40-D15c, CU-W40-D15-3).
    bool hookStated = false;
    Display display = Display::Kms;
    bool sdl = false;                  // an SDL program (Thimsy's SDL: mappings, rotation, hook)
    Rotation rotation;
    int firstFrameTimeoutS = 20;       // the stage's wait for the first flip before it gives up
    Close close;
    std::string exitKey;               // the pad chord that quits it in-game ("hotkey+start"), "" none
};

struct BiosTarget {
    std::string slot;       // the BIOS installer's slot name: retroarch, ppsspp_font, scummvm, flycast
    std::string dir;        // where files go; may hold {card} (the card in use) and {home}
    std::string noCardDir;  // where they go with no card in use ("" = dir)
};

// Files an emulator keeps on the card, so they go with it to another device and to Android (the owner,
// 2026-12-28; LIBRARY-FORMAT.md 4.15; CU-CARD-FILES): saves, states, BIOS files, cheats. Read from an
// image definition only; the platform moves them and points the emulator at them.
struct SharedFiles {
    std::string local;     // where the emulator has them on Linux, absolute
    std::string card;      // where they are in the card's emulator_config/<cardFolder>; "" is that folder itself
    std::string pattern;   // only the plain files of `local` with such a name ("*.ram"); "" for all it holds
    bool link = true;      // `local` becomes a link to the card's folder; false: they are only moved there, and the
                           // program is told the folder (THIMSY_CARD_FILES) or finds it through another entry
    bool whole = false;    // each thing at the top of `local` is one save (a PSP save folder), never taken apart
};

// OA-22's per-device visibility: the definition's systems show on a device only when it may run it.
struct Devices {
    std::vector<std::string> families;     // empty = every family
    std::vector<std::string> notFamilies;  // never on these
    int minRamMb = 0;                      // 0 = any
};

struct Definition {
    std::string id;      // [a-z0-9][a-z0-9-]*, unique
    std::string name;
    std::string file;    // the file it came from
    std::string replaces;   // a user definition in a shipped one's place: the shipped one's file
    Origin origin = Origin::Image;
    Kind kind = Kind::Standalone;
    std::vector<std::string> packages;    // the Android packages it stands for (systems.json's launchPkg)
    std::vector<std::string> systems;     // ES-DE folder names, lower case
    std::vector<std::string> extensions;  // ".iso", lower case, with the dot
    bool extensionsFromCoreInfo = false;  // a RetroArch definition: each core's info file says
    std::string coreDir;                  // a RetroArch definition: the cores' folder
    std::string coreInfoDir;              // ... and their info files
    std::string configHome;               // the emulator's own folder ({home})
    std::string configMain;               // its main settings file ({config})
    std::string gameList;                 // "scummvm_ini": its games are its settings file's list
    std::vector<BiosTarget> bios;
    std::string cardFolder;            // its folder in the card's emulator_config ("ppsspp"); "" for none
    std::vector<SharedFiles> shared;   // what it keeps there
    Devices devices;
    bool browser = false;  // a web browser (kind app only): Nano lists it for Default Browser
                           // and its argv may hold {url} as a whole item (CU-BROWSER)
    std::string icon;      // its picture for Applications, an absolute path to a PNG; "" for none
                           // (CU-APP-ICONS): the image's under /usr, a user's there or in its own folder
    std::vector<LinuxLaunch> launch;
    std::vector<std::string> notes;  // what a user definition says that has no effect, and why
};

// What a device is, for Devices (the caller reads ro.thimsy.family and ro.thimsy.device.ram_mb).
struct DeviceFacts {
    std::string family;   // "" = not known: no family rule hides anything
    int ramMb = 0;        // 0 = not known: no RAM rule hides anything
};

struct LoadOptions {
    std::string root;   // every folder read under it ("" on the device)
    std::string imageDir = kImageDir;
    std::vector<std::string> userDirs;   // the user's own, imported (none by default)
    // Whether the platform's other reader of a user's file (thimsy-session) can read its text; false with
    // *why. Unset: not asked.
    std::function<bool(const std::string& text, std::string* why)> readable;
    // sys.thimsy.safe_mode is 1: only the image's definitions, and none of kind port (S-26b).
    bool safeMode = false;
};

struct LoadResult {
    std::vector<Definition> defs;      // the image's first, each folder in name order
    std::vector<std::string> errors;   // "<file>: <why>" for each file refused
    std::vector<std::string> notes;    // "<file>: <what>" for each thing of a loaded one that has no effect
};

// One definition's text. False with *error when it breaks a rule (the schema's and the code's:
// path limits, origin rules, placeholders). userDir: the folder a user definition came from; its
// program may be under <userDir>/<id>/ as well as in the image (/usr, /opt).
bool parse(const std::string& text, Origin origin, Definition* out, std::string* error,
           const std::string& userDir = std::string());

// Every *.json in the folders: a file that fails is left out and named in errors. A user definition is in
// a file named <id>.json. One with a shipped one's id takes its place in the list (the owner, 2026-12-22)
// once its program can start, and stands for the shipped one's packages as well, so what systems.json
// already names still finds it. The libretro frontend is never replaced: a user definition cannot take
// the core launches. Of two user definitions with one id, the first stays. A package another definition
// already stands for is left out of a user's, with a note.
LoadResult load(const LoadOptions& options);

// Lookups ("" or no match: nullptr). byPackage also takes the definition's id, and "emu:<id>"
// (LIBRARY-FORMAT.md 5's portable key).
const Definition* byId(const std::vector<Definition>& defs, const std::string& id);
const Definition* byPackage(const std::vector<Definition>& defs, const std::string& package);
// The RetroArch definition: the one whose entry takes systems.json's libretro-core launches.
const Definition* libretroFrontend(const std::vector<Definition>& defs);

bool visibleOn(const Definition& def, const DeviceFacts& facts);

// Its first entry's argv[0] (under root) is a regular file it may execute.
bool installed(const Definition& def, const std::string& root = std::string());

// The tokens with each {name} replaced from vars; false with *error for a placeholder vars lacks.
// Never through a shell: each token stays one argument.
bool expand(const std::string& token, const std::map<std::string, std::string>& vars, std::string* out,
            std::string* error);
bool argvFor(const LinuxLaunch& entry, const std::map<std::string, std::string>& vars, std::vector<std::string>* argv,
             std::string* error);
// The placeholders an argv or env value may use: the game's (file.path, file.dir, file.name,
// file.stem, file.content), the core's (core.path), the definition's (home, config, append) and the
// card's (card). A browser definition's argv may also hold {url} as a whole item: the page to open,
// one argument, dropped by argvFor when the launch has no URL (CU-BROWSER). knownPlaceholder does
// not name it: everywhere else {url} is refused.
bool knownPlaceholder(const std::string& name);

// A core's file name from an entry's template ("{core}_libretro.so" + "snes9x").
std::string coreFileName(const LinuxLaunch& entry, const std::string& core);
// The core's name from Nano's Android core path or any file the template could have made:
// "/data/.../snes9x_libretro_android.so" -> "snes9x"; "" when it names none.
std::string coreFromPath(const std::string& coreSo);

// A libretro core info file's value for `key` (its first `key = "value"` line, quotes taken off):
// false when it has none.
bool coreInfoValue(const std::string& infoText, const std::string& key, std::string* value);
// A libretro core info file's supported_extensions ("bin|cue|m3u") as ".bin", ".cue", ".m3u".
std::vector<std::string> parseCoreInfoExtensions(const std::string& infoText);
// The file types a definition opens: a RetroArch definition's for `core` from its info file (under
// root), else the definition's list. Read when asked; the caller keeps the answer.
std::vector<std::string> extensionsFor(const Definition& def, const std::string& core,
                                       const std::string& root = std::string());
// ".cue,.m3u": the form NanoDiscs' extsAccept reads.
std::string joinExtensions(const std::vector<std::string>& exts);

// sys.thimsy.safe_mode's value read as on ("1", "true", "on", "yes"; any case).
bool safeModeOn(const std::string& value);

const char* kindName(Kind kind);

}  // namespace nanoemudefs
}  // namespace android
