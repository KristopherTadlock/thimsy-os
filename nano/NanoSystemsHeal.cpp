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

#include "NanoSystemsHeal.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <set>
#include <utility>

#include "NanoEsdeSystemName.h"
#include "NanoJson.h"

namespace android {
namespace nanosys {

// The groups of folder names that are one system each (romFolderAliases), in lowercase.
static const char* const kGroups[] = {
        "nes,famicom",
        // Add-ons and enhanced games with catalog platforms of their own (each its own group, never
        // merged into the console's): Satellaview, Sufami Turbo, Super Game Boy, 64DD, Sega CD 32X.
        "snes,sfc,snesna,superfamicom", "satellaview,bsx", "sufami,sufamiturbo", "sgb,supergameboy",
        "gb,gameboy",
        "gbc,gameboycolor",
        "gba,gameboyadvance",
        "n64,nintendo64", "n64dd,64dd",
        "nds,ds,nintendods",
        "genesis,megadrive,md,megadrivejp",
        "mastersystem,sms,master",
        "gamegear,gg",
        "psx,ps1,playstation,psone",
        "psp,playstationportable",
        "dreamcast,dc",
        "ngp",
        "ngpc",
        "pico8,pico-8",
        "ps2,playstation2",
        "gc,gamecube,ngc",
        "wii", "wiiu",
        "3ds,n3ds,nintendo3ds",
        "switch", "ps3,playstation3", "psvita,vita",
        "saturn,segasaturn,saturnjp",
        "segacd,megacd,megacdjp",
        "sega32x,sega32xjp,sega32xna,32x", "segacd32x,sega32xcd",
        "sg-1000,sg1000",
        // SuperGrafx and ZX81 games need cores of their own (mednafen_supergrafx, 81).
        "pcengine,tg16,pce,turbografx16", "supergrafx",
        "pcenginecd,tg-cd,pcecd,tgcd",
        // FBNeo runs Neo Geo carts from neogeo; Neo Geo CD discs need a CD core, so they stay apart.
        // FBNeo takes a disc for a Neo Geo CD one only from a folder named neocd.
        "neogeo", "neogeocd,neogeocdjp,neocd",
        "wonderswan,ws", "wonderswancolor,wsc",
        "atari2600,a2600", "atari5200", "atari7800",
        "atarilynx,lynx", "atarijaguar,jaguar", "atarijaguarcd,jaguarcd", "atarist,ast",
        "msx,msx1,msx2", "msxturbor,turbor", "spectravideo,svi", "colecovision,coleco", "intellivision,intv",
        "vectrex", "virtualboy,vb",
        // Keep distinct arcade platforms in their OWN groups so a per-board system (e.g. CPS1) does
        // not scan every other arcade folder and auto-add does not collapse them into one system.
        // "arcade" stays a synonym of MAME (the generic catch-all folder name); FBNeo keeps its FBA
        // alias; each CP System board is on its own.
        "arcade,mame,mame2003,mame2010",
        "fbneo,fba",
        // Vertical (TATE) arcade sets kept apart from the rest: VERTICAL / VARCADE (Anbernic
        // sets), TATE (Brick set), TateGame (MagicX sets). Their own catalog platform "Arcade
        // (Vertical)" (varcade) so they auto-add and name as such instead of folding into MAME.
        "varcade,vertical,tate,tategame,verticalarcade",
        "cps1", "cps2", "cps3", "stv", "naomi2", "model2", "model3", "triforce",
        "namcops2,namco2x6,namco246", "laserdisc,daphne",
        "c64,commodore64", "c128,commodore128", "amiga", "amigacd32,cd32", "cdtv", "amstradcpc,cpc", "gx4000",
        "zxspectrum,spectrum", "zx81", "atari800,atarixe,atari8bit,a800", "macintosh,mac", "appleii,apple2",
        "moto,to8,thomson", "scv,supercassettevision", "crvision,creativision", "cdi,cdimono1",
        "windows", "windows3x,win3x", "windows9x,win9x", "flash,swf", "openbor", "symbian", "vircon32",
        "zmachine,infocom", "lutro", "chailove", "vpinball,visualpinball", "ags", "rpgmaker,easyrpg",
        "scummvm", "ports", "dos,pc", "fds", "naomi,naomigd", "atomiswave", "pokemini",
        "channelf", "odyssey2,videopac", "x68000,x68k",
        "supervision,watara", "gameandwatch,gw", "3do",
        // Systems MAME4droid plays (ES-DE's folder first, then the MAME driver's name where it differs).
        "adam,colecoadam", "apple2gs,appleiigs", "archimedes,acornarchimedes", "astrocde,astrocade",
        "atom,acornatom", "coco,tandycoco", "dragon32,dragon,dragon64,tanodragon", "electron,acornelectron",
        "fm7,fm77av", "fmtowns,fmtownsmarty,fmtmarty", "gamate", "gamecom", "gmaster,gamemaster", "oric,orica",
        "pv1000", "samcoupe", "supracan,superacan", "ti99,ti994a,ti99_4a", "trs-80,trs80,trs_80", "vsmile",
        "studio2", "advision,adventurevision", "apf,apfm1000", "microvision,microvsn",
};

std::vector<std::string> romFolderAliases(const std::string& romDir) {
    auto low = [](const std::string& in) {
        std::string o; for (char c : in) o += (char)((c >= 'A' && c <= 'Z') ? c + 32 : c); return o;
    };
    std::string lower = low(romDir);
    std::vector<std::string> out; out.push_back(romDir);
    for (const char* g : kGroups) {
        std::vector<std::string> toks; std::string t;
        for (const char* p = g; ; p++) {
            if (*p == ',' || *p == '\0') { if (!t.empty()) toks.push_back(t); t.clear(); if (!*p) break; }
            else t += (char)((*p >= 'A' && *p <= 'Z') ? *p + 32 : *p);
        }
        bool match = false; for (auto& tk : toks) if (tk == lower) { match = true; break; }
        if (!match) continue;
        for (auto& tk : toks) {
            if (tk == lower) continue;
            bool dup = false; for (auto& o : out) if (low(o) == tk) { dup = true; break; }
            if (!dup) out.push_back(tk);
        }
    }
    return out;
}

bool isSystemFolder(const std::string& folder) {
    std::string name;
    for (char c : folder) name += (char)((c >= 'A' && c <= 'Z') ? c + 32 : c);
    if (name.empty() || name.find(',') != std::string::npos) return false;
    for (const char* g : kGroups)
        for (const char* p = strstr(g, name.c_str()); p; p = strstr(p + 1, name.c_str())) {
            const char after = p[name.size()];
            if ((p == g || p[-1] == ',') && (after == '\0' || after == ',')) return true;
        }
    return false;
}

int platformForFolder(const std::string& folder, const std::vector<std::string>& platformIds) {
    std::vector<std::string> names;
    for (const auto& a : romFolderAliases(folder)) {
        std::string l = a;
        for (auto& ch : l) if (ch >= 'A' && ch <= 'Z') ch = (char)(ch + 32);
        names.push_back(l);
    }
    for (size_t i = 0; i < platformIds.size(); i++)
        if (platformIds[i] == names[0]) return (int)i;
    for (size_t i = 0; i < platformIds.size(); i++)
        for (const auto& n : names)
            if (platformIds[i] == n) return (int)i;
    return -1;
}

int autoAddPlatform(const std::string& folder, const std::vector<std::string>& platformIds) {
    const int known = platformForFolder(folder, platformIds);
    if (known >= 0) return known;
    static const std::pair<const char*, const char*> kNames[] = {
        {"ps", "psx"}, {"fc", "nes"}, {"amiga600", "amiga"}, {"amiga1200", "amiga"},
        {"mark3", "mastersystem"}, {"cps", "arcade"},
    };
    for (const auto& n : kNames)
        if (strcasecmp(folder.c_str(), n.first) == 0) return platformForFolder(n.second, platformIds);
    return -1;
}

const std::vector<std::string>& splitOffFolders() {
    static const std::vector<std::string> kFolders = {
        "satellaview", "bsx", "sufami", "sufamiturbo", "sgb", "supergameboy", "n64dd", "64dd",
        "neogeocd", "neogeocdjp", "neocd", "supergrafx", "zx81", "segacd32x", "sega32xcd",
        "msxturbor", "turbor", "spectravideo", "svi", "c128", "commodore128", "amigacd32", "cd32",
        "atarijaguarcd", "jaguarcd", "cdtv", "gx4000",
    };
    return kFolders;
}

bool folderHasRom(const std::string& path, const std::string& ownExts, const std::string& moreExts) {
    auto low = [](std::string v) {
        for (auto& c : v) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        return v;
    };
    auto split = [&low](const std::string& list) {
        std::vector<std::string> out;
        std::string t;
        for (char c : list) {
            if (c == ',') { if (!t.empty()) out.push_back(low(t)); t.clear(); }
            else t += c;
        }
        if (!t.empty()) out.push_back(low(t));
        return out;
    };
    const std::vector<std::string> own = split(ownExts);
    const std::vector<std::string> any = split(mergeExts(mergeExts(ownExts, moreExts), ".zip,.7z,.chd"));
    auto fileMatches = [&low](const char* nm, const std::vector<std::string>& exts) {
        const char* dot = strrchr(nm, '.');
        if (!dot) return false;
        const std::string e = low(dot);
        for (const auto& x : exts) if (x == e) return true;
        return false;
    };
    // Folder by folder, a level at a time and in name order, so the answer is not the file system's order.
    // What counts is what the ROM scan lists (scanSystemDir): no hidden name, no link, no folder named like a game.
    int folders = 200, entries = 8800;
    std::vector<std::string> level = {path};
    for (int depth = 0; depth <= 2 && !level.empty(); depth++) {
        std::vector<std::string> next;
        for (const auto& dir : level) {
            if (folders-- <= 0 || entries <= 0) return false;
            DIR* d = opendir(dir.c_str());
            if (!d) continue;
            int here = depth == 0 ? 4000 : 400;   // a folder of pictures leaves some for the others
            for (struct dirent* de; here > 0 && entries > 0 && (de = readdir(d)) != nullptr;) {
                if (de->d_name[0] == '.') continue;
                here--;
                entries--;
                const std::string full = dir + "/" + de->d_name;
                bool isDir = de->d_type == DT_DIR, isFile = de->d_type == DT_REG;
                struct stat st;
                if (de->d_type == DT_UNKNOWN && lstat(full.c_str(), &st) == 0) {
                    isDir = S_ISDIR(st.st_mode);
                    isFile = S_ISREG(st.st_mode);
                }
                if (isDir) next.push_back(full);
                else if (isFile && fileMatches(de->d_name, depth < 2 ? any : own)) { closedir(d); return true; }
            }
            closedir(d);
        }
        std::sort(next.begin(), next.end());
        level.swap(next);
    }
    return false;
}

std::string mergeExts(const std::string& a, const std::string& b) {
    std::string out = a;
    for (size_t pos = 0; pos < b.size();) {
        const size_t end = std::min(b.find(',', pos), b.size());
        const std::string ext = b.substr(pos, end - pos);
        if (!ext.empty() && ("," + out + ",").find("," + ext + ",") == std::string::npos)
            out += (out.empty() ? "" : ",") + ext;
        pos = end + 1;
    }
    return out;
}

std::string autoAddExts(const std::string& platformExts) {
    static const char* const kCommon =
        ".nes,.fds,.unf,.unif,.sfc,.smc,.fig,.swc,.bs,.gb,.gbc,.gba,.agb,.n64,.z64,.v64,.ndd,.nds,.dsi,"
        ".md,.gen,.smd,.bin,.sms,.sg,.gg,.pce,.sgx,.cue,.ccd,.chd,.iso,.cdi,.gdi,.mdf,.mds,.img,.pbp,"
        ".cso,.m3u,.a26,.a78,.lnx,.ws,.wsc,.ngp,.ngc,.npc,.col,.int,.vec,.d64,.t64,.prg,.crt,.adf,.dsk,"
        ".rom,.p8,.32x,.gcm,.ciso,.rvz,.wbfs,.cas,.tap,.j64,.jag,.vb,.min,.sv,.gam,.pc2,.xiso,"
        // MAME4droid's computers and handhelds
        ".2mg,.uef,.csw,.ccc,.atm,.tgc,.rpk,.mgt,.sad,.d77,.d88,.t77,.ddp,.st2,.cmd,.dmk,.ssd,.dsd,.hfe,.td0,.imd,.ipf";
    return mergeExts(kCommon, platformExts);
}

// A folder name vold gives a volume: its file system's UUID (FAT and exFAT 1234-ABCD, NTFS sixteen hex
// digits, ext4 8-4-4-4-12), hex digits and '-' only, or the volume's id when it has no UUID
// (public:179,1). vold makes the folder before its file system check, which can take a while.
static bool isVolumeName(const std::string& n) {
    if (n.compare(0, 7, "public:") == 0) return n.size() > 7;
    return n.size() >= 4 && n.find_first_not_of("0123456789ABCDEFabcdef-") == std::string::npos;
}

// A path as /proc/self/mounts writes it: a space, tab, newline or backslash as \\ooo.
static std::string unescapeMountPath(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '\\' && i + 3 < s.size() && s[i + 1] >= '0' && s[i + 1] <= '3'
            && s[i + 2] >= '0' && s[i + 2] <= '7' && s[i + 3] >= '0' && s[i + 3] <= '7') {
            out += (char)((s[i + 1] - '0') * 64 + (s[i + 2] - '0') * 8 + (s[i + 3] - '0'));
            i += 3;
        } else {
            out += s[i];
        }
    }
    return out;
}

