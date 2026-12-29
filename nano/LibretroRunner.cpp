/*
 * Copyright (C) 2026 GammaOS
 *
 * Minimal libretro frontend for NanoMenu quick resume.
 * dlopen()s a libretro core, loads a ROM, resumes from save state,
 * and renders frames to the current EGL context.
 */

#define LOG_TAG "GammaOSNano"

#include "LibretroRunner.h"
#include "NanoAtomicFile.h"
#include "NanoPreviewRules.h"

#include "NanoRaConfig.h"   // raRawPath: RetroArch's config as root reads it, without FUSE

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <algorithm>
#include <cstring>
#include <cstdarg>
#include <vector>
#include <setjmp.h>
#include <signal.h>
#include <zlib.h>
#include <utils/Log.h>
#include <GLES2/gl2.h>

LibretroRunner* LibretroRunner::sInstance = nullptr;

// ---- GL shaders for rendering the core's framebuffer ----

static const char* kVideoVS =
    "attribute vec2 aPosition;\n"
    "attribute vec2 aTexCoord;\n"
    "uniform mat2 uRotation;\n"
    "varying vec2 vTexCoord;\n"
    "void main() {\n"
    "    gl_Position = vec4(uRotation * aPosition, 0.0, 1.0);\n"
    "    vTexCoord = aTexCoord;\n"
    "}\n";

static const char* kVideoFS =
    "precision mediump float;\n"
    "varying vec2 vTexCoord;\n"
    "uniform sampler2D uTexture;\n"
    "uniform int uSwizzle;\n"
    "uniform float uSaturation;\n"   // 0.0 = grayscale, 1.0 = full color
    "uniform float uGradient;\n"     // 0.0 = no gradient, 1.0 = full gradient
    "void main() {\n"
    "    vec4 c = texture2D(uTexture, vTexCoord);\n"
    "    if (uSwizzle == 1) c = vec4(c.b, c.g, c.r, 1.0);\n"
    "    float gray = dot(c.rgb, vec3(0.299, 0.587, 0.114));\n"
    "    c.rgb = mix(vec3(gray), c.rgb, uSaturation);\n"
    "    float fade = smoothstep(0.35, 0.75, vTexCoord.y) * uGradient;\n"
    "    c.rgb *= (1.0 - fade);\n"  // aggressive gradient: starts 35% down, full black by 75%
    "    gl_FragColor = c;\n"
    "}\n";

static GLuint compileShader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    return s;
}

static GLuint linkProgram(const char* vs, const char* fs) {
    GLuint v = compileShader(GL_VERTEX_SHADER, vs);
    GLuint f = compileShader(GL_FRAGMENT_SHADER, fs);
    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    return p;
}

// ---- Helper: read entire file ----

static std::vector<uint8_t> readFile(const std::string& path) {
    std::vector<uint8_t> data;
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) return data;
    struct stat st;
    if (fstat(fd, &st) == 0 && st.st_size > 0) {
        data.resize(st.st_size);
        size_t done = 0;
        while (done < data.size()) {
            const ssize_t n = read(fd, data.data() + done, data.size() - done);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            done += (size_t)n;
        }
        if (done < data.size()) data.clear();   // never a part of a state or a save
    }
    close(fd);
    return data;
}

