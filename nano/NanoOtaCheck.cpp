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

// GammaOS OTA online update-check and download. See NanoOtaCheck.h.
//
// The version-compare rule is a 1:1 port of Updater misc/Utils.java:
//
//   isCompatible():  version.compareTo(ro.gammaos.build.version) >= 0    (>= 0, not < 0
//                    which Java rejects) AND (allow_downgrading OR datetime > ro.build.date.utc)
//                    AND romtype.equalsIgnoreCase(ro.lineage.releasetype)
//   canInstall():    (allow_downgrading OR datetime > ro.build.date.utc) AND
//                    version.compareTo(ro.gammaos.build.version) >= 0
//
//   GammaOS relaxed the upstream LineageOS exact-version-match to ">= current" so point
//   releases (1.3.0 -> 1.3.1) upgrade cleanly over OTA. We implement canInstall() (which
//   subsumes isCompatible's version/timestamp checks) plus the romtype match.
//
// The server URL is Utils.getServerURL(): the R.string.updater_server_url template
//   "https://ota.gammaos.sh/api/v1/{device}/{variant}" with {device}=ro.gammaos.device
//   and {variant}=ro.gammaos.variant (a real vendor-set property, NOT derived from the
//   bgN/bvN/bvS build suffix). If either prop is empty the check is skipped, matching Java.

#include "NanoOtaCheck.h"
#include "NanoLogUrl.h"
#include "NanoOtaRules.h"
#include "NanoZipCheck.h"

#include <android-base/properties.h>
#include <android/log.h>

#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <time.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <zlib.h>
#include <ziparchive/zip_archive.h>

#define NOC_TAG "GammaOSNano"
#define NOC_I(...) __android_log_print(ANDROID_LOG_INFO, NOC_TAG, __VA_ARGS__)
#define NOC_W(...) __android_log_print(ANDROID_LOG_WARN, NOC_TAG, __VA_ARGS__)
#define NOC_E(...) __android_log_print(ANDROID_LOG_ERROR, NOC_TAG, __VA_ARGS__)

namespace nano {

// ---- Properties (mirrors Updater misc/Constants.java) -----------------------
static const char* kPropGammaDevice     = "ro.gammaos.device";          // {device}
static const char* kPropGammaVariant    = "ro.gammaos.variant";         // {variant}
static const char* kPropBuildVersion    = "ro.gammaos.build.version";   // compared to entry "version"
static const char* kPropBuildVerIncr    = "ro.build.version.incremental";// currentVersion fallback
static const char* kPropBuildDateUtc    = "ro.build.date.utc";          // current build timestamp (s)
static const char* kPropReleaseType     = "ro.lineage.releasetype";     // matched to entry "romtype"
static const char* kPropAllowDowngrade  = "lineage.updater.allow_downgrading";
static const char* kPropUpdaterUri      = "lineage.updater.uri";        // optional override template

// R.string.updater_server_url (values/strings.xml). Template placeholders {device}/{variant}.
static const char* kDefaultServerUrl =
        "https://ota.gammaos.sh/api/v1/{device}/{variant}";

static const char* kOtaDir      = "/data/gammaos_ota";
static const char* kPackageDir  = "/data/gammaos_ota/package";
const char* const kOtaPackageDir = kPackageDir;

// Replace every occurrence of `from` in `s` with `to`.
static void replaceAll(std::string& s, const std::string& from, const std::string& to) {
    if (from.empty()) return;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
}

// -----------------------------------------------------------------------------
// Process helpers (fork + execvp, no shell). Returns child exit status (0 == ok),
// or -1 on spawn failure.
// -----------------------------------------------------------------------------
static int runProcess(const std::vector<std::string>& argv) {
    if (argv.empty()) return -1;
    std::vector<char*> cargv;
    cargv.reserve(argv.size() + 1);
    for (const auto& a : argv) cargv.push_back(const_cast<char*>(a.c_str()));
    cargv.push_back(nullptr);

    pid_t pid = fork();
    if (pid < 0) {
        NOC_E("ota: fork failed: %s", strerror(errno));
        return -1;
    }
    if (pid == 0) {
        // Child: silence stdout/stderr, then exec.
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO) close(devnull);
        }
        execvp(cargv[0], cargv.data());
        _exit(127);  // exec failed
    }
    // Parent.
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            NOC_E("ota: waitpid failed: %s", strerror(errno));
            return -1;
        }
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
}