// The mount points of /proc/self/mounts' text: "<source> <mount point> <type> ...".
static std::set<std::string> mountPoints(const std::string& mounts) {
    std::set<std::string> points;
    for (size_t pos = 0; pos < mounts.size();) {
        size_t eol = mounts.find('\n', pos);
        if (eol == std::string::npos) eol = mounts.size();
        const size_t a = mounts.find(' ', pos);
        if (a != std::string::npos && a < eol) {
            size_t b = mounts.find(' ', a + 1);
            if (b == std::string::npos || b > eol) b = eol;
            points.insert(unescapeMountPath(mounts.substr(a + 1, b - a - 1)));
        }
        pos = eol + 1;
    }
    return points;
}

static const char kShown[] = "/storage/";   // where apps see a card or a drive

std::set<std::string> storageRoots(const std::string& mounts) {
    const std::set<std::string> points = mountPoints(mounts);
    std::set<std::string> out;
    for (const std::string& p : points) {
        for (const char* dir : {kShown, kShares}) {
            const size_t len = strlen(dir);
            if (p.compare(0, len, dir) != 0 || p.size() == len || p.find('/', len) != std::string::npos) continue;
            // A share is shown under /storage too: it is told once, as the share.
            if (dir == kShown && points.count(kShares + p.substr(len)) > 0) continue;
            out.insert(p);
        }
    }
    return out;
}