// RetroArch RZIP format (libretro-common rzip_stream.c), the default
// compressed save-state container (savestate_compress=true):
//   bytes 0-7   magic "#RZIPv1#" (byte 6 is the binary version, currently 1)
//   bytes 8-11  LE uint32 chunk size (uncompressed bytes per chunk)
//   bytes 12-19 LE uint64 total uncompressed size
// Then one frame per chunk: LE uint32 compressed size + zlib deflate data.
// Every chunk inflates to exactly the header chunk size except the final
// one, which holds the remainder. There is NO per-chunk uncompressed-size
// field. (The previous parser assumed one and read the total size from the
// wrong offset, so a real RetroArch state never decompressed and the QR
// preview always fell back to a fresh boot.)
static std::vector<uint8_t> tryDecompressRzip(const std::vector<uint8_t>& data) {
    if (data.size() < 20 || memcmp(data.data(), "#RZIPv", 6) != 0 ||
        data[7] != '#')
        return {};
    uint32_t chunkSize = 0;
    for (int i = 0; i < 4; i++)
        chunkSize |= (uint32_t)data[8 + i] << (i * 8);
    uint64_t fullSize = 0;
    for (int i = 0; i < 8; i++)
        fullSize |= (uint64_t)data[12 + i] << (i * 8);
    if (chunkSize == 0 || fullSize == 0 || fullSize > 64ull * 1024 * 1024)
        return {};
    std::vector<uint8_t> out(fullSize);
    size_t pos = 20;
    uint64_t outPos = 0;
    while (pos + 4 <= data.size() && outPos < fullSize) {
        uint32_t compSize = 0;
        for (int i = 0; i < 4; i++)
            compSize |= (uint32_t)data[pos + i] << (i * 8);
        pos += 4;
        if (compSize == 0 || pos + compSize > data.size())
            break;
        uLongf destLen = (uLongf)std::min<uint64_t>(chunkSize,
                                                    fullSize - outPos);
        if (uncompress(out.data() + outPos, &destLen,
                       data.data() + pos, compSize) != Z_OK)
            return {};
        pos += compSize;
        outPos += destLen;
    }
    if (outPos != fullSize) {
        ALOGW("LibretroRunner: RZIP decompress incomplete "
              "(%llu/%llu)", (unsigned long long)outPos,
              (unsigned long long)fullSize);
        return {};
    }
    ALOGI("LibretroRunner: RZIP decompressed %zu -> %llu bytes",
          data.size(), (unsigned long long)fullSize);
    return out;
}

static bool writeFile(const std::string& path, const void* data, size_t size) {
    return android::atomicfile::writeFile(path, std::string((const char*)data, size));
}


// ---- Constructor / Destructor ----

LibretroRunner::LibretroRunner() {
    sInstance = this;
}

LibretroRunner::~LibretroRunner() {
    shutdown();
    if (sInstance == this) sInstance = nullptr;
}

// ---- Core loading ----