// Read an entire small file into a string. Returns false on error, and for more than an answer may have.
static bool readFileToString(const std::string& path, std::string* out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    out->clear();
    char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        out->append(buf, n);
        if (out->size() > nanoota::kMaxAnswerBytes) break;
    }
    bool ok = (ferror(f) == 0) && out->size() <= nanoota::kMaxAnswerBytes;
    fclose(f);
    return ok;
}

static uint64_t fileSizeBytes(const std::string& path) {
    struct stat st{};
    if (stat(path.c_str(), &st) != 0) return 0;
    if (!S_ISREG(st.st_mode)) return 0;
    return static_cast<uint64_t>(st.st_size);
}

static bool fileExists(const std::string& path) {
    struct stat st{};
    return stat(path.c_str(), &st) == 0;
}

// Best-effort recursive delete of a directory's contents (not the dir itself).
static void removeTree(const std::string& path) {
    // Use the on-device rm -rf; simpler and robust than a manual walk here.
    // Only ever called on our own /data/gammaos_ota subtree.
    std::vector<std::string> argv = {"/system/bin/rm", "-rf", path};
    runProcess(argv);
}

static void mkdirs(const std::string& path) {
    std::vector<std::string> argv = {"/system/bin/mkdir", "-p", path};
    runProcess(argv);
}

// -----------------------------------------------------------------------------
// Public API
// -----------------------------------------------------------------------------