bool storageCame(const std::set<std::string>& before, const std::set<std::string>& now,
                 const std::vector<std::string>& folders) {
    for (const std::string& root : now) {
        if (before.count(root) > 0) continue;
        if (root.compare(0, strlen(kShown), kShown) == 0) return true;
        for (const std::string& f : folders)
            if (f == root || f.compare(0, root.size() + 1, root + "/") == 0) return true;
    }
    return false;
}

std::string driveNotServed(const std::string& mediaRw, const std::string& mounts) {
    const std::set<std::string> points = mountPoints(mounts);   // volume names have no spaces
    DIR* d = opendir(mediaRw.c_str());
    if (!d) return std::string();
    std::string waiting;
    for (struct dirent* de; waiting.empty() && (de = readdir(d)) != nullptr;) {
        const std::string name = de->d_name;
        if (name.empty() || name[0] == '.') continue;
        struct stat st;
        if (stat((mediaRw + "/" + name).c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        // A drive is a folder vold named after the volume (its file system's UUID: hex digits and '-')
        // or anything mounted there. A bare folder with another name is a mount point the vendor's init
        // makes and never mounts (the RG Cube's usbdisk, made at every boot): no drive, nothing to wait
        // for (drives52: it held back every ROM-folder seed, hakuX folder sync and split-folder repair).
        // Known, as before: a drive vold mounts but does not show apps (a USB stick it does not treat as
        // removable storage for apps) never gets its /storage mount and is waited for in vain.
        const bool mounted = points.count(mediaRw + "/" + name) > 0 || points.count("/mnt/media_rw/" + name) > 0;
        if (!mounted && !isVolumeName(name)) continue;
        if (points.count(kShown + name) == 0) waiting = name;
    }
    closedir(d);
    return waiting;
}

bool drivesServed(const std::string& mediaRw, const std::string& mounts) {
    return driveNotServed(mediaRw, mounts).empty();
}

std::vector<FoundFolder> findSplitOffFolders(const std::vector<std::string>& roots,
                                             const std::vector<std::string>& platformIds,
                                             const std::function<std::string(int)>& extsFor) {
    std::vector<FoundFolder> out;
    std::set<std::string> seen;
    for (const auto& root : roots) {
        DIR* d = opendir(root.c_str());
        if (!d) continue;
        int examined = 0;
        for (struct dirent* de; (de = readdir(d)) != nullptr && examined < 4000;) {
            if (de->d_name[0] == '.') continue;
            examined++;
            const std::string name = de->d_name;
            bool split = false;
            for (const auto& f : splitOffFolders())
                if (strcasecmp(f.c_str(), name.c_str()) == 0) { split = true; break; }
            if (!split) continue;
            const std::string full = root + "/" + name;
            struct stat st;
            if (stat(full.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) || !seen.insert(full).second) continue;
            const int pi = platformForFolder(name, platformIds);
            if (pi < 0 || !folderHasRom(full, extsFor(pi))) continue;
            out.push_back({name, full, pi});
        }
        closedir(d);
    }
    return out;
}

namespace {

std::string lowerAscii(const std::string& in) {
    std::string o = in;
    for (auto& ch : o) if (ch >= 'A' && ch <= 'Z') ch = (char)(ch + 32);
    return o;
}

// Whether two ids are one, the '-' of a catalog's written '_' as Nano once stored it ("trs-80", "trs_80").
bool sameId(std::string a, std::string b) {
    std::replace(a.begin(), a.end(), '-', '_');
    std::replace(b.begin(), b.end(), '-', '_');
    return a == b;
}

std::string trimSlashes(std::string p) {
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    return p;
}

std::string baseName(const std::string& path) {
    const std::string p = trimSlashes(path);
    const size_t sl = p.find_last_of('/');
    return sl == std::string::npos ? p : p.substr(sl + 1);
}

// Storage folders compare in any letter case.
bool sameOrInside(const std::string& a, const std::string& b) {
    const std::string x = lowerAscii(trimSlashes(a)), y = lowerAscii(trimSlashes(b));
    if (x.empty() || y.empty() || x[0] != '/' || y[0] != '/') return false;
    auto under = [](const std::string& in, const std::string& dir) {
        return in == dir || (in.size() > dir.size() && in.compare(0, dir.size(), dir) == 0
                             && (dir == "/" || in[dir.size()] == '/'));
    };
    return under(x, y) || under(y, x);
}

// The folder names a system's games are under: its id's and folder's groups, and its chosen folders'.
std::set<std::string> folderKeys(const SysCore& s) {
    std::set<std::string> keys;
    auto add = [&keys](const std::string& name) {
        if (name.empty()) return;
        for (const auto& a : romFolderAliases(name)) keys.insert(lowerAscii(a));
    };
    add(s.id);
    add(s.romDir);
    for (const auto& f : s.folders) add(baseName(f));
    return keys;
}

}  // namespace

bool sameSystem(const SysCore& a, const SysCore& b) {
    if (!a.id.empty() && a.id == b.id) return true;
    const auto ka = folderKeys(a), kb = folderKeys(b);
    for (const auto& k : ka)
        if (kb.count(k)) return true;
    const std::string ea = lowerAscii(esdesys::esdePlatformSystemName(a.romDir, a.shortname));
    if (!ea.empty() && ea == lowerAscii(esdesys::esdePlatformSystemName(b.romDir, b.shortname))) return true;
    for (const auto& fa : a.folders)
        for (const auto& fb : b.folders)
            if (sameOrInside(fa, fb)) return true;
    return false;
}

int systemOfFolder(const std::vector<SysCore>& systems, const std::string& path) {
    const std::string want = lowerAscii(trimSlashes(path)), name = lowerAscii(baseName(path));
    if (name.empty()) return -1;
    for (size_t i = 0; i < systems.size(); i++)
        for (const auto& f : systems[i].folders)
            if (lowerAscii(trimSlashes(f)) == want) return (int)i;
    for (size_t i = 0; i < systems.size(); i++)
        if (lowerAscii(systems[i].id) == name || lowerAscii(baseName(systems[i].romDir)) == name) return (int)i;
    return -1;
}

int autoAddExisting(const std::vector<SysCore>& systems, const std::string& path, const std::string& platformId) {
    const std::string name = lowerAscii(baseName(path)), platform = lowerAscii(platformId);
    if (platformForFolder(name, {platform}) < 0) {
        const int own = systemOfFolder(systems, path);
        if (own >= 0) return own;
    }
    auto plays = [&](const std::string& romDir) {
        for (const auto& a : romFolderAliases(romDir)) {
            const std::string alias = lowerAscii(a);
            if (alias == name || sameId(alias, platform)) return true;
        }
        return false;
    };
    for (size_t i = 0; i < systems.size(); i++)   // the platform's own before one with its alias
        if (lowerAscii(systems[i].id) == platform) return (int)i;
    for (size_t i = 0; i < systems.size(); i++)
        if (plays(systems[i].romDir)) return (int)i;
    const std::string want = lowerAscii(trimSlashes(path));
    for (size_t i = 0; i < systems.size(); i++) {
        const std::string first = esdesys::secondSystemOf(systems[i].romDir);
        if (first.empty() || !plays(first)) continue;
        for (const auto& f : systems[i].folders)
            if (lowerAscii(trimSlashes(f)) == want) return (int)i;
    }
    return -1;
}

std::string catalogSystemId(const std::string& platformId) {
    std::string id;
    for (char c : lowerAscii(platformId)) {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (c == '-' && !id.empty())) id += c;
        else if (!id.empty() && id.back() != '_') id += '_';
    }
    while (!id.empty() && id.back() == '_') id.pop_back();
    return id.empty() ? std::string("system") : id;
}

std::string uniqueSystemId(const std::string& id, const std::vector<std::string>& taken) {
    std::string out = id;
    for (int k = 2; std::any_of(taken.begin(), taken.end(), [&out](const std::string& t) { return sameId(t, out); }); k++)
        out = id + "_" + std::to_string(k);
    return out;
}

std::vector<SplitAdd> splitFolderAdds(const std::vector<SysCore>& systems, const std::vector<FoundFolder>& found,
                                      const std::vector<std::string>& platformIds) {
    std::vector<SplitAdd> out;
    for (const auto& f : found) {
        if (f.platform < 0 || f.platform >= (int)platformIds.size()) continue;
        SysCore c;
        c.id = c.romDir = c.shortname = platformIds[f.platform];
        c.folders = {f.path};
        bool scanned = false;
        for (const auto& s : systems)
            if (sameSystem(s, c)) { scanned = true; break; }
        if (scanned) continue;
        SplitAdd* add = nullptr;
        for (auto& a : out) if (a.platform == f.platform) { add = &a; break; }
        if (!add) { out.push_back({f.platform, {}}); add = &out.back(); }
        if (std::find(add->folders.begin(), add->folders.end(), f.path) == add->folders.end())
            add->folders.push_back(f.path);
    }
    return out;
}

std::vector<CoreRepair> staleCoreRepairs(const std::vector<SysCore>& systems, const std::vector<SysCore>& bundled,
                                         const std::vector<std::pair<std::string, std::string>>& builtinCores,
                                         const std::function<bool(const std::string&)>& coreInstalled) {
    std::vector<CoreRepair> out;
    for (size_t i = 0; i < systems.size(); i++) {
        const SysCore& s = systems[i];
        if (!s.builtin || !s.libretro || s.coreSo.empty()) continue;
        bool nanoDefault = false;
        for (const auto& d : builtinCores)
            if (d.first == s.id && d.second == s.coreSo) { nanoDefault = true; break; }
        if (!nanoDefault) continue;   // chosen by the user or the build
        const SysCore* b = nullptr;
        for (const auto& c : bundled)
            if (c.builtin && c.id == s.id) { b = &c; break; }
        if (!b || !b->libretro || b->coreSo.empty() || b->coreSo == s.coreSo) continue;
        if (coreInstalled(s.coreSo) || !coreInstalled(b->coreSo)) continue;
        out.push_back({i, b->coreSo});
    }
    return out;
}

std::vector<size_t> missingBundledSystems(const std::vector<SysCore>& systems, const std::vector<SysCore>& bundled) {
    std::vector<size_t> out;
    for (size_t i = 0; i < bundled.size(); i++) {
        const SysCore& b = bundled[i];
        if (!b.builtin || b.id.empty()) continue;
        bool there = false;
        for (const auto& s : systems)
            if (sameSystem(s, b)) { there = true; break; }
        if (!there) out.push_back(i);
    }
    return out;
}

std::string playerLabel(const std::string& name) {
    static const char kRa[] = "RetroArch 64 - ";   // also spelt "Retroarch 64 - " in the catalog
    if (strncasecmp(name.c_str(), kRa, sizeof(kRa) - 1) == 0) return name.substr(sizeof(kRa) - 1) + " (RetroArch)";
    return name;
}

// The names between open and the ')' after it, split at '|'; one with a backslash is no plain name.
static std::vector<std::string> regexNames(const std::string& rx, const std::string& open) {
    std::vector<std::string> out;
    const size_t a = rx.find(open);
    const size_t end = a == std::string::npos ? a : rx.find(')', a);
    if (end == std::string::npos) return out;
    for (size_t pos = a + open.size(); pos < end;) {
        const size_t bar = std::min(rx.find('|', pos), end);
        const std::string name = rx.substr(pos, bar - pos);
        if (!name.empty() && name.find('\\') == std::string::npos) out.push_back(name);
        pos = bar + 1;
    }
    return out;
}

std::string catalogExts(const std::string& playerRegex, const std::string& platformRegex) {
    const std::vector<std::string> left = regexNames(platformRegex, "(?<!");
    std::string all, out;
    for (const std::string& ext : regexNames(playerRegex, "(?:")) {
        all += (all.empty() ? "." : ",.") + ext;
        if (std::find(left.begin(), left.end(), ext) == left.end()) out += (out.empty() ? "." : ",.") + ext;
    }
    return out.empty() ? all : out;
}

bool datFilesAreGames(const std::set<std::string>& exts) {
    return exts.count(".dat") > 0 && (exts.count(".z1") > 0 || exts.count(".z3") > 0);
}

namespace {

// The package a catalog entry starts: what follows "-n ", up to its component's '/'.
std::string entryPackage(const CatalogEntry& e) {
    const size_t n = e.amArgs.find("-n ");
    if (n == std::string::npos) return std::string();
    const size_t end = e.amArgs.find_first_of(" /", n + 3);
    return e.amArgs.substr(n + 3, end == std::string::npos ? end : end - (n + 3));
}

// ".nds,.zip" as the catalog writes a player's file types ("" for none).
std::string playerRegexOf(const std::string& exts) {
    std::string names;
    for (size_t pos = 0; pos < exts.size();) {
        const size_t end = std::min(exts.find(',', pos), exts.size());
        const size_t from = pos < end && exts[pos] == '.' ? pos + 1 : pos;
        if (from < end) names += (names.empty() ? "" : "|") + exts.substr(from, end - from);
        pos = end + 1;
    }
    return names.empty() ? names : "^(.*)\\.(?:" + names + ")$";
}

// Whitespace-normalize an am string to single spaces (newlines/tabs -> space).
std::string normalizeWs(const std::string& in) {
    std::string s; bool sp = false;
    for (char c : in) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') { sp = true; }
        else { if (sp && !s.empty()) s += ' '; sp = false; s += c; }
    }
    return s;
}

}  // namespace