#define LOAD_SYM(handle, name) \
    *(void**)(&name) = dlsym(handle, #name); \
    if (!name) { ALOGE("LibretroRunner: missing symbol: %s", #name); }

bool LibretroRunner::init(const std::string& corePath,
                          const std::string& romPath,
                          const std::string& saveStatePath,
                          const std::string& saveRamPath) {
    ALOGI("LibretroRunner: init core=%s rom=%s", corePath.c_str(), romPath.c_str());

    // dlopen the core
    mCoreHandle = dlopen(corePath.c_str(), RTLD_LAZY);
    if (!mCoreHandle) {
        ALOGE("LibretroRunner: dlopen failed: %s", dlerror());
        return false;
    }

    // Load all function pointers
    LOAD_SYM(mCoreHandle, retro_init);
    LOAD_SYM(mCoreHandle, retro_deinit);
    LOAD_SYM(mCoreHandle, retro_set_environment);
    LOAD_SYM(mCoreHandle, retro_set_video_refresh);
    LOAD_SYM(mCoreHandle, retro_set_audio_sample);
    LOAD_SYM(mCoreHandle, retro_set_audio_sample_batch);
    LOAD_SYM(mCoreHandle, retro_set_input_poll);
    LOAD_SYM(mCoreHandle, retro_set_input_state);
    LOAD_SYM(mCoreHandle, retro_load_game);
    LOAD_SYM(mCoreHandle, retro_unload_game);
    LOAD_SYM(mCoreHandle, retro_run);
    LOAD_SYM(mCoreHandle, retro_get_system_info);
    LOAD_SYM(mCoreHandle, retro_get_system_av_info);
    LOAD_SYM(mCoreHandle, retro_serialize_size);
    LOAD_SYM(mCoreHandle, retro_serialize);
    LOAD_SYM(mCoreHandle, retro_unserialize);
    LOAD_SYM(mCoreHandle, retro_get_memory_size);
    LOAD_SYM(mCoreHandle, retro_get_memory_data);
    // Optional (every real core has it): looked up in THIS core's own handle. dlopen() without
    // RTLD_GLOBAL keeps the core's symbols out of the global scope, so dlsym(RTLD_DEFAULT, ...)
    // finds nothing (review XM1).
    *(void**)(&retro_set_controller_port_device) = dlsym(mCoreHandle, "retro_set_controller_port_device");

    if (!retro_init || !retro_load_game || !retro_run) {
        ALOGE("LibretroRunner: critical symbols missing");
        shutdown();
        return false;
    }

    // Set callbacks before retro_init
    retro_set_environment(onEnvironment);
    retro_set_video_refresh(onVideoRefresh);
    retro_set_audio_sample(onAudioSample);
    retro_set_audio_sample_batch(onAudioSampleBatch);
    retro_set_input_poll(onInputPoll);
    retro_set_input_state(onInputState);

    // System info first: libretro allows retro_get_system_info before retro_init, and the options
    // file is named by the core's library_name, which a core can ask for (GET_VARIABLE) already in
    // retro_init.
    struct retro_system_info sysInfo = {};
    if (retro_get_system_info) retro_get_system_info(&sysInfo);
    mOptions.clear();
    if (!mChainConfig.empty()) {
        mOptions = android::nanoslots::runnerOptionValues(android::nanoslots::runnerOptionsText(
                mChainConfig, sysInfo.library_name ? sysInfo.library_name : "", mChainContent,
                android::nanora::raRawPath));
        if (!mOptions.empty())
            ALOGI("LibretroRunner: %zu core option(s) from the game's options file", mOptions.size());
    }

    if (!nanopreview::coreTakesFile(romPath, sysInfo.valid_extensions, sysInfo.block_extract)) {
        ALOGW("LibretroRunner: the core needs the game unpacked: %s", romPath.c_str());
        shutdown();
        return false;
    }

    // Initialize core
    retro_init();
    mCoreInited = true;

    if (retro_get_system_info) {
        ALOGI("LibretroRunner: core=%s version=%s fullpath=%d",
              sysInfo.library_name, sysInfo.library_version,
              sysInfo.need_fullpath);
    }

    // The caller has already chosen the unpacked game over its zip.
    struct retro_game_info gameInfo = {};
    std::vector<uint8_t> romData;
    gameInfo.path = romPath.c_str();
    if (!sysInfo.need_fullpath) {
        romData = readFile(romPath);
        if (romData.empty()) {
            ALOGE("LibretroRunner: failed to read ROM: %s", romPath.c_str());
            shutdown();
            return false;
        }
        gameInfo.data = romData.data();
        gameInfo.size = romData.size();
    }

    if (!retro_load_game(&gameInfo)) {
        ALOGE("LibretroRunner: retro_load_game failed");
        shutdown();
        return false;
    }
    mGameLoaded = true;

    // Controller port device types (section 15.2), as RetroArch sets them after loading the game
    // and before it loads a state: from RetroArch's own remap chain for this core, whose folders
    // are named by the library_name the core reports.
    if (!mChainConfig.empty()) applyPortDevices(sysInfo.library_name ? sysInfo.library_name : "");

    // Get AV info for audio setup
    struct retro_system_av_info avInfo = {};
    if (retro_get_system_av_info) {
        retro_get_system_av_info(&avInfo);
        mSampleRate = avInfo.timing.sample_rate;
        mAspectRatio = avInfo.geometry.aspect_ratio;
        if (mAspectRatio <= 0.01f && avInfo.geometry.base_width > 0
                && avInfo.geometry.base_height > 0) {
            mAspectRatio = (float)avInfo.geometry.base_width
                         / (float)avInfo.geometry.base_height;
        }
        ALOGI("LibretroRunner: %ux%u @ %.1ffps, audio %.0fHz, aspect %.3f",
              avInfo.geometry.base_width, avInfo.geometry.base_height,
              avInfo.timing.fps, avInfo.timing.sample_rate, mAspectRatio);
    }

    // Load SRAM if available
    mSramRestored = {!saveRamPath.empty(), false};
    mStateRestored = {!saveStatePath.empty(), false};
    if (!saveRamPath.empty() && retro_get_memory_data && retro_get_memory_size) {
        void* sramPtr = retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
        size_t sramSize = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
        if (sramPtr && sramSize > 0) {
            auto sramData = readFile(saveRamPath);
            auto unpacked = tryDecompressRzip(sramData);   // RetroArch's SaveRAM Compression
            if (!unpacked.empty()) sramData = std::move(unpacked);
            mSramRestored.loaded = nanopreview::loadSram(sramPtr, sramSize, sramData);
            ALOGI("LibretroRunner: SRAM file=%zu core=%zu, %s", sramData.size(), sramSize,
                  mSramRestored.loaded ? "loaded" : "not all of it loaded");
        }
    }

    // Load save state if available
    if (!saveStatePath.empty() && retro_unserialize && retro_serialize_size) {
        auto stateData = readFile(saveStatePath);
        if (!stateData.empty()) {
            // Decompress RZIP if RetroArch compressed the state
            auto rzip = tryDecompressRzip(stateData);
            if (!rzip.empty())
                stateData = std::move(rzip);

            // Still RZIP after a failed decompress: never hand the
            // compressed container to retro_unserialize (and never let
            // the pad/truncate retry below feed it zero-padded garbage,
            // which can corrupt or crash a core mid-preview). Preview
            // boots fresh instead; RetroArch loads its own state after
            // handoff.
            if (nanopreview::isRzip(stateData)) {
                ALOGW("LibretroRunner: state is RZIP but decompress "
                      "failed -- skipping restore");
                stateData.clear();
            }
        }
        if (!stateData.empty()) {
            size_t expectedSize = retro_serialize_size();
            ALOGI("LibretroRunner: state file=%zu expected=%zu",
                  stateData.size(), expectedSize);

            bool restored = retro_unserialize(
                    stateData.data(), stateData.size());

            // Size mismatch: pad with zeros or truncate to match
            // what the core expects (RetroArch does this too)
            if (!restored && expectedSize > 0 &&
                    stateData.size() != expectedSize) {
                std::vector<uint8_t> adj(expectedSize, 0);
                memcpy(adj.data(), stateData.data(),
                       std::min(stateData.size(), expectedSize));
                restored = retro_unserialize(adj.data(), adj.size());
                if (restored)
                    ALOGI("LibretroRunner: restored with size "
                          "adjustment (%zu -> %zu)",
                          stateData.size(), expectedSize);
            }

            mStateRestored.loaded = restored;
            if (restored) {
                ALOGI("LibretroRunner: restored save state (%zu bytes)",
                      stateData.size());
            } else {
                ALOGW("LibretroRunner: save state restore failed "
                      "(file=%zu expected=%zu)",
                      stateData.size(), expectedSize);
            }
        }
    }

    // Init GL for video rendering
    initVideoGL();

    // Null audio — no sound during loading screen preview
    initAudio(mSampleRate);

    mInitialized = true;
    return true;
}

void LibretroRunner::shutdown() {
    if (mCoreHandle) {
        // As RetroArch does: a core that refused the game, or was never started, may not expect these.
        if (mGameLoaded && retro_unload_game) retro_unload_game();
        if (mCoreInited && retro_deinit) retro_deinit();
        mGameLoaded = mCoreInited = false;
        dlclose(mCoreHandle);
        mCoreHandle = nullptr;
    }
    if (mFrameTex) {
        glDeleteTextures(1, &mFrameTex);
        mFrameTex = 0;
    }
    if (mVideoProgram) {
        glDeleteProgram(mVideoProgram);
        mVideoProgram = 0;
    }
    shutdownAudio();
    mInitialized = false;
}

// Abandon a core that crashed under the first-frame guard. After a
// siglongjmp out of a faulted retro_run the core's internal state is
// corrupt, and any re-entry (retro_unload_game / retro_deinit) or even
// dlclose (module destructors) can fault again -- this time with no
// guard installed, killing the whole process. Deliberately leak the
// core instead: drop the handle and the teardown entry points so both
// shutdown() and the destructor no-op on it, and free only the GL
// objects we own (known safe; the core never touches them).
void LibretroRunner::abandon() {
    mCoreHandle = nullptr;       // leak: never dlclose a faulted core
    retro_unload_game = nullptr;
    retro_deinit = nullptr;
    if (mFrameTex) {
        glDeleteTextures(1, &mFrameTex);
        mFrameTex = 0;
    }
    if (mVideoProgram) {
        glDeleteProgram(mVideoProgram);
        mVideoProgram = 0;
    }
    shutdownAudio();
    mInitialized = false;
}

// ---- Video ----

void LibretroRunner::initVideoGL() {
    mVideoProgram = linkProgram(kVideoVS, kVideoFS);
    mVideoLocPosition = glGetAttribLocation(mVideoProgram, "aPosition");
    mVideoLocTexCoord = glGetAttribLocation(mVideoProgram, "aTexCoord");
    mVideoLocTexture = glGetUniformLocation(mVideoProgram, "uTexture");
    mVideoLocSwizzle = glGetUniformLocation(mVideoProgram, "uSwizzle");
    mVideoLocSaturation = glGetUniformLocation(mVideoProgram, "uSaturation");
    mVideoLocGradient = glGetUniformLocation(mVideoProgram, "uGradient");
    mVideoLocRotation = glGetUniformLocation(mVideoProgram, "uRotation");

    glGenTextures(1, &mFrameTex);
    glBindTexture(GL_TEXTURE_2D, mFrameTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

void LibretroRunner::uploadFrame(const void* data, unsigned width,
                                  unsigned height, size_t pitch) {
    if (!data || !width || !height) return;

    glBindTexture(GL_TEXTURE_2D, mFrameTex);
    // Rows have no gap: with GL's 4, an odd width in 16 bits would be drawn slanted and read past its end.
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    GLenum format = GL_RGB;
    GLenum type = GL_UNSIGNED_SHORT_5_6_5;

    if (mPixelFormat == RETRO_PIXEL_FORMAT_XRGB8888) {
        format = GL_RGBA;
        type = GL_UNSIGNED_BYTE;
    } else if (mPixelFormat == RETRO_PIXEL_FORMAT_0RGB1555) {
        format = GL_RGBA;
        type = GL_UNSIGNED_SHORT_5_5_5_1;
        // GL ES has no 1555 with libretro's bit order: such a picture is moved over by one bit.
        nanopreview::from0rgb1555(data, width, height, pitch, &mPicture5551);
        data = mPicture5551.data();
        pitch = (size_t)width * 2;
    }

    // Handle pitch != width * bpp by uploading row-by-row
    unsigned bpp = (mPixelFormat == RETRO_PIXEL_FORMAT_XRGB8888) ? 4 : 2;
    if (pitch == width * bpp) {
        glTexImage2D(GL_TEXTURE_2D, 0, format, width, height,
                     0, format, type, data);
    } else {
        // Allocate and copy with correct pitch
        std::vector<uint8_t> buf(width * height * bpp);
        const uint8_t* src = (const uint8_t*)data;
        for (unsigned y = 0; y < height; y++) {
            memcpy(buf.data() + y * width * bpp, src + y * pitch, width * bpp);
        }
        glTexImage2D(GL_TEXTURE_2D, 0, format, width, height,
                     0, format, type, buf.data());
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);

    mFrameWidth = width;
    mFrameHeight = height;
    mFrameDirty = true;
}

void LibretroRunner::renderFrame(int screenWidth, int screenHeight,
                                  float saturation, float gradient) {
    if (!mFrameTex || !mFrameWidth || !mFrameHeight) return;

    // GammaOS: When rotation is active, the caller has already set the viewport
    // to panel-native AHB dims. Don't override it — the rotation matrix maps
    // logical NDC (from the aspect-corrected quad) to panel-native NDC.
    bool hasRotation = (mRotationMatrix[0] != 1.0f || mRotationMatrix[3] != 1.0f);
    if (!hasRotation) {
        glViewport(0, 0, screenWidth, screenHeight);
    }
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    // Calculate aspect-correct quad (use core's reported aspect ratio if available)
    float srcAspect = (mAspectRatio > 0.01f) ? mAspectRatio
                      : (float)mFrameWidth / (float)mFrameHeight;
    float dstAspect = (float)screenWidth / (float)screenHeight;
    float qw = 1.0f, qh = 1.0f;
    if (srcAspect > dstAspect) {
        qh = dstAspect / srcAspect;
    } else {
        qw = srcAspect / dstAspect;
    }

    // Fullscreen quad with aspect ratio correction
    float vertices[] = {
        -qw, -qh,  0.0f, 1.0f,  // bottom-left  (pos, texcoord)
         qw, -qh,  1.0f, 1.0f,  // bottom-right
        -qw,  qh,  0.0f, 0.0f,  // top-left
         qw,  qh,  1.0f, 0.0f,  // top-right
    };

    glUseProgram(mVideoProgram);
    // GammaOS: Apply the DRM rotation matrix if set. NanoMenu uploads it
    // via setRotationMatrix() before calling runFrame during DRM direct mode.
    if (mVideoLocRotation >= 0) {
        glUniformMatrix2fv(mVideoLocRotation, 1, GL_FALSE, mRotationMatrix);
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, mFrameTex);
    glUniform1i(mVideoLocTexture, 0);
    glUniform1i(mVideoLocSwizzle,
                (mPixelFormat == RETRO_PIXEL_FORMAT_XRGB8888) ? 1 : 0);
    glUniform1f(mVideoLocSaturation, saturation);
    glUniform1f(mVideoLocGradient, gradient);

    glVertexAttribPointer(mVideoLocPosition, 2, GL_FLOAT, GL_FALSE,
                          4 * sizeof(float), vertices);
    glEnableVertexAttribArray(mVideoLocPosition);
    glVertexAttribPointer(mVideoLocTexCoord, 2, GL_FLOAT, GL_FALSE,
                          4 * sizeof(float), vertices + 2);
    glEnableVertexAttribArray(mVideoLocTexCoord);

    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    glDisableVertexAttribArray(mVideoLocPosition);
    glDisableVertexAttribArray(mVideoLocTexCoord);
}

// ---- Audio (null driver — drop all samples) ----

void LibretroRunner::initAudio(double sampleRate) {
    mSampleRate = sampleRate;
}

void LibretroRunner::shutdownAudio() {
}

void LibretroRunner::writeAudio(const int16_t* /*data*/, size_t /*frames*/) {
    // Drop all audio samples — null driver
}

// ---- Input ----

void LibretroRunner::setButton(unsigned port, unsigned button, bool pressed) {
    mInput.setButton(port, button, pressed);
}

void LibretroRunner::setAnalog(unsigned port, unsigned index,
                                unsigned id, int16_t value) {
    mInput.setAnalog(port, index, id, value);
}

void LibretroRunner::setAnalogButton(unsigned port, unsigned id, int16_t value) {
    mInput.setAnalogButton(port, id, value);
}

// The chain's device types for this core, once (init() calls it): only the ports whose type is not
// the RetroPad default are set, through the symbol of THIS core's own handle. A core without the
// symbol, or a chain that sets nothing, makes no call.
void LibretroRunner::applyPortDevices(const std::string& library) {
    const std::vector<unsigned> types = android::nanoslots::runnerDeviceTypes(
            mChainConfig, library, mChainContent, android::nanora::raRawPath);
    const size_t calls = android::nanoslots::applyDeviceTypes(types, retro_set_controller_port_device);
    if (calls) {
        ALOGI("LibretroRunner: set %zu controller port device type(s) for %s", calls, library.c_str());
    } else if (!retro_set_controller_port_device) {
        for (unsigned t : types) {
            if (t != android::nanoslots::kRetroPad) {
                ALOGW("LibretroRunner: the core has no retro_set_controller_port_device");
                break;
            }
        }
    }
}

// ---- Run one frame ----

// Guard for first-frame crash (some cores crash without BIOS files)
static sigjmp_buf sFirstFrameJmp;
static volatile bool sFirstFrameCrash = false;
static void firstFrameSigHandler(int sig) {
    (void)sig;
    sFirstFrameCrash = true;
    siglongjmp(sFirstFrameJmp, 1);
}

bool LibretroRunner::trySafeFirstFrame() {
    // Install temporary signal handler to catch SIGSEGV/SIGABRT
    struct sigaction sa = {}, oldSa = {}, oldAbrt = {};
    sa.sa_handler = firstFrameSigHandler;
    sa.sa_flags = 0;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, &oldSa);
    sigaction(SIGABRT, &sa, &oldAbrt);

    bool ok = false;
    if (sigsetjmp(sFirstFrameJmp, 1) == 0) {
        retro_run();
        ok = true;
    } else {
        ALOGE("LibretroRunner: core crashed on first frame (missing BIOS?)");
    }

    // Restore original handlers
    sigaction(SIGSEGV, &oldSa, nullptr);
    sigaction(SIGABRT, &oldAbrt, nullptr);
    return ok;
}

bool LibretroRunner::runFrame(int screenWidth, int screenHeight,
                              float saturation, float gradient) {
    if (!mInitialized || !retro_run) return false;
    retro_run();
    renderFrame(screenWidth, screenHeight, saturation, gradient);
    return true;
}

bool LibretroRunner::renderOnly(int screenWidth, int screenHeight,
                                float saturation, float gradient) {
    if (!mInitialized || !mFrameTex) return false;
    renderFrame(screenWidth, screenHeight, saturation, gradient);
    return true;
}

// ---- Save state / SRAM ----

bool LibretroRunner::saveState(const std::string& path) {
    if (!nanopreview::mayWrite(mStateRestored, mSramRestored).state) {
        ALOGW("LibretroRunner: the preview did not go on from the player's save: the state stays as it was");
        return false;
    }
    if (!retro_serialize_size || !retro_serialize) return false;
    size_t size = retro_serialize_size();
    if (size == 0) return false;
    std::vector<uint8_t> buf(size);
    if (!retro_serialize(buf.data(), size)) return false;
    return writeFile(path, buf.data(), size);
}

bool LibretroRunner::saveSRAM(const std::string& path) {
    if (!nanopreview::mayWrite(mStateRestored, mSramRestored).sram) {
        ALOGW("LibretroRunner: the preview did not go on from the player's save: the SRAM stays as it was");
        return false;
    }
    if (!retro_get_memory_data || !retro_get_memory_size) return false;
    void* data = retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
    size_t size = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
    if (!data || size == 0) return false;
    return writeFile(path, data, size);
}

// ---- Static callbacks (route to singleton) ----

void LibretroRunner::onVideoRefresh(const void* data, unsigned width,
                                     unsigned height, size_t pitch) {
    if (sInstance) sInstance->uploadFrame(data, width, height, pitch);
}

void LibretroRunner::onAudioSample(int16_t left, int16_t right) {
    if (sInstance) {
        int16_t buf[2] = {left, right};
        sInstance->writeAudio(buf, 1);
    }
}

size_t LibretroRunner::onAudioSampleBatch(const int16_t* data, size_t frames) {
    if (sInstance) sInstance->writeAudio(data, frames);
    return frames;
}

void LibretroRunner::onInputPoll() {
    // Input is set externally via setButton/setAnalog before runFrame
}

// NanoSlots.h cannot include libretro.h (the host tests build it alone): its copies are pinned here.
static_assert(android::nanoslots::kRetroPad == RETRO_DEVICE_JOYPAD, "NanoSlots.h kRetroPad");
static_assert(android::nanoslots::kRetroAnalog == RETRO_DEVICE_ANALOG, "NanoSlots.h kRetroAnalog");
static_assert([] {
    using android::nanoslots::retroPadButton;
    return retroPadButton(BTN_A) == RETRO_DEVICE_ID_JOYPAD_A && retroPadButton(BTN_B) == RETRO_DEVICE_ID_JOYPAD_B &&
           retroPadButton(BTN_X) == RETRO_DEVICE_ID_JOYPAD_X && retroPadButton(BTN_Y) == RETRO_DEVICE_ID_JOYPAD_Y &&
           retroPadButton(BTN_TL) == RETRO_DEVICE_ID_JOYPAD_L && retroPadButton(BTN_TR) == RETRO_DEVICE_ID_JOYPAD_R &&
           retroPadButton(BTN_TL2) == RETRO_DEVICE_ID_JOYPAD_L2 && retroPadButton(BTN_TR2) == RETRO_DEVICE_ID_JOYPAD_R2 &&
           retroPadButton(BTN_START) == RETRO_DEVICE_ID_JOYPAD_START && retroPadButton(BTN_SELECT) == RETRO_DEVICE_ID_JOYPAD_SELECT &&
           retroPadButton(BTN_THUMBL) == RETRO_DEVICE_ID_JOYPAD_L3 && retroPadButton(BTN_THUMBR) == RETRO_DEVICE_ID_JOYPAD_R3 &&
           retroPadButton(KEY_UP) == RETRO_DEVICE_ID_JOYPAD_UP && retroPadButton(KEY_DOWN) == RETRO_DEVICE_ID_JOYPAD_DOWN &&
           retroPadButton(KEY_LEFT) == RETRO_DEVICE_ID_JOYPAD_LEFT && retroPadButton(KEY_RIGHT) == RETRO_DEVICE_ID_JOYPAD_RIGHT;
}(), "NanoSlots.h retroPadButton");

int16_t LibretroRunner::onInputState(unsigned port, unsigned device,
                                      unsigned index, unsigned id) {
    if (!sInstance) return 0;
    // RunnerInput::state: 8 ports, the device without its subclass (RetroArch's RETRO_DEVICE_MASK: a core
    // asking with the type its port was set to, 257/513/1793 ..., means the RetroPad underneath), a
    // trigger's pull for the cores that read L2/R2 as analog.
    return sInstance->mInput.state(port, device, index, id);
}

bool LibretroRunner::onEnvironment(unsigned cmd, void* data) {
    unsigned rawCmd = cmd & 0xFFFF;
    switch (cmd) {
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: {
        if (!data) return false;
        unsigned fmt = *(const unsigned*)data;
        if (sInstance) sInstance->mPixelFormat = (enum retro_pixel_format)fmt;
        ALOGI("LibretroRunner: pixel format = %u", fmt);
        return true;
    }
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY: {
        if (!data) return false;
        *(const char**)data = "/data/system/nano_cache";
        return true;
    }
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: {
        if (!data) return false;
        *(const char**)data = "/data/system/nano_cache/rom";
        return true;
    }
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE: {
        if (!data) return false;
        auto* cb = (struct retro_log_callback*)data;
        cb->log = onLog;
        return true;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        auto* var = (struct retro_variable*)data;
        if (!var || !var->key) return false;
        // gpSP: disable dynarec (PROT_EXEC blocked in bootanim)
        if (strcmp(var->key, "gpsp_drc") == 0) {
            var->value = "disabled";
            return true;
        }
        if (strcmp(var->key, "mupen64plus-rdp-plugin") == 0) {
            var->value = "angrylion";
            return true;
        }
        // Gambatte: enable GBC colorization
        if (strcmp(var->key, "gambatte_gb_colorization") == 0) {
            var->value = "GBC";
            return true;
        }
        // Nestopia: 4:3 aspect ratio
        if (strcmp(var->key, "nestopia_aspect") == 0) {
            var->value = "4:3";
            return true;
        }
        // snes9x: return false (unhandled) so core uses defaults.
        // Returning "disabled" breaks rendering (disables transparency).
        if (strncmp(var->key, "snes9x_", 7) == 0) {
            return false;
        }
        // The multitap adapter options of the game's own options file (section 15.1.3), the only
        // options served: RetroArch plugs the adapter in by them, so Quick Resume does too and the
        // saved state matches. The strings live as long as the runner.
        if (sInstance) {
            auto it = sInstance->mOptions.find(std::string_view(var->key));
            if (it != sInstance->mOptions.end()) {
                var->value = it->second.c_str();
                return true;
            }
        }
        return false;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        if (!data) return false;
        *(bool*)data = false;
        return true;
    case RETRO_ENVIRONMENT_GET_LANGUAGE:
        if (!data) return false;
        *(unsigned*)data = RETRO_LANGUAGE_ENGLISH;
        return true;
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
        return true;
    case 3: // RETRO_ENVIRONMENT_GET_CAN_DUPE
        if (data) *(bool*)data = true;
        return true;
    case 62: // RETRO_ENVIRONMENT_SET_AUDIO_BUFFER_STATUS_CALLBACK
        return false;
    case 65: // RETRO_ENVIRONMENT_SET_CONTENT_INFO_OVERRIDE
        return true;
    case (47 | 0x10000): // RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE (experimental)
        if (data) *(int*)data = 3; // enable both audio + video
        return true;
    default:
        return false;
    }
}

void LibretroRunner::onLog(enum retro_log_level level, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    char buf[512];
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    switch (level) {
    case RETRO_LOG_DEBUG: ALOGD("LibretroCore: %s", buf); break;
    case RETRO_LOG_INFO:  ALOGI("LibretroCore: %s", buf); break;
    case RETRO_LOG_WARN:  ALOGW("LibretroCore: %s", buf); break;
    case RETRO_LOG_ERROR: ALOGE("LibretroCore: %s", buf); break;
    default: break;
    }
}