bool otaCheckForUpdate(OtaUpdateInfo& info) {
    info = OtaUpdateInfo{};
    if (!kOnlineOtaEnabled) {
        NOC_W("ota: online update check is disabled in this build");
        return false;
    }

    // Current build identity.
    std::string device  = android::base::GetProperty(kPropGammaDevice, "");
    std::string variant = android::base::GetProperty(kPropGammaVariant, "");

    // currentVersion: ro.gammaos.build.version, fall back to ro.build.version.incremental.
    std::string curVersion = android::base::GetProperty(kPropBuildVersion, "");
    if (curVersion.empty()) {
        curVersion = android::base::GetProperty(kPropBuildVerIncr, "");
    }
    info.currentVersion = curVersion;

    // For the version >= compare, use ro.gammaos.build.version verbatim (no incremental
    // fallback) to match Java Utils.canInstall()/isCompatible() exactly.
    std::string cmpVersion = android::base::GetProperty(kPropBuildVersion, "");

    if (device.empty()) {
        info.error = "ro.gammaos.device is not set";
        NOC_W("ota: %s, skipping check", info.error.c_str());
        return false;
    }
    if (variant.empty()) {
        info.error = "ro.gammaos.variant is not set";
        NOC_W("ota: %s, skipping check", info.error.c_str());
        return false;
    }

    // What the server's builds are compared with. Without one of these every build, or none, would do.
    nanoota::InstalledBuild now;
    now.version = cmpVersion;
    now.releaseType = android::base::GetProperty(kPropReleaseType, "");
    now.date = atoll(android::base::GetProperty(kPropBuildDateUtc, "0").c_str());
    now.allowDowngrade = android::base::GetBoolProperty(kPropAllowDowngrade, false);
    const char* missing = now.version.empty() ? kPropBuildVersion
            : now.releaseType.empty() ? kPropReleaseType
            : now.date <= 0 ? kPropBuildDateUtc : nullptr;
    if (missing) {
        info.error = std::string(missing) + " is not set";
        NOC_W("ota: %s, skipping check", info.error.c_str());
        return false;
    }

    // Build the manifest URL from the template (optionally overridden by the prop).
    std::string tmpl = android::base::GetProperty(kPropUpdaterUri, "");
    // trim
    size_t b = tmpl.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) tmpl.clear();
    else tmpl = tmpl.substr(b, tmpl.find_last_not_of(" \t\r\n") - b + 1);
    if (tmpl.empty()) tmpl = kDefaultServerUrl;

    std::string url = tmpl;
    replaceAll(url, "{device}", device);
    replaceAll(url, "{variant}", variant);
    // Java Utils.getServerURL also substitutes {type} (releasetype, lowercased) and {incr}
    // (build.version.incremental). The default template uses neither, but an override might.
    {
        std::string t = android::base::GetProperty(kPropReleaseType, "");
        for (char& c : t) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
        replaceAll(url, "{type}", t);
        replaceAll(url, "{incr}", android::base::GetProperty(kPropBuildVerIncr, ""));
    }

    NOC_I("ota: checking %s", logUrl(url).c_str());

    // Fetch to a temp file with curl. -sL: silent, follow redirects. One check runs at a time in a
    // process (its screen cannot be left), so the pid keeps two callers' files apart.
    std::string tmpFile = std::string(kOtaDir) + "/manifest_check_" +
                          std::to_string(static_cast<long>(getpid())) + ".json";
    mkdirs(kOtaDir);
    // Remove any stale temp file.
    unlink(tmpFile.c_str());

    // The response headers go to a side file so the HTTP status is known: the server
    // answers 404 for a device/variant it has no build for, which is a successful
    // "nothing published" check and not a failure. (-f alone folds every HTTP error
    // into curl exit code 22, which users saw verbatim in the dialog.)
    std::string hdrFile = tmpFile + ".hdr";
    unlink(hdrFile.c_str());
    std::vector<std::string> curlArgv = nanoota::fetchArgs({"-sL", "--max-time", "20", "-D", hdrFile},
                                                           nanoota::kMaxAnswerBytes, tmpFile, url);
    curlArgv.insert(curlArgv.begin(), "/system/bin/curl");
    int rc = runProcess(curlArgv);
    int httpCode = 0;
    {
        // Last status line wins (a redirect chain dumps one header block per hop).
        std::string hdrs;
        if (readFileToString(hdrFile, &hdrs)) {
            size_t pos = 0;
            while ((pos = hdrs.find("HTTP/", pos)) != std::string::npos) {
                size_t sp = hdrs.find(' ', pos);
                if (sp != std::string::npos && sp + 3 < hdrs.size())
                    httpCode = atoi(hdrs.substr(sp + 1, 3).c_str());
                pos = sp == std::string::npos ? hdrs.size() : sp;
            }
        }
        unlink(hdrFile.c_str());
    }
    if (rc != 0) {
        unlink(tmpFile.c_str());
        switch (rc) {
        case 6:  info.error = "The update server could not be found. Check the network connection."; break;
        case 7:  info.error = "Could not connect to the update server. Check the network connection."; break;
        case 28: info.error = "The update server did not answer in time. Try again later."; break;
        case 35: case 51: case 53: case 54: case 58: case 59: case 60: case 77: case 82: case 83: case 90: case 91:
                 info.error = "A secure connection to the update server could not be made. Check the date and time, then try again."; break;
        case 127: info.error = "The download tool is missing from this system image."; break;
        default: info.error = "The update server could not be reached (network error " + std::to_string(rc) + ")."; break;
        }
        NOC_W("ota: curl rc %d for %s: %s", rc, logUrl(url).c_str(), info.error.c_str());
        return false;
    }
    if (httpCode == 404) {
        // No build published for this device/variant: the check itself succeeded.
        unlink(tmpFile.c_str());
        NOC_I("ota: server has no build published for %s/%s (HTTP 404)", device.c_str(), variant.c_str());
        info.available = false;
        return true;
    }
    if (httpCode >= 400) {
        unlink(tmpFile.c_str());
        info.error = "The update server returned an error (HTTP " + std::to_string(httpCode) + "). Try again later.";
        NOC_W("ota: %s for %s", info.error.c_str(), logUrl(url).c_str());
        return false;
    }

    std::string body;
    if (!readFileToString(tmpFile, &body) || body.empty()) {
        unlink(tmpFile.c_str());
        info.error = "empty or unreadable manifest response";
        NOC_W("ota: %s", info.error.c_str());
        return false;
    }
    unlink(tmpFile.c_str());

    // An empty list, or none of its builds for this system: the check succeeded, there is no update.
    nanoota::PublishedBuild best;
    const nanoota::Answer answer = nanoota::newestBuild(body, now, &best);
    if (answer == nanoota::Answer::Unreadable) {
        info.error = "empty or unreadable manifest response";
        NOC_W("ota: %s", info.error.c_str());
        return false;
    }
    if (answer == nanoota::Answer::Update) {
        info.available = true;
        info.version = best.version;
        info.filename = best.filename;
        info.url = best.url;
        info.size = best.size;
        NOC_I("ota: update available %s (%s) size=%llu url=%s",
              info.version.c_str(), info.filename.c_str(),
              (unsigned long long)info.size, logUrl(info.url).c_str());
    } else {
        NOC_I("ota: no compatible update for %s/%s (current %s)",
              device.c_str(), variant.c_str(), curVersion.c_str());
    }
    return true;  // query succeeded regardless of whether an update was found
}