void addCatalogFile(const std::string& text, std::vector<CatalogEntry>* out) {
    njson::Value root;
    if (!njson::parse(text, &root) || !root.isObject()) return;
    const njson::Value* plat = root.find("platform");
    std::string platName = plat ? plat->getString("name") : "";
    std::string platRegex = plat ? plat->getString("acceptedFilenameRegex") : "";
    std::string platId = plat ? plat->getString("uniqueId") : "";
    const njson::Value* players = root.find("playerList");
    if (!players || !players->isArray()) return;
    for (const auto& pv : players->arr) {
        if (!pv.isObject()) continue;
        CatalogEntry e;
        e.platform = platName;
        e.platformId = platId;
        e.player = pv.getString("name");
        e.amArgs = normalizeWs(pv.getString("amStartArguments"));
        e.playerRegex = pv.getString("acceptedFilenameRegex");
        e.platformRegex = platRegex;
        if (e.player.empty() || e.amArgs.empty()) continue;
        // The catalog lists every libretro core up to three times (the
        // RetroArch / RetroArch 32 / RetroArch 64 player variants). Keep
        // ONLY the 64-bit build (com.retroarch.aarch64): nano's native
        // LibretroRunner dlopen()s aarch64 cores, so the universal and the
        // 32-bit variants are pure duplicates here (the single 32-bit-only
        // core in the whole set could never load anyway).
        {
            std::string pkg;
            size_t np = e.amArgs.find("-n ");
            if (np != std::string::npos) {
                size_t s = np + 3;
                size_t epos = e.amArgs.find_first_of(" /", s);
                pkg = e.amArgs.substr(s, epos == std::string::npos
                                             ? std::string::npos : epos - s);
            }
            if (pkg.rfind("com.retroarch", 0) == 0
                && pkg != "com.retroarch.aarch64") continue;
        }
        // Players are named "<uid> - <player>" in the catalog; the picker
        // label already leads with the platform display name, so drop the
        // redundant uid prefix ("ps2 - Aethersx2" -> "Aethersx2").
        if (!platId.empty() && e.player.size() > platId.size() + 3
            && strncasecmp(e.player.c_str(), platId.c_str(), platId.size()) == 0
            && e.player.compare(platId.size(), 3, " - ") == 0)
            e.player = e.player.substr(platId.size() + 3);
        out->push_back(std::move(e));
    }
}

