/*
 * Copyright (C) 2026 GammaOS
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

// The pictures a game of the platform's own gamelist brings with it (Linux's PortMaster ports: a cover, a
// screenshot, both in the port's own folder below the gamelist's). The gamelist and the folders are other
// people's packages: a picture counts only while it is a file inside the gamelist's folder, links followed.
// Nothing here writes. Header only, plain POSIX, host-tested (test/unit/NanoPlatformArt_test.cpp).
#pragma once

#include <dirent.h>
#include <limits.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/stat.h>

#include <string>
#include <unordered_map>

namespace android {
namespace platformart {

struct Art {
    std::string cover;        // the game's box art, "" for none: its cover, else its gamelist's picture, else its screenshot
    std::string screenshot;   // "" for none
    unsigned long long stamp = 0;   // changes when either file does
    bool operator==(const Art& o) const {
        return cover == o.cover && screenshot == o.screenshot && stamp == o.stamp;
    }
};

// Looks for the pictures of the games of one gamelist, on the ROM scan's thread.
class Finder {
public:
    explicit Finder(const std::string& gamelist) {
        const size_t sl = gamelist.find_last_of('/');
        if (sl == std::string::npos || sl == 0) return;
        mDir = gamelist.substr(0, sl);
        mReal = realOf(mDir);
    }

    // rom: a game below the gamelist's folder. image: its <image> there, "" for none.
    Art find(const std::string& rom, const std::string& image) {
        Art art;
        if (mReal.size() < 2 || !below(rom, mDir)) return art;
        const std::string rel = relative(image);
        Picture cover, shot;
        const Picture named = picture(rel);
        // The game's folder: the one its picture is in, else the one with the game's name.
        const size_t sl = rel.find('/');
        for (const std::string& folder : {sl == std::string::npos ? std::string() : rel.substr(0, sl), folderNamedFor(rom)}) {
            if (folder.empty()) continue;
            if (cover.path.empty()) cover = oneOf(folder + "/cover");
            if (shot.path.empty()) shot = oneOf(folder + "/screenshot");
        }
        if (shot.path.empty() && isScreenshot(named.path)) shot = named;
        if (cover.path.empty()) cover = named.path.empty() ? shot : named;
        art.cover = cover.path;
        art.screenshot = shot.path;
        art.stamp = cover.stamp * 31 + shot.stamp;
        return art;
    }

private:
    struct Picture {
        std::string path;
        unsigned long long stamp = 0;
    };

    static std::string realOf(const std::string& path) {
        char buf[PATH_MAX];
        return realpath(path.c_str(), buf) ? std::string(buf) : std::string();
    }
    static bool below(const std::string& path, const std::string& dir) {
        return path.size() > dir.size() + 1 && path.compare(0, dir.size(), dir) == 0 && path[dir.size()] == '/';
    }

    // An <image> below the gamelist's folder; "" for one elsewhere.
    std::string relative(std::string image) const {
        if (!image.empty() && image[0] == '/') {
            for (const std::string* dir : {&mDir, &mReal})
                if (below(image, *dir)) return image.substr(dir->size() + 1);
            return std::string();
        }
        while (image.compare(0, 2, "./") == 0) image.erase(0, 2);
        return image;
    }

    // The file as it is spelled below the gamelist's folder, while it really is in there.
    Picture picture(const std::string& rel) const {
        Picture p;
        struct stat st;
        const std::string path = mDir + "/" + rel;
        if (rel.empty() || stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) return p;
        if (!below(realOf(path), mReal)) return p;
        p.path = path;
        p.stamp = (unsigned long long)st.st_mtime * 1000003ULL + (unsigned long long)st.st_size;
        return p;
    }
    Picture oneOf(const std::string& stem) const {
        for (const char* ext : {".png", ".jpg", ".jpeg"}) {
            Picture p = picture(stem + ext);
            if (!p.path.empty()) return p;
        }
        return Picture();
    }
    static bool isScreenshot(const std::string& path) {
        const size_t sl = path.find_last_of('/');
        return sl != std::string::npos && strncasecmp(path.c_str() + sl + 1, "screenshot.", 11) == 0;
    }

    // "Stardew Valley" and "stardewvalley" are one port. Letters of other alphabets count as they are.
    static std::string squashed(const std::string& name) {
        std::string out;
        for (char c : name) {
            if (c >= 'A' && c <= 'Z') out += (char)(c - 'A' + 'a');
            else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (unsigned char)c >= 0x80) out += c;
        }
        return out;
    }
    std::string folderNamedFor(const std::string& rom) {
        if (!mListed) {
            mListed = true;
            DIR* d = opendir(mDir.c_str());
            while (const struct dirent* e = d ? readdir(d) : nullptr) {
                if (e->d_name[0] == '.' || e->d_type == DT_REG) continue;
                const std::string name = e->d_name;
                std::string& have = mFolders[squashed(name)];
                if (have.empty() || name < have) have = name;   // the same one at every look
            }
            if (d) closedir(d);
        }
        std::string stem = rom.substr(rom.find_last_of('/') + 1);
        stem = squashed(stem.substr(0, stem.find_last_of('.')));
        const auto it = mFolders.find(stem);
        return stem.empty() || it == mFolders.end() ? std::string() : it->second;
    }

    std::string mDir, mReal;   // the gamelist's folder, as spelled and as it is
    bool mListed = false;
    std::unordered_map<std::string, std::string> mFolders;   // squashed name -> the folder
};

}  // namespace platformart
}  // namespace android