bool otaDownloadAndStage(const OtaUpdateInfo& info,
                         const std::function<void(int, const char*)>& progress) {
    auto report = [&](int pct, const char* phase) {
        if (progress) progress(pct, phase);
    };

    if (!kOnlineOtaEnabled) {
        NOC_E("ota: online update download is disabled in this build");
        report(0, "Download failed");
        return false;
    }

    if (info.url.empty() || info.filename.empty() || info.size == 0) {
        NOC_E("ota: download requested without url, filename or size");
        report(0, "Invalid update");
        return false;
    }

    // Reject a filename with path separators (never write outside the OTA dir).
    if (info.filename.find('/') != std::string::npos ||
        info.filename.find("..") != std::string::npos) {
        NOC_E("ota: refusing unsafe filename '%s'", info.filename.c_str());
        report(0, "Invalid update");
        return false;
    }

    mkdirs(kOtaDir);

    // A name of its own, not the server's: a package the user copied here stays, and the storage-media
    // list does not show a download.
    std::string zipPath = std::string(kOtaDir) + "/download.part";
    // Start from a clean slate for this download.
    unlink(zipPath.c_str());

    report(0, "Downloading");

    // Spawn curl in the background so the caller thread can poll the growing file
    // size against info.size and report download progress (0..90). We do NOT rely
    // on curl's own progress meter (it goes to a /dev/null'd stderr).
    // -fL: fail on HTTP error, follow redirects. A big package may take hours; one minute with next to
    // nothing arriving ends it.
    std::vector<std::string> curlArgv = nanoota::fetchArgs(
            {"-fL", "--connect-timeout", "30", "--speed-limit", "1024", "--speed-time", "60"},
            info.size, zipPath, info.url);
    curlArgv.insert(curlArgv.begin(), "/system/bin/curl");

    // Build argv for a manual fork (we want the pid to poll + waitpid).
    std::vector<char*> cargv;
    cargv.reserve(curlArgv.size() + 1);
    for (const auto& a : curlArgv) cargv.push_back(const_cast<char*>(a.c_str()));
    cargv.push_back(nullptr);

    pid_t pid = fork();
    if (pid < 0) {
        NOC_E("ota: fork(curl) failed: %s", strerror(errno));
        report(0, "Download failed");
        return false;
    }
    if (pid == 0) {
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO) close(devnull);
        }
        execvp(cargv[0], cargv.data());
        _exit(127);
    }

    // Parent: poll while curl runs.
    int status = 0;
    bool ended = false;   // its exit status is known
    for (;;) {
        pid_t w = waitpid(pid, &status, WNOHANG);
        if (w == pid) { ended = true; break; }   // curl exited
        if (w < 0) {
            if (errno == EINTR) continue;
            NOC_E("ota: waitpid(curl) failed: %s", strerror(errno));
            break;
        }
        // Still running: report growing-file progress mapped to 0..90. More than was announced is
        // not the package (an older curl minds --max-filesize only when the server names a length).
        const uint64_t have = fileSizeBytes(zipPath);
        if (have > info.size) kill(pid, SIGKILL);
        report(nanoota::percentOf(have, info.size) * 90 / 100, "Downloading");
        // Poll ~4x/sec.
        struct timespec ts { 0, 250L * 1000L * 1000L };
        nanosleep(&ts, nullptr);
    }

    int curlRc = ended && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    if (curlRc != 0) {
        NOC_E("ota: download failed (curl rc %d) url=%s", curlRc, logUrl(info.url).c_str());
        unlink(zipPath.c_str());  // clean up partial
        report(0, "Download failed");
        return false;
    }

    // Sanity: the downloaded size must match the manifest.
    uint64_t got = fileSizeBytes(zipPath);
    if (got == 0) {
        NOC_E("ota: download produced an empty file");
        unlink(zipPath.c_str());
        report(0, "Download failed");
        return false;
    }
    if (got != info.size) {
        NOC_W("ota: size mismatch (got %llu, expected %llu) for %s",
              (unsigned long long)got, (unsigned long long)info.size,
              info.filename.c_str());
        unlink(zipPath.c_str());
        report(0, "Download failed");
        return false;
    }

    NOC_I("ota: downloaded %s (%llu bytes)", zipPath.c_str(), (unsigned long long)got);
    report(90, "Extracting");

    // Unpacked and checked as a package from storage media is.
    const OtaUnpackStatus st = otaUnpackPackage(zipPath, std::function<bool()>(),
                                                [&](int p) { report(90 + p / 10, "Extracting"); });
    unlink(zipPath.c_str());
    if (st.result != OtaUnpackResult::Ok) {
        report(90, st.result == OtaUnpackResult::Invalid ? "Invalid package" : "Extract failed");
        return false;
    }

    NOC_I("ota: package staged at %s (manifest present)", kPackageDir);
    report(100, "Ready");
    return true;
}