void addOwnEmulator(std::vector<CatalogEntry>* catalog, const std::string& name, const std::string& package,
                    const std::vector<std::string>& packages, const std::string& system, const std::string& exts) {
    std::vector<std::string> ids;
    for (const CatalogEntry& e : *catalog) ids.push_back(lowerAscii(e.platformId));
    // The platform a system of that folder plays (NanoMenu::emuPlatformFor), else the auto-add's.
    const std::string low = lowerAscii(system);
    auto known = [&ids](const std::string& id) {
        const auto it = std::find(ids.begin(), ids.end(), id);
        return id.empty() || it == ids.end() ? -1 : (int)(it - ids.begin());
    };
    int first = known(low);
    if (first < 0) first = known(esdesys::emuCatalogAlias(low));
    if (first < 0) first = autoAddPlatform(low, ids);

    CatalogEntry own;
    own.player = name;
    own.amArgs = "-n " + package;
    own.playerRegex = playerRegexOf(exts);
    if (first < 0) {
        own.platformId = low;
        own.platform = esdesys::esdeSystemFullName(low);
        if (own.platform.empty()) own.platform = low;
        catalog->push_back(std::move(own));
        return;
    }
    const std::string id = ids[first];
    own.platform = (*catalog)[first].platform;
    own.platformId = (*catalog)[first].platformId;
    own.platformRegex = (*catalog)[first].platformRegex;

    std::string all;   // the platform's file types
    bool listed = false;
    std::vector<CatalogEntry> out;
    for (size_t i = 0; i < catalog->size(); i++) {
        CatalogEntry& e = (*catalog)[i];
        if (ids[i] == id) {
            all = mergeExts(all, catalogExts(e.playerRegex, e.platformRegex));
            const std::string pkg = entryPackage(e);
            if (pkg == package || std::find(packages.begin(), packages.end(), pkg) != packages.end()) {
                if (listed) continue;   // the same app started another way: one program here
                listed = true;
                e.player = name;
                if (!own.playerRegex.empty()) e.playerRegex = own.playerRegex;
            }
        }
        out.push_back(std::move(e));
    }
    if (!listed) {
        if (own.playerRegex.empty()) own.playerRegex = playerRegexOf(all);
        out.push_back(std::move(own));
    }
    catalog->swap(out);
}

bool sameEmulator(const SeededLaunch& a, const SeededLaunch& b) {
    return a.libretro == b.libretro && (a.libretro ? a.coreSo == b.coreSo : a.packageName == b.packageName);
}

const SeededLaunch& recentLaunch(const SeededLaunch& recorded, const SeededLaunch* system, const SeededLaunch* own) {
    if (own) return *own;
    if (system && !(system->launchPkg.empty() && system->coreSo.empty())) return *system;
    return recorded;
}

int activeRow(const std::vector<SeededLaunch>& rows, const SeededLaunch& own) {
    int first = -1;
    for (size_t i = 0; i < rows.size(); i++) {
        if (!sameEmulator(rows[i], own)) continue;
        if (own.libretro || rows[i].launchIntent == own.launchIntent) return (int)i;
        if (first < 0) first = (int)i;
    }
    return first;
}

std::vector<size_t> playerChoices(const std::vector<Player>& players, const std::function<bool(const Player&)>& runs,
                                  bool* noneReady) {
    std::vector<size_t> ready, all;
    for (size_t i = 0; i < players.size(); i++) {
        all.push_back(i);
        if (runs(players[i])) ready.push_back(i);
    }
    *noneReady = ready.empty();
    std::vector<size_t> order = *noneReady ? all : ready;
    std::stable_sort(order.begin(), order.end(), [&players](size_t a, size_t b) {
        // By the launch, not the name: the catalog also spells it "Retroarch 64 - ...".
        if (players[a].libretro != players[b].libretro) return players[a].libretro;
        return strcasecmp(playerLabel(players[a].name).c_str(), playerLabel(players[b].name).c_str()) < 0;
    });
    return order;
}