// ---- Storage-media package: unpacked to the private folder before it is confirmed --------

namespace {
struct UnpackSink {
    int fd;
    uint64_t done, total;
    const std::function<bool()>* cancelled;
    const std::function<void(int)>* progress;
    int lastPct;
    bool stopped;
    nanoota::MemberCheck file;   // the one being written
    uLong crc;
};
}  // namespace

static bool unpackWrite(const uint8_t* buf, size_t len, void* cookie) {
    UnpackSink& s = *static_cast<UnpackSink*>(cookie);
    if (*s.cancelled && (*s.cancelled)()) { s.stopped = true; return false; }
    if (!s.file.take(len)) return false;
    s.crc = crc32(s.crc, buf, (uInt)len);
    size_t off = 0;
    while (off < len) {
        const ssize_t n = write(s.fd, buf + off, len - off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        off += (size_t)n;
    }
    s.done += len;
    const int pct = nanoota::percentOf(s.done, s.total);
    if (pct != s.lastPct && *s.progress) { s.lastPct = pct; (*s.progress)(pct); }
    return true;
}

OtaUnpackStatus otaUnpackPackage(const std::string& zip, const std::function<bool()>& cancelled,
                                 const std::function<void(int)>& progress) {
    OtaUnpackStatus st;
    if (nanoarc::zipFileListMissing(zip)) {   // libziparchive would end Nano
        NOC_W("ota: %s has files but no list of them", zip.c_str());
        st.result = OtaUnpackResult::Invalid;
        return st;
    }
    ZipArchiveHandle za = nullptr;
    // The archive stays open on one descriptor for the whole copy, so a file renamed over the
    // chosen path meanwhile is not read.
    if (OpenArchive(zip.c_str(), &za) != 0) {
        CloseArchive(za);
        st.result = OtaUnpackResult::Invalid;
        return st;
    }
    struct Member { ZipEntry64 e; std::string name; };
    std::vector<Member> members;
    uint64_t total = 0;
    bool manifest = false, bad = false;
    void* cookie = nullptr;
    if (StartIteration(za, &cookie) == 0) {
        Member m;
        int32_t r;
        while ((r = Next(cookie, &m.e, &m.name)) == 0) {
            if (!m.name.empty() && m.name.back() == '/') continue;   // folders are made as needed
            if (!nanoota::safeMemberName(m.name)) { bad = true; break; }
            if (m.name == "manifest.json") manifest = true;
            total = nanoota::addSizes(total, m.e.uncompressed_length);
            members.push_back(m);
        }
        if (r < -1) bad = true;
        EndIteration(cookie);
    } else {
        bad = true;
    }
    if (bad || !manifest) {
        NOC_W("ota: %s is not an update package", zip.c_str());
        CloseArchive(za);
        st.result = OtaUnpackResult::Invalid;
        return st;
    }

    otaRemovePackage();
    mkdir(kOtaDir, 0700);
    chmod(kOtaDir, 0700);
    // Made here, so it is new, empty and Nano's own. One that is still there could not be removed, and what
    // is left in it would go to the flasher with the new package.
    if (mkdir(kPackageDir, 0700) != 0) {
        NOC_E("ota: could not make %s anew: %s", kPackageDir, strerror(errno));
        CloseArchive(za);
        return st;   // Failed
    }
    struct statvfs vfs{};
    const uint64_t margin = 64ull << 20;   // room for the flasher's log and staging files
    if (statvfs(kOtaDir, &vfs) == 0) {
        const uint64_t avail = (uint64_t)vfs.f_bavail * vfs.f_frsize;
        const uint64_t need = nanoota::addSizes(total, margin);
        if (need > avail) {
            CloseArchive(za);
            st.result = OtaUnpackResult::NoSpace;
            st.needBytes = need;
            st.freeBytes = avail;
            return st;
        }
    }

    UnpackSink sink{-1, 0, total, &cancelled, &progress, -1, false, nanoota::MemberCheck(0, 0), 0};
    bool ok = true;
    for (const Member& m : members) {
        if (cancelled && cancelled()) { sink.stopped = true; ok = false; break; }   // an empty file writes nothing
        sink.file = nanoota::MemberCheck(m.e.uncompressed_length, m.e.crc32);
        sink.crc = crc32(0L, Z_NULL, 0);
        const std::string out = std::string(kPackageDir) + "/" + m.name;
        for (size_t sl = out.find('/', strlen(kPackageDir) + 1); sl != std::string::npos; sl = out.find('/', sl + 1))
            mkdir(out.substr(0, sl).c_str(), 0700);
        sink.fd = open(out.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (sink.fd < 0) { ok = false; break; }
        const int32_t r = ProcessZipEntryContents(za, &m.e, unpackWrite, &sink);
        const bool closed = close(sink.fd) == 0;
        if (r != 0 || !closed || !sink.file.whole((uint32_t)sink.crc)) { ok = false; break; }
    }
    CloseArchive(za);
    if (ok) sync();
    if (!ok) {
        otaRemovePackage();
        st.result = sink.stopped ? OtaUnpackResult::Cancelled : OtaUnpackResult::Failed;
        if (!sink.stopped) NOC_E("ota: could not unpack %s", zip.c_str());
        return st;
    }
    NOC_I("ota: unpacked %s (%llu bytes) to %s", zip.c_str(), (unsigned long long)total, kPackageDir);
    st.result = OtaUnpackResult::Ok;
    return st;
}

void otaRemovePackage() {
    removeTree(kPackageDir);
}

void otaDropStalePackage() {
    if (nanoota::flasherHasPackage(android::base::GetProperty("init.svc.gammaos-ota", ""),
                                   android::base::GetProperty("sys.gammaos.ota.prestage", ""))) return;
    if (fileExists(kPackageDir)) removeTree(kPackageDir);
}

}  // namespace nano