int playerRepair(const SysCore& system, const std::vector<Player>& players,
                 const std::function<bool(const std::string&)>& coreInstalled,
                 const std::function<bool(const std::string&)>& packageInstalled) {
    if (system.builtin) return -1;
    if (system.libretro ? system.coreSo.empty() : system.package.empty()) return -1;   // not a catalog player
    bool catalogs = false;
    for (const auto& p : players)
        if (p.libretro == system.libretro && (p.libretro ? p.coreSo == system.coreSo : p.package == system.package)) {
            catalogs = true;
            break;
        }
    if (!catalogs) return -1;
    if (system.libretro ? coreInstalled(system.coreSo) : packageInstalled(system.package)) return -1;
    return firstPlayerThatRuns(players, coreInstalled, packageInstalled);
}

int firstPlayerThatRuns(const std::vector<Player>& players,
                        const std::function<bool(const std::string&)>& coreInstalled,
                        const std::function<bool(const std::string&)>& packageInstalled) {
    auto runs = [&](const Player& p) {
        if (p.libretro) return !p.coreSo.empty() && coreInstalled(p.coreSo);
        return !p.package.empty() && packageInstalled(p.package);
    };
    bool noneReady = true;
    const std::vector<size_t> order = playerChoices(players, runs, &noneReady);
    return noneReady || order.empty() ? -1 : (int)order[0];
}

void keepCardLaunchFields(njson::Value* mine, const njson::Value& card) {
    if (!mine || !mine->isObject() || !card.isObject()) return;
    static const char* const kLaunchFields[] = {"launchType", "coreSo", "package", "launchArgs", "intentTemplate"};
    for (const char* k : kLaunchFields) {
        if (const njson::Value* v = card.find(k)) {
            mine->set(k) = *v;
            continue;
        }
        auto& m = mine->obj;
        m.erase(std::remove_if(m.begin(), m.end(),
                               [k](const std::pair<std::string, njson::Value>& kv) { return kv.first == k; }),
                m.end());
    }
}

std::vector<size_t> cardSystems(const std::vector<bool>& deviceOnly) {
    std::vector<size_t> out;
    for (size_t i = 0; i < deviceOnly.size(); i++)
        if (!deviceOnly[i]) out.push_back(i);
    return out;
}

bool deviceOnlyIsCards(bool samePlatform, bool sameRomDir) { return samePlatform || sameRomDir; }

int shownByCard(const std::string& ownId, const std::vector<std::string>& cardIds, const std::vector<bool>& same) {
    int first = -1;
    for (size_t i = 0; i < cardIds.size() && i < same.size(); i++) {
        if (!same[i]) continue;
        if (cardIds[i] == ownId) return (int)i;
        if (first < 0) first = (int)i;
    }
    return first;
}

static std::string folderKey(const std::string& f) {
    std::string k = f;
    while (k.size() > 1 && k.back() == '/') k.pop_back();
    return k;
}

std::vector<std::string> foldersNotScanned(const std::vector<std::string>& folders,
                                           const std::vector<std::string>& scanned) {
    std::set<std::string> have, seen;
    for (const auto& s : scanned) have.insert(folderKey(s));
    std::vector<std::string> out;
    for (const auto& f : folders) {
        const std::string k = folderKey(f);
        if (k.empty() || have.count(k) || !seen.insert(k).second) continue;
        out.push_back(f);
    }
    return out;
}

bool inFolder(const std::string& path, const std::string& folder) {
    const std::string f = folderKey(folder), p = folderKey(path);
    if (f.empty()) return false;
    if (p == f) return true;
    const std::string dir = f == "/" ? f : f + "/";
    return p.compare(0, dir.size(), dir) == 0;
}

std::vector<std::pair<size_t, std::string>> deviceOnlyViewIds(const std::vector<LocalSystem>& local,
                                                              const std::vector<std::string>& cardIds) {
    std::set<std::string> shown(cardIds.begin(), cardIds.end());   // the ids the view has so far
    std::set<std::string> taken = shown;   // what a view id must not be: every id stored, and those given
    for (const auto& l : local) taken.insert(l.id);
    std::vector<std::pair<size_t, std::string>> out;
    for (size_t i = 0; i < local.size(); i++) {
        if (!local[i].deviceOnly || local[i].cards) continue;   // the card's entry shows one that is its own
        std::string id = local[i].id;
        if (shown.count(id)) {
            const std::string base = id;
            for (int k = 2; taken.count(id); k++) id = base + "_" + std::to_string(k);
            taken.insert(id);
        }
        shown.insert(id);
        out.emplace_back(i, id);
    }
    return out;
}

static std::string asciiLower(const std::string& s) {
    std::string o = s;
    for (auto& c : o) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    return o;
}

std::string distinctName(const std::string& name, const std::vector<std::string>& taken) {
    std::set<std::string> have;
    for (const auto& t : taken) have.insert(asciiLower(t));
    if (!have.count(asciiLower(name))) return name;
    for (int k = 2;; k++) {
        const std::string n = name + " " + std::to_string(k);
        if (!have.count(asciiLower(n))) return n;
    }
}

std::vector<std::string> deviceOnlyViewNames(const std::vector<std::string>& cardNames,
                                             const std::vector<std::string>& ownNames) {
    std::vector<std::string> shown = cardNames, out;
    for (const auto& n : ownNames) {
        out.push_back(distinctName(n, shown));
        shown.push_back(out.back());
    }
    return out;
}

bool iconFileUsed(const std::string& path, const std::vector<std::string>& refs) {
    const std::string ref = "file:" + path;
    return std::find(refs.begin(), refs.end(), ref) != refs.end();
}

std::string iconFileFor(const std::string& dir, const std::string& id, const std::vector<std::string>& refs) {
    std::string path = dir + "/" + id + ".png";
    for (int k = 2; iconFileUsed(path, refs); k++) path = dir + "/" + id + "_" + std::to_string(k) + ".png";
    return path;
}

bool labelImportReads(const LabelImport& state, const std::string& folder) {
    return !state.retryOnly || std::find(state.retry.begin(), state.retry.end(), folder) != state.retry.end();
}

LabelImport labelImportAfter(const LabelImport& state, const std::vector<std::string>& unreadable, bool* done) {
    LabelImport next;
    next.retryOnly = true;
    for (const auto& f : unreadable)
        if (labelImportReads(state, f)) next.retry.push_back(f);
    std::sort(next.retry.begin(), next.retry.end());
    next.retry.erase(std::unique(next.retry.begin(), next.retry.end()), next.retry.end());
    if (done) *done = next.retry.empty();
    return next;
}

std::map<std::string, ImageDefault>::const_iterator findImageDefault(
    const std::map<std::string, ImageDefault>& defaults, const std::string& romDir, const std::string& id) {
    auto it = defaults.find(romDir);
    if (it == defaults.end()) it = defaults.find(id);
    for (const std::string* uid : {&romDir, &id}) {
        if (it != defaults.end()) return it;
        it = std::find_if(defaults.begin(), defaults.end(),
                          [uid](const auto& d) { return esdesys::emuCatalogPlatformOf(d.first, *uid); });
    }
    const std::string first = it == defaults.end() ? esdesys::secondSystemOf(romDir) : std::string();
    return first.empty() ? it : findImageDefault(defaults, first, first);
}

int imageDefaultPlayer(const std::map<std::string, ImageDefault>& defaults, const std::string& uid,
                       const std::vector<Player>& players) {
    auto it = findImageDefault(defaults, uid, uid);
    if (it == defaults.end() && !uid.empty()) {
        const std::vector<std::string> platform = {asciiLower(uid)};
        it = std::find_if(defaults.begin(), defaults.end(),
                          [&platform](const auto& d) { return platformForFolder(d.first, platform) == 0; });
    }
    if (it == defaults.end()) return -1;
    const ImageDefault& d = it->second;
    for (size_t i = 0; i < players.size(); i++) {
        const Player& p = players[i];
        if (d.coreSo.empty() ? !p.libretro && p.package == d.package : p.libretro && p.coreSo == d.coreSo)
            return (int)i;
    }
    return -1;
}

int autoAddPlayer(const std::map<std::string, ImageDefault>& defaults, const std::string& uid,
                  const std::vector<Player>& ready) {
    const int pick = imageDefaultPlayer(defaults, uid, ready);
    return pick >= 0 ? pick : ready.empty() ? -1 : 0;
}

void applyImageDefault(const ImageDefault& d, SeededLaunch* out) {
    out->libretro = !d.coreSo.empty();
    out->coreSo = d.coreSo;
    out->packageName = out->launchPkg = out->libretro ? std::string() : d.package;
    out->launchIntent = out->libretro ? std::string() : d.intent;
    out->launchArgs.clear();
}

void takeImageDefaults(std::vector<SeededLaunch>* systems,
                       const std::map<std::string, ImageDefault>& defaults) {
    for (SeededLaunch& s : *systems) {
        const auto it = findImageDefault(defaults, s.romDir, s.id);
        if (it != defaults.end()) applyImageDefault(it->second, &s);
    }
}

std::map<std::string, ImageDefault> imageDefaultsOf(const std::vector<SeededLaunch>& systems) {
    std::map<std::string, ImageDefault> out;
    for (const SeededLaunch& s : systems) {
        const std::string& key = s.romDir.empty() ? s.id : s.romDir;
        if (key.empty()) continue;
        if (!s.launchPkg.empty()) out.emplace(key, ImageDefault{std::string(), s.launchPkg, s.launchIntent});
        else if (s.libretro && !s.coreSo.empty()) out.emplace(key, ImageDefault{s.coreSo, std::string(), std::string()});
    }
    return out;
}

FileLock::FileLock(const std::string& path) {
    mFd = open(path.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (mFd < 0) return;
    int r;
    while ((r = flock(mFd, LOCK_EX)) != 0 && errno == EINTR) {}
    mHeld = r == 0;
}

FileLock::~FileLock() {
    if (mFd >= 0) close(mFd);   // releases the lock
}

}  // namespace nanosys
}  // namespace android
