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

// The NDK media calls Nano makes (media/NdkMedia*.h: AMediaFormat, AMediaDataSource,
// AMediaExtractor, AMediaCodec), on FFmpeg's libraries: the Linux media back end of decision OA-24
// (CU-MEDIA-CORE; docs/linux/video-decode.md). NanoVideo, NanoAudio, NanoMenuVideo, NanoAacDec,
// NanoIcyDemux, NanoAviDemux and the rest call the same functions as on Android, unchanged; on
// Android these come from libmediandk, and this file is not built there.
//
// The seam is the header shim's (IMPLEMENTATION.md B.1): the headers are the layer-2 stubs'
// (compat/stubs/include/media), and this file defines the same functions as the inert
// compat/stubs/src/ndk_media.cpp, which compiles to nothing when NANO_MEDIA_FFMPEG is defined
// (cmake/features.d/media.cmake, NANO_WITH_MEDIA=ON). nano/CMakeLists.txt builds this file into
// nano_platform_linux, not nano_compat, because it calls the Linux media files (HwDecode,
// MediaSink); without NANO_MEDIA_FFMPEG it is empty, so the host's compat library can list it.
//
// What it does, as Android does it:
// - AMediaFormat: typed key-value pairs with Android's key names. A track format from the extractor
//   also carries FFmpeg's AVCodecParameters of the stream, so the codec it configures decodes
//   exactly what was demuxed; a format Nano builds (fed playback: NanoTsDemux, NanoAviDemux,
//   NanoIcyDemux, NanoAacDec) is turned into parameters from its keys and csd buffers (MediaCsd.h).
// - AMediaExtractor: libavformat over the file descriptor (pread, so the caller's offset is never
//   moved), or over an AMediaDataSource's readAt. One track per audio, video or subtitle stream
//   (cover art is not a track, as on Android: it is the file format's "albumart" buffer); H.264 and
//   HEVC samples are Annex B (the
//   mp4toannexb filters) and ADTS headers are stripped from AAC, so samples and csd look as
//   Android's extractors make them. Timestamps are microseconds from the container's start. A seek
//   with only audio selected lands on the sample that holds the target, as Android's audio
//   extractors do (NanoAudio's position after a seek is the target; CU-MEDIA-APPS).
// - AMediaCodec: a synchronous decoder over libavcodec. Input buffers are copied into packets,
//   decoding happens inside the dequeue and queue calls (on Nano's own decode threads; FFmpeg's
//   frame threads decode software video in parallel), and the first output is always
//   INFO_OUTPUT_FORMAT_CHANGED. Audio comes out as 16-bit interleaved PCM, at most two channels
//   (a downmix by libswresample: the image's ALSA path is stereo). Video goes to the window's sink
//   (MediaSink.h) on releaseOutputBuffer(render = true); hardware decoding follows HwDecode.h's
//   policy and HwDecodeFfmpeg.h's open sequence, with the software fallback from the last key frame.
//   A decoder created by name (Android's "c2.android.avc.decoder" and the like) is software only,
//   as Nano asks for it when it wants software.
//
// Decoding runs only while Nano plays something: nothing here runs per frame of a game.

#ifdef NANO_MEDIA_FFMPEG

#define LOG_TAG "ThimsyMedia"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavcodec/bsf.h>
#include <libavformat/avformat.h>
#include <libavformat/avio.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/dict.h>
#include <libavutil/error.h>
#include <libavutil/log.h>
#include <libavutil/mem.h>
#include <libavutil/pixdesc.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
}

#include <log/log.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaDataSource.h>
#include <media/NdkMediaError.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>

#include "media/HwDecode.h"
#include "media/HwDecodeFfmpeg.h"
#include "media/MediaCsd.h"
#include "media/MediaMime.h"
#include "media/MediaSink.h"

namespace nm = nanolinux::media;

extern "C" {

// The key names, with Android's values (as the inert stubs define them).
const char* AMEDIAFORMAT_KEY_ALBUM = "album";
const char* AMEDIAFORMAT_KEY_ARTIST = "artist";
const char* AMEDIAFORMAT_KEY_BIT_RATE = "bitrate";
const char* AMEDIAFORMAT_KEY_CDTRACKNUMBER = "cdtracknum";
const char* AMEDIAFORMAT_KEY_CHANNEL_COUNT = "channel-count";
const char* AMEDIAFORMAT_KEY_CSD_0 = "csd-0";
const char* AMEDIAFORMAT_KEY_CSD_1 = "csd-1";
const char* AMEDIAFORMAT_KEY_CSD_2 = "csd-2";
const char* AMEDIAFORMAT_KEY_DURATION = "durationUs";
const char* AMEDIAFORMAT_KEY_GENRE = "genre";
const char* AMEDIAFORMAT_KEY_HEIGHT = "height";
const char* AMEDIAFORMAT_KEY_LANGUAGE = "language";
const char* AMEDIAFORMAT_KEY_MIME = "mime";
const char* AMEDIAFORMAT_KEY_PCM_ENCODING = "pcm-encoding";
const char* AMEDIAFORMAT_KEY_SAMPLE_RATE = "sample-rate";
const char* AMEDIAFORMAT_KEY_TITLE = "title";
const char* AMEDIAFORMAT_KEY_WIDTH = "width";
const char* AMEDIAFORMAT_KEY_YEAR = "year";

}  // extern "C"

namespace {

// Android's keys the back end writes that the stub header does not name.
constexpr const char* kKeyFrameRate = "frame-rate";
constexpr const char* kKeyRotation = "rotation-degrees";
constexpr const char* kKeyMaxInputSize = "max-input-size";
constexpr const char* kKeyStride = "stride";
constexpr const char* kKeySliceHeight = "slice-height";
constexpr const char* kKeyColorFormat = "color-format";
// The file format's other tags, with Android's names (NdkMediaFormat.h, API 29): Nano reads none of
// them today; an app on Android sees them, so the back end gives them too (CU-MEDIA-APPS).
constexpr const char* kKeyAlbumArt = "albumart";
constexpr const char* kKeyAlbumArtist = "albumartist";
constexpr const char* kKeyComposer = "composer";
constexpr const char* kKeyCompilation = "compilation";
constexpr const char* kKeyDate = "date";
constexpr const char* kKeyDiscNumber = "discnum";
// Not Android's: the container's own time, in microseconds, that the samples' times count from. Nano reads a
// Matroska file's subtitles and chapters itself and sets their times by it (NanoMenuVideo.cpp vidBuildTracks).
constexpr const char* kKeyStartUs = "thimsy-start-us";
// An embedded picture larger than this is left out of the file format (it is copied on every
// getFileFormat; covers are tens or hundreds of KB).
constexpr int kMaxAlbumArtBytes = 16 * 1024 * 1024;
// Audio beyond this is a damaged header: Nano makes seconds of buffer from the two numbers.
constexpr int kMaxSampleRate = 768000;
constexpr int kMaxChannels = 32;
// The largest picture decoded in software, 4096x4096, as Android's software decoders: each decoder
// thread holds pictures of its own, so a larger one takes more memory than these devices have.
constexpr int64_t kMaxSoftwarePixels = 4096 * 4096;

// MediaCodecInfo.CodecCapabilities: COLOR_FormatYUV420Planar, COLOR_FormatSurface.
constexpr int32_t kColorYuv420Planar = 19;
constexpr int32_t kColorSurface = 0x7F000789;
// MediaCodec's BUFFER_FLAG_KEY_FRAME and CONFIGURE_FLAG_ENCODE.
constexpr uint32_t kFlagKeyFrame = 1;
constexpr uint32_t kConfigureEncode = 1;

const AVRational kUs = {1, 1000000};

void freeParameters(AVCodecParameters* p) {
    avcodec_parameters_free(&p);
}

using ParPtr = std::shared_ptr<AVCodecParameters>;

ParPtr copyParameters(const AVCodecParameters* p) {
    AVCodecParameters* c = avcodec_parameters_alloc();
    if (!c) return nullptr;
    if (p && avcodec_parameters_copy(c, p) < 0) {
        avcodec_parameters_free(&c);
        return nullptr;
    }
    return ParPtr(c, freeParameters);
}

std::string errorText(int r) {
    char buf[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(r, buf, sizeof(buf));
    return buf;
}

// FFmpeg's own log into Nano's (errors only, at most 20 lines in 10 s: a broken stream can make
// libavcodec complain on every frame).
void ffmpegLog(void* avcl, int level, const char* fmt, va_list vl) {
    if (level > av_log_get_level()) return;
    static std::mutex mu;
    static std::chrono::steady_clock::time_point windowStart;
    static int lines = 0;
    {
        std::lock_guard<std::mutex> l(mu);
        const auto now = std::chrono::steady_clock::now();
        if (now - windowStart > std::chrono::seconds(10)) {
            windowStart = now;
            lines = 0;
        }
        if (++lines > 20) return;
    }
    char line[512];
    int prefix = 1;
    av_log_format_line2(avcl, level, fmt, vl, line, sizeof(line), &prefix);
    size_t n = strlen(line);
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
    if (n > 0) ALOGW("ffmpeg: %s", line);
}

void initFfmpeg() {
    static std::once_flag once;
    std::call_once(once, [] {
        av_log_set_level(AV_LOG_ERROR);
        av_log_set_callback(ffmpegLog);
    });
}

}  // namespace

// ---- AMediaFormat ---------------------------------------------------------------------------------

struct AMediaFormat {
    struct Value {
        enum class Type { kInt32, kInt64, kString, kBuffer } type = Type::kInt32;
        int64_t number = 0;
        std::string text;
        std::vector<uint8_t> bytes;
    };
    std::map<std::string, Value> values;
    // The extractor's stream, exactly (null for a format Nano built).
    ParPtr parameters;
};

namespace {

void setInt32(AMediaFormat* f, const char* key, int32_t v) {
    AMediaFormat::Value& x = f->values[key];
    x = AMediaFormat::Value();
    x.type = AMediaFormat::Value::Type::kInt32;
    x.number = v;
}

void setInt64(AMediaFormat* f, const char* key, int64_t v) {
    AMediaFormat::Value& x = f->values[key];
    x = AMediaFormat::Value();
    x.type = AMediaFormat::Value::Type::kInt64;
    x.number = v;
}

void setString(AMediaFormat* f, const char* key, const std::string& v) {
    AMediaFormat::Value& x = f->values[key];
    x = AMediaFormat::Value();
    x.type = AMediaFormat::Value::Type::kString;
    x.text = v;
}

void setBuffer(AMediaFormat* f, const char* key, const uint8_t* data, size_t size) {
    AMediaFormat::Value& x = f->values[key];
    x = AMediaFormat::Value();
    x.type = AMediaFormat::Value::Type::kBuffer;
    if (data && size) x.bytes.assign(data, data + size);
}

const AMediaFormat::Value* find(const AMediaFormat* f, const char* key, AMediaFormat::Value::Type type) {
    if (!f || !key) return nullptr;
    auto it = f->values.find(key);
    if (it == f->values.end() || it->second.type != type) return nullptr;
    return &it->second;
}

bool findInt32(const AMediaFormat* f, const char* key, int32_t* out) {
    const AMediaFormat::Value* v = find(f, key, AMediaFormat::Value::Type::kInt32);
    if (!v) return false;
    if (out) *out = (int32_t)v->number;
    return true;
}

const char* findString(const AMediaFormat* f, const char* key) {
    const AMediaFormat::Value* v = find(f, key, AMediaFormat::Value::Type::kString);
    return v ? v->text.c_str() : nullptr;
}

const std::vector<uint8_t>* findBuffer(const AMediaFormat* f, const char* key) {
    const AMediaFormat::Value* v = find(f, key, AMediaFormat::Value::Type::kBuffer);
    return v ? &v->bytes : nullptr;
}

int32_t clampInt32(int64_t v) {
    return v > INT32_MAX ? INT32_MAX : v < INT32_MIN ? INT32_MIN : (int32_t)v;
}

}  // namespace

extern "C" {

AMediaFormat* AMediaFormat_new(void) {
    return new AMediaFormat();
}

media_status_t AMediaFormat_delete(AMediaFormat* format) {
    delete format;
    return AMEDIA_OK;
}

bool AMediaFormat_getInt32(AMediaFormat* format, const char* name, int32_t* out) {
    return findInt32(format, name, out);
}

bool AMediaFormat_getInt64(AMediaFormat* format, const char* name, int64_t* out) {
    const AMediaFormat::Value* v = find(format, name, AMediaFormat::Value::Type::kInt64);
    if (!v) return false;
    if (out) *out = v->number;
    return true;
}

bool AMediaFormat_getString(AMediaFormat* format, const char* name, const char** out) {
    const char* s = findString(format, name);
    if (out) *out = s;
    return s != nullptr;
}

// The NDK's getter for a buffer value (the file format's "albumart", a track's csd). Nano calls none
// today, so the layer-2 stub header does not declare it; it has the NDK's signature, for the host
// tests (nano/test/unit/media_apps) and any later caller. The bytes stay the format's.
bool AMediaFormat_getBuffer(AMediaFormat* format, const char* name, void** data, size_t* size) {
    const std::vector<uint8_t>* b = findBuffer(format, name);
    if (!b) return false;
    if (data) *data = const_cast<uint8_t*>(b->data());
    if (size) *size = b->size();
    return true;
}

void AMediaFormat_setInt32(AMediaFormat* format, const char* name, int32_t value) {
    if (format && name) setInt32(format, name, value);
}

void AMediaFormat_setString(AMediaFormat* format, const char* name, const char* value) {
    if (format && name) setString(format, name, value ? value : "");
}

void AMediaFormat_setBuffer(AMediaFormat* format, const char* name, const void* data, size_t size) {
    if (format && name) setBuffer(format, name, static_cast<const uint8_t*>(data), size);
}

}  // extern "C"

// ---- AMediaDataSource -----------------------------------------------------------------------------

struct AMediaDataSource {
    void* userdata = nullptr;
    AMediaDataSourceReadAt readAt = nullptr;
    AMediaDataSourceGetSize getSize = nullptr;
    AMediaDataSourceClose close = nullptr;
};

extern "C" {

AMediaDataSource* AMediaDataSource_new(void) {
    return new AMediaDataSource();
}

void AMediaDataSource_delete(AMediaDataSource* source) {
    delete source;
}

void AMediaDataSource_setUserdata(AMediaDataSource* source, void* userdata) {
    if (source) source->userdata = userdata;
}

void AMediaDataSource_setReadAt(AMediaDataSource* source, AMediaDataSourceReadAt readAt) {
    if (source) source->readAt = readAt;
}

void AMediaDataSource_setGetSize(AMediaDataSource* source, AMediaDataSourceGetSize getSize) {
    if (source) source->getSize = getSize;
}

void AMediaDataSource_setClose(AMediaDataSource* source, AMediaDataSourceClose close) {
    if (source) source->close = close;
}

}  // extern "C"

// ---- AMediaExtractor ------------------------------------------------------------------------------

namespace {

struct ExtractorTrack {
    int stream = -1;
    std::string ffName;
    AVBSFContext* bsf = nullptr;    // avcC/hvcC to Annex B
    bool stripAdts = false;
    bool selected = false;
    int64_t lastUs = 0;
    AMediaFormat format;
};

struct Sample {
    AVPacket* packet;
    int track;
    int64_t timeUs;
};

// A readAt that returned 0 (no data yet, not the end) is tried again this many times, 5 ms apart.
constexpr int kEmptyReadRetries = 400;
constexpr int kIoBufferSize = 64 * 1024;
// The largest sample readSampleData copies is the caller's buffer; this is only the key Android
// sets for a codec's input buffers (NanoVideo's fed path copies up to the codec's capacity).
constexpr int32_t kDefaultMaxInputSize = 2 * 1024 * 1024;
// The most samples a seek's landing drops (CU-MEDIA-APPS): about 7 minutes of AAC, more than any
// index gap; a stream whose timestamps never reach the target is played from where the seek left it.
constexpr int kMaxLandSkip = 20000;

}  // namespace

struct AMediaExtractor {
    AVFormatContext* fmt = nullptr;
    AVIOContext* io = nullptr;
    // setDataSourceFd
    int fd = -1;
    int64_t fdOffset = 0;
    int64_t fdLength = 0;
    int64_t pos = 0;
    // setDataSourceCustom
    AMediaDataSource source;
    bool custom = false;

    std::vector<ExtractorTrack> tracks;
    std::vector<int> streamTrack;     // stream index -> track, or -1
    std::deque<Sample> queue;
    bool eof = false;
    AVPacket* readPacket = nullptr;
    int64_t startUs = 0;
    AMediaFormat fileFormat;
    bool loggedSmallBuffer = false;
    // After a seek with only audio selected (landTrack): the samples that end before landUs (or,
    // landAtOrAfter, that start before it) are dropped as they are read, at most kMaxLandSkip of
    // them, so the first sample read holds the target (AV_NOPTS_VALUE: no landing). A sample with
    // no duration that starts before landUs is held back (landHeld) until the next one shows
    // whether it holds the target.
    int64_t landUs = AV_NOPTS_VALUE;
    int landTrack = -1;
    bool landAtOrAfter = false;
    int landSkipped = 0;
    AVPacket* landHeld = nullptr;
    int64_t landHeldUs = 0;
};

namespace {

int readFd(void* opaque, uint8_t* buf, int size) {
    AMediaExtractor* ex = static_cast<AMediaExtractor*>(opaque);
    const int64_t left = ex->fdLength - ex->pos;
    if (left <= 0 || size <= 0) return AVERROR_EOF;
    const size_t n = (size_t)std::min<int64_t>(size, left);
    ssize_t r;
    do {
        r = pread(ex->fd, buf, n, (off_t)(ex->fdOffset + ex->pos));
    } while (r < 0 && errno == EINTR);
    if (r < 0) return AVERROR(errno);
    if (r == 0) return AVERROR_EOF;
    ex->pos += r;
    return (int)r;
}

int64_t seekFd(void* opaque, int64_t offset, int whence) {
    AMediaExtractor* ex = static_cast<AMediaExtractor*>(opaque);
    if (whence & AVSEEK_SIZE) return ex->fdLength;
    whence &= ~AVSEEK_FORCE;
    int64_t to;
    if (whence == SEEK_SET) {
        to = offset;
    } else if (whence == SEEK_CUR) {
        to = ex->pos + offset;
    } else if (whence == SEEK_END) {
        to = ex->fdLength + offset;
    } else {
        return AVERROR(EINVAL);
    }
    if (to < 0) return AVERROR(EINVAL);
    ex->pos = to;
    return to;
}

int64_t customSize(AMediaExtractor* ex) {
    if (!ex->source.getSize) return -1;
    const ssize_t s = ex->source.getSize(ex->source.userdata);
    return s >= 0 ? (int64_t)s : -1;
}

int readCustom(void* opaque, uint8_t* buf, int size) {
    AMediaExtractor* ex = static_cast<AMediaExtractor*>(opaque);
    if (!ex->source.readAt || size <= 0) return AVERROR_EOF;
    for (int tries = 0;; tries++) {
        const ssize_t r = ex->source.readAt(ex->source.userdata, (off64_t)ex->pos, buf, (size_t)size);
        if (r > 0) {
            ex->pos += r;
            return (int)r;
        }
        if (r < 0 || tries >= kEmptyReadRetries) return AVERROR_EOF;
        usleep(5000);
    }
}

int64_t seekCustom(void* opaque, int64_t offset, int whence) {
    AMediaExtractor* ex = static_cast<AMediaExtractor*>(opaque);
    if (whence & AVSEEK_SIZE) {
        const int64_t s = customSize(ex);
        return s >= 0 ? s : AVERROR(ENOSYS);
    }
    whence &= ~AVSEEK_FORCE;
    int64_t to;
    if (whence == SEEK_SET) {
        to = offset;
    } else if (whence == SEEK_CUR) {
        to = ex->pos + offset;
    } else if (whence == SEEK_END) {
        const int64_t s = customSize(ex);
        if (s < 0) return AVERROR(ENOSYS);
        to = s + offset;
    } else {
        return AVERROR(EINVAL);
    }
    if (to < 0) return AVERROR(EINVAL);
    ex->pos = to;
    return to;
}

int64_t toUs(int64_t ts, AVRational tb) {
    return av_rescale_q(ts, tb, kUs);
}

// A metadata value of the container, or of its first audio stream (Ogg keeps Vorbis comments there).
const char* metadata(const AMediaExtractor* ex, const char* key) {
    const AVDictionaryEntry* e = av_dict_get(ex->fmt->metadata, key, nullptr, 0);
    if (e && e->value && *e->value) return e->value;
    for (unsigned i = 0; i < ex->fmt->nb_streams; i++) {
        const AVStream* st = ex->fmt->streams[i];
        if (st->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) continue;
        e = av_dict_get(st->metadata, key, nullptr, 0);
        if (e && e->value && *e->value) return e->value;
        break;
    }
    return nullptr;
}

void buildFileFormat(AMediaExtractor* ex) {
    AMediaFormat& f = ex->fileFormat;
    const char* mime = nm::containerMime(ex->fmt->iformat ? ex->fmt->iformat->name : nullptr);
    if (mime && *mime) setString(&f, AMEDIAFORMAT_KEY_MIME, mime);
    if (ex->fmt->duration > 0) setInt64(&f, AMEDIAFORMAT_KEY_DURATION, toUs(ex->fmt->duration, {1, AV_TIME_BASE}));
    setInt64(&f, kKeyStartUs, ex->startUs);
    struct Row {
        const char* key;
        const char* ffKey;
    };
    const Row rows[] = {
        {AMEDIAFORMAT_KEY_TITLE, "title"},
        {AMEDIAFORMAT_KEY_ARTIST, "artist"},
        {AMEDIAFORMAT_KEY_ALBUM, "album"},
        {AMEDIAFORMAT_KEY_GENRE, "genre"},
        {AMEDIAFORMAT_KEY_CDTRACKNUMBER, "track"},
        {kKeyAlbumArtist, "album_artist"},
        {kKeyComposer, "composer"},
        {kKeyDiscNumber, "disc"},
        {kKeyCompilation, "compilation"},
        {kKeyDate, "date"},
    };
    for (const Row& r : rows) {
        const char* v = metadata(ex, r.ffKey);
        if (v) setString(&f, r.key, v);
    }
    if (!findString(&f, AMEDIAFORMAT_KEY_ARTIST)) {
        const char* v = metadata(ex, "album_artist");
        if (v) setString(&f, AMEDIAFORMAT_KEY_ARTIST, v);
    }
    // Android's year is the four digits of ID3's TYER or TDRC; FFmpeg calls both "date".
    const char* date = metadata(ex, "date");
    if (!date) date = metadata(ex, "year");
    if (date && strlen(date) >= 4) setString(&f, AMEDIAFORMAT_KEY_YEAR, std::string(date, 4));
    // The embedded cover (ID3 APIC, FLAC or Vorbis METADATA_BLOCK_PICTURE, MP4 covr): FFmpeg makes
    // it an attached-picture stream, which is no track (buildTracks); Android gives its bytes, the
    // image file as stored, as the "albumart" buffer. The first one, the front cover as a rule.
    for (unsigned i = 0; i < ex->fmt->nb_streams; i++) {
        const AVStream* st = ex->fmt->streams[i];
        if (!(st->disposition & AV_DISPOSITION_ATTACHED_PIC)) continue;
        const AVPacket& pic = st->attached_pic;
        if (pic.data && pic.size > 0 && pic.size <= kMaxAlbumArtBytes) {
            setBuffer(&f, kKeyAlbumArt, pic.data, (size_t)pic.size);
            break;
        }
    }
}

void buildTrackFormat(AMediaExtractor* ex, ExtractorTrack* t, const AVStream* st, const AVCodecParameters* par,
                      const std::string& mime) {
    AMediaFormat& f = t->format;
    setString(&f, AMEDIAFORMAT_KEY_MIME, mime);
    if (st->duration != AV_NOPTS_VALUE && st->duration > 0) {
        setInt64(&f, AMEDIAFORMAT_KEY_DURATION, toUs(st->duration, st->time_base));
    } else if (ex->fmt->duration > 0) {
        setInt64(&f, AMEDIAFORMAT_KEY_DURATION, toUs(ex->fmt->duration, {1, AV_TIME_BASE}));
    }
    if (par->bit_rate > 0) setInt32(&f, AMEDIAFORMAT_KEY_BIT_RATE, clampInt32(par->bit_rate));
    const AVDictionaryEntry* lang = av_dict_get(st->metadata, "language", nullptr, 0);
    setString(&f, AMEDIAFORMAT_KEY_LANGUAGE, lang && lang->value && *lang->value ? lang->value : "und");

    const uint8_t* x = par->extradata;
    const size_t xn = par->extradata_size > 0 ? (size_t)par->extradata_size : 0;
    if (par->codec_type == AVMEDIA_TYPE_VIDEO) {
        setInt32(&f, AMEDIAFORMAT_KEY_WIDTH, par->width);
        setInt32(&f, AMEDIAFORMAT_KEY_HEIGHT, par->height);
        if (st->avg_frame_rate.num > 0 && st->avg_frame_rate.den > 0)
            setInt32(&f, kKeyFrameRate, (int32_t)(av_q2d(st->avg_frame_rate) + 0.5));
        const AVPacketSideData* turned = av_packet_side_data_get(
            st->codecpar->coded_side_data, st->codecpar->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
        if (turned && turned->size >= 9 * sizeof(int32_t)) {
            int32_t matrix[9];
            memcpy(matrix, turned->data, sizeof(matrix));
            const int degrees = nm::rotationOfMatrix(matrix);
            if (degrees != 0) setInt32(&f, kKeyRotation, degrees);
        }
        int64_t maxInput = (int64_t)par->width * par->height * 3 / 2 + 64 * 1024;
        setInt32(&f, kKeyMaxInputSize, clampInt32(std::max<int64_t>(maxInput, kDefaultMaxInputSize)));
    } else if (par->codec_type == AVMEDIA_TYPE_AUDIO) {
        setInt32(&f, AMEDIAFORMAT_KEY_SAMPLE_RATE, par->sample_rate);
        setInt32(&f, AMEDIAFORMAT_KEY_CHANNEL_COUNT, par->ch_layout.nb_channels);
        const int enc = nm::pcmEncodingOf(t->ffName.c_str());
        if (enc) setInt32(&f, AMEDIAFORMAT_KEY_PCM_ENCODING, enc);
    }

    // csd as Android's extractors give it (MediaCsd.h).
    const std::string& n = t->ffName;
    if (n == "h264") {
        nm::Bytes sps, pps;
        if (nm::h264Csd(x, xn, &sps, &pps)) {
            setBuffer(&f, AMEDIAFORMAT_KEY_CSD_0, sps.data(), sps.size());
            setBuffer(&f, AMEDIAFORMAT_KEY_CSD_1, pps.data(), pps.size());
        }
    } else if (n == "hevc") {
        nm::Bytes c = nm::hevcCsd(x, xn);
        if (!c.empty()) setBuffer(&f, AMEDIAFORMAT_KEY_CSD_0, c.data(), c.size());
    } else if (n == "aac") {
        // ADTS streams have theirs from buildTracks (adtsExtradata), the same bytes the decoder gets.
        if (xn > 0) setBuffer(&f, AMEDIAFORMAT_KEY_CSD_0, x, xn);
    } else if (n == "vorbis") {
        std::vector<nm::Bytes> h;
        if (nm::splitXiph(x, xn, &h)) {
            setBuffer(&f, AMEDIAFORMAT_KEY_CSD_0, h[0].data(), h[0].size());
            setBuffer(&f, AMEDIAFORMAT_KEY_CSD_1, h[2].data(), h[2].size());
        }
    } else if (n == "opus") {
        if (xn > 0) setBuffer(&f, AMEDIAFORMAT_KEY_CSD_0, x, xn);
        const nm::Bytes delay = nm::le64((int64_t)par->initial_padding * 1000000000LL / 48000);
        const nm::Bytes preroll = nm::le64(80000000LL);   // 80 ms, Android's value
        setBuffer(&f, AMEDIAFORMAT_KEY_CSD_1, delay.data(), delay.size());
        setBuffer(&f, AMEDIAFORMAT_KEY_CSD_2, preroll.data(), preroll.size());
    } else if (n == "flac") {
        if (xn == 34) {
            nm::Bytes c = nm::flacCsd(x, xn);
            setBuffer(&f, AMEDIAFORMAT_KEY_CSD_0, c.data(), c.size());
        } else if (xn > 0) {
            setBuffer(&f, AMEDIAFORMAT_KEY_CSD_0, x, xn);
        }
    } else if (xn > 0 && par->codec_type == AVMEDIA_TYPE_VIDEO) {
        setBuffer(&f, AMEDIAFORMAT_KEY_CSD_0, x, xn);   // MPEG-4's VOL, MPEG-2's sequence header
    }
}

// An ADTS stream's AudioSpecificConfig as the extradata of its parameters, since the extractor gives
// its samples without their ADTS headers (MediaCsd.h adtsConfig). FFmpeg's profile is ADTS's object
// type less one, or HE-AAC / HE-AACv2 once avformat_find_stream_info's decode saw SBR / PS; the
// sample rate is then the SBR output rate. False when no config can be made (a rate with no index).
bool adtsExtradata(AVCodecParameters* par) {
    const bool sbr = par->profile == AV_PROFILE_AAC_HE || par->profile == AV_PROFILE_AAC_HE_V2;
    const bool ps = par->profile == AV_PROFILE_AAC_HE_V2;
    const int objectType =
        par->profile >= AV_PROFILE_AAC_MAIN && par->profile <= AV_PROFILE_AAC_LTP ? par->profile + 1 : 2;
    const nm::Bytes c = nm::adtsConfig(objectType, sbr, ps, par->sample_rate, par->ch_layout.nb_channels);
    if (c.empty()) return false;
    uint8_t* x = static_cast<uint8_t*>(av_mallocz(c.size() + AV_INPUT_BUFFER_PADDING_SIZE));
    if (!x) return false;
    memcpy(x, c.data(), c.size());
    av_freep(&par->extradata);
    par->extradata = x;
    par->extradata_size = (int)c.size();
    return true;
}

void buildTracks(AMediaExtractor* ex) {
    ex->streamTrack.assign(ex->fmt->nb_streams, -1);
    const bool subtitles = nm::listsSubtitles(ex->fmt->iformat ? ex->fmt->iformat->name : nullptr);
    for (unsigned i = 0; i < ex->fmt->nb_streams; i++) {
        AVStream* st = ex->fmt->streams[i];
        st->discard = AVDISCARD_ALL;   // until selected
        const AVCodecParameters* p = st->codecpar;
        if (st->disposition & AV_DISPOSITION_ATTACHED_PIC) continue;   // cover art: metadata, not a track
        const char* kind = p->codec_type == AVMEDIA_TYPE_VIDEO   ? "video"
                           : p->codec_type == AVMEDIA_TYPE_AUDIO ? "audio"
                           : p->codec_type == AVMEDIA_TYPE_SUBTITLE ? "text"
                                                                    : nullptr;
        if (!kind || p->codec_id == AV_CODEC_ID_NONE) continue;
        if (p->codec_type == AVMEDIA_TYPE_SUBTITLE && !subtitles) continue;
        ExtractorTrack t;
        t.stream = (int)i;
        t.ffName = avcodec_get_name(p->codec_id);
        std::string mime = nm::mimeForCodec(t.ffName.c_str(), kind);
        if (mime.empty()) mime = "application/octet-stream";
        if (p->codec_type == AVMEDIA_TYPE_AUDIO) {
            // Android's extractors do not list audio they do not know. NanoAudio plays a track with no
            // decoder as plain samples: compressed data (DTS, ALAC) would be loud noise.
            if (!nm::codecForMime(mime.c_str()) || !avcodec_find_decoder(p->codec_id)) {
                ALOGW("extractor: no decoder for %s; the track is left out", t.ffName.c_str());
                continue;
            }
            if (p->sample_rate > kMaxSampleRate || p->ch_layout.nb_channels > kMaxChannels) {
                ALOGW("extractor: %s at %d Hz with %d channels; the track is left out", t.ffName.c_str(),
                      p->sample_rate, p->ch_layout.nb_channels);
                continue;
            }
        }
        ParPtr par = copyParameters(p);
        if (!par) continue;
        // avcC and hvcC (MP4, Matroska) to Annex B, as Android's extractors give H.264 and HEVC.
        if ((p->codec_id == AV_CODEC_ID_H264 || p->codec_id == AV_CODEC_ID_HEVC) && p->extradata_size >= 7 &&
            p->extradata[0] == 1) {
            const AVBitStreamFilter* filter =
                av_bsf_get_by_name(p->codec_id == AV_CODEC_ID_H264 ? "h264_mp4toannexb" : "hevc_mp4toannexb");
            AVBSFContext* bsf = nullptr;
            if (filter && av_bsf_alloc(filter, &bsf) == 0 && avcodec_parameters_copy(bsf->par_in, p) >= 0) {
                bsf->time_base_in = st->time_base;
                if (av_bsf_init(bsf) == 0 && avcodec_parameters_copy(par.get(), bsf->par_out) >= 0) {
                    t.bsf = bsf;
                    bsf = nullptr;
                }
            }
            av_bsf_free(&bsf);
            if (!t.bsf) ALOGW("extractor: no mp4toannexb filter; %s samples stay length-prefixed", t.ffName.c_str());
        }
        t.stripAdts = p->codec_id == AV_CODEC_ID_AAC && p->extradata_size == 0;
        if (t.stripAdts && !adtsExtradata(par.get()))
            ALOGW("extractor: ADTS AAC at %d Hz has no AudioSpecificConfig; the decoder guesses", par->sample_rate);
        buildTrackFormat(ex, &t, st, par.get(), mime);
        t.format.parameters = par;
        ex->streamTrack[i] = (int)ex->tracks.size();
        ex->tracks.push_back(std::move(t));
    }
}

media_status_t openInput(AMediaExtractor* ex, int (*read)(void*, uint8_t*, int), int64_t (*seek)(void*, int64_t, int),
                         bool seekable) {
    initFfmpeg();
    uint8_t* buf = static_cast<uint8_t*>(av_malloc(kIoBufferSize));
    if (!buf) return AMEDIA_ERROR_UNKNOWN;
    ex->io = avio_alloc_context(buf, kIoBufferSize, 0, ex, read, nullptr, seek);
    if (!ex->io) {
        av_free(buf);
        return AMEDIA_ERROR_UNKNOWN;
    }
    ex->io->seekable = seekable ? AVIO_SEEKABLE_NORMAL : 0;
    ex->fmt = avformat_alloc_context();
    if (!ex->fmt) return AMEDIA_ERROR_UNKNOWN;
    ex->fmt->pb = ex->io;
    int r = avformat_open_input(&ex->fmt, "", nullptr, nullptr);   // frees fmt on failure
    if (r < 0) {
        ALOGW("extractor: no container recognised: %s", errorText(r).c_str());
        ex->fmt = nullptr;
        return AMEDIA_ERROR_UNKNOWN;
    }
    r = avformat_find_stream_info(ex->fmt, nullptr);
    if (r < 0) ALOGW("extractor: stream parameters incomplete: %s", errorText(r).c_str());
    ex->startUs = ex->fmt->start_time != AV_NOPTS_VALUE ? ex->fmt->start_time : 0;   // AV_TIME_BASE is 1 MHz
    ex->readPacket = av_packet_alloc();
    if (!ex->readPacket) return AMEDIA_ERROR_UNKNOWN;
    buildTracks(ex);
    buildFileFormat(ex);
    return AMEDIA_OK;
}

void clearQueue(AMediaExtractor* ex) {
    for (Sample& s : ex->queue) av_packet_free(&s.packet);
    ex->queue.clear();
    av_packet_free(&ex->landHeld);
    ex->landUs = AV_NOPTS_VALUE;
}

// The landing's held sample into the queue (it holds the target), and the landing over.
void landHere(AMediaExtractor* ex, bool keepHeld) {
    if (ex->landHeld) {
        if (keepHeld) {
            ex->queue.push_back({ex->landHeld, ex->landTrack, ex->landHeldUs});
        } else {
            av_packet_free(&ex->landHeld);
        }
        ex->landHeld = nullptr;
    }
    ex->landUs = AV_NOPTS_VALUE;
}

// A sample of the landing's track after a seek (seekTo): true when it was taken here (dropped as
// wholly before the target, or held back), false when it goes into the queue (the landing is over).
// Android's audio extractors start at the sample that holds the target; FFmpeg's index entry can be
// seconds before it.
bool landing(AMediaExtractor* ex, AVPacket* p, bool timed, int64_t us, int64_t durUs) {
    if (!timed || ex->landSkipped >= kMaxLandSkip) {
        landHere(ex, true);
        return false;
    }
    if (ex->landAtOrAfter) {   // NEXT_SYNC: the first sample at or after the target
        if (us < ex->landUs) {
            ex->landSkipped++;
            av_packet_free(&p);
            return true;
        }
        landHere(ex, false);
        return false;
    }
    if (durUs > 0 ? us + durUs <= ex->landUs : us < ex->landUs) {
        ex->landSkipped++;
        av_packet_free(&ex->landHeld);
        if (durUs > 0) {
            av_packet_free(&p);   // wholly before the target
        } else {
            ex->landHeld = p;     // may hold the target: the next sample tells
            ex->landHeldUs = us;
        }
        return true;
    }
    // This sample holds the target, or starts after it, when a held one (no duration) holds it.
    landHere(ex, us > ex->landUs);
    return false;
}

// One packet of a selected track into the queue, through its filter; takes pkt's reference.
void enqueue(AMediaExtractor* ex, int track, AVPacket* pkt) {
    ExtractorTrack& t = ex->tracks[(size_t)track];
    const AVStream* st = ex->fmt->streams[t.stream];
    auto push = [&](AVPacket* p, AVRational tb) {
        if (t.stripAdts) {
            const size_t h = nm::adtsHeaderSize(p->data, p->size > 0 ? (size_t)p->size : 0);
            if (h > 0 && (int)h < p->size) {
                p->data += h;
                p->size -= (int)h;
            }
        }
        const int64_t ts = p->pts != AV_NOPTS_VALUE ? p->pts : p->dts;
        if (ts != AV_NOPTS_VALUE) t.lastUs = toUs(ts, tb) - ex->startUs;
        if (ex->landUs != AV_NOPTS_VALUE && track == ex->landTrack &&
            landing(ex, p, ts != AV_NOPTS_VALUE, t.lastUs, p->duration > 0 ? toUs(p->duration, tb) : 0)) {
            return;   // dropped or held back by a seek's landing
        }
        ex->queue.push_back({p, track, t.lastUs});
    };
    if (t.bsf) {
        if (av_bsf_send_packet(t.bsf, pkt) < 0) {
            av_packet_unref(pkt);
            return;
        }
        for (;;) {
            AVPacket* out = av_packet_alloc();
            if (!out) return;
            if (av_bsf_receive_packet(t.bsf, out) < 0) {
                av_packet_free(&out);
                return;
            }
            push(out, t.bsf->time_base_out);
        }
    }
    AVPacket* out = av_packet_alloc();
    if (!out) {
        av_packet_unref(pkt);
        return;
    }
    av_packet_move_ref(out, pkt);
    push(out, st->time_base);
}

// Reads until a selected track has a sample queued, or the end; true when one is queued.
bool fill(AMediaExtractor* ex) {
    if (!ex->fmt) return false;
    bool anySelected = false;
    for (const ExtractorTrack& t : ex->tracks) anySelected = anySelected || t.selected;
    if (!anySelected) return false;   // as Android's: no sample until a track is selected (nothing read)
    int again = 0;
    while (ex->queue.empty() && !ex->eof) {
        const int r = av_read_frame(ex->fmt, ex->readPacket);
        if (r == AVERROR(EAGAIN) && again++ < 100) {
            usleep(5000);
            continue;
        }
        if (r < 0) {
            ex->eof = true;
            if (ex->landUs != AV_NOPTS_VALUE) landHere(ex, true);   // the held last sample holds the target
            break;
        }
        const int s = ex->readPacket->stream_index;
        const int t = s >= 0 && s < (int)ex->streamTrack.size() ? ex->streamTrack[(size_t)s] : -1;
        if (t < 0 || !ex->tracks[(size_t)t].selected) {
            av_packet_unref(ex->readPacket);
            continue;
        }
        enqueue(ex, t, ex->readPacket);
    }
    return !ex->queue.empty();
}

}  // namespace

extern "C" {

AMediaExtractor* AMediaExtractor_new(void) {
    return new AMediaExtractor();
}

media_status_t AMediaExtractor_delete(AMediaExtractor* ex) {
    if (!ex) return AMEDIA_OK;
    clearQueue(ex);
    for (ExtractorTrack& t : ex->tracks) av_bsf_free(&t.bsf);
    av_packet_free(&ex->readPacket);
    if (ex->fmt) avformat_close_input(&ex->fmt);   // custom I/O: the context below is ours to free
    if (ex->io) {
        av_freep(&ex->io->buffer);
        avio_context_free(&ex->io);
    }
    if (ex->fd >= 0) ::close(ex->fd);
    // As Android's data source wrapper, the extractor closes the source when it is done with it.
    if (ex->custom && ex->source.close) ex->source.close(ex->source.userdata);
    delete ex;
    return AMEDIA_OK;
}

media_status_t AMediaExtractor_setDataSourceFd(AMediaExtractor* ex, int fd, off64_t offset, off64_t length) {
    if (!ex || fd < 0 || offset < 0 || ex->fmt || ex->io) return AMEDIA_ERROR_UNKNOWN;
    if (length <= 0) {
        struct stat st;
        if (fstat(fd, &st) != 0 || st.st_size <= offset) return AMEDIA_ERROR_UNKNOWN;
        length = st.st_size - offset;
    }
    ex->fd = fcntl(fd, F_DUPFD_CLOEXEC, 0);   // the caller closes its own (NanoVideo does at once)
    if (ex->fd < 0) return AMEDIA_ERROR_UNKNOWN;
    ex->fdOffset = offset;
    ex->fdLength = length;
    ex->pos = 0;
    return openInput(ex, readFd, seekFd, true);
}

media_status_t AMediaExtractor_setDataSource(AMediaExtractor* ex, const char* location) {
    if (!ex || !location) return AMEDIA_ERROR_UNKNOWN;
    const char* path = location;
    if (strncmp(location, "file://", 7) == 0) {
        path = location + 7;
    } else if (strstr(location, "://")) {
        // Nano fetches http(s) itself (NanoHls through a data source); the image's FFmpeg has the file
        // protocol only, as Android's AMediaExtractor here could not fetch either.
        return AMEDIA_ERROR_UNKNOWN;
    }
    const int fd = ::open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return AMEDIA_ERROR_UNKNOWN;
    struct stat st;
    media_status_t r = AMEDIA_ERROR_UNKNOWN;
    if (fstat(fd, &st) == 0 && st.st_size > 0) r = AMediaExtractor_setDataSourceFd(ex, fd, 0, st.st_size);
    ::close(fd);
    return r;
}

media_status_t AMediaExtractor_setDataSourceCustom(AMediaExtractor* ex, AMediaDataSource* source) {
    if (!ex || !source || !source->readAt || ex->fmt || ex->io) return AMEDIA_ERROR_UNKNOWN;
    ex->source = *source;
    ex->custom = true;
    ex->pos = 0;
    return openInput(ex, readCustom, seekCustom, customSize(ex) >= 0);
}

size_t AMediaExtractor_getTrackCount(AMediaExtractor* ex) {
    return ex ? ex->tracks.size() : 0;
}

AMediaFormat* AMediaExtractor_getTrackFormat(AMediaExtractor* ex, size_t idx) {
    if (!ex || idx >= ex->tracks.size()) return nullptr;
    return new AMediaFormat(ex->tracks[idx].format);
}

AMediaFormat* AMediaExtractor_getFileFormat(AMediaExtractor* ex) {
    if (!ex || !ex->fmt) return nullptr;
    return new AMediaFormat(ex->fileFormat);
}

media_status_t AMediaExtractor_selectTrack(AMediaExtractor* ex, size_t idx) {
    if (!ex || idx >= ex->tracks.size()) return AMEDIA_ERROR_UNKNOWN;
    ExtractorTrack& t = ex->tracks[idx];
    t.selected = true;
    ex->fmt->streams[t.stream]->discard = AVDISCARD_DEFAULT;
    return AMEDIA_OK;
}

ssize_t AMediaExtractor_readSampleData(AMediaExtractor* ex, uint8_t* buffer, size_t capacity) {
    if (!ex || !buffer || !fill(ex)) return -1;
    const AVPacket* p = ex->queue.front().packet;
    const size_t n = p->size > 0 ? (size_t)p->size : 0;
    if (n > capacity) {
        // As Android's: a sample larger than the buffer is an error, not a cut sample.
        if (!ex->loggedSmallBuffer) ALOGW("extractor: a %zu-byte sample does not fit a %zu-byte buffer", n, capacity);
        ex->loggedSmallBuffer = true;
        return -1;
    }
    if (n) memcpy(buffer, p->data, n);
    return (ssize_t)n;
}

int64_t AMediaExtractor_getSampleTime(AMediaExtractor* ex) {
    if (!ex || !fill(ex)) return -1;
    return ex->queue.front().timeUs;
}

bool AMediaExtractor_advance(AMediaExtractor* ex) {
    if (!ex || !ex->fmt) return false;
    if (!ex->queue.empty()) {
        av_packet_free(&ex->queue.front().packet);
        ex->queue.pop_front();
    }
    return fill(ex);
}

media_status_t AMediaExtractor_seekTo(AMediaExtractor* ex, int64_t seekPosUs, SeekMode mode) {
    if (!ex || !ex->fmt) return AMEDIA_ERROR_UNKNOWN;
    clearQueue(ex);
    for (ExtractorTrack& t : ex->tracks)
        if (t.bsf) av_bsf_flush(t.bsf);
    ex->eof = false;

    // Seek on the first selected video track (its key frames), else the first selected track.
    const ExtractorTrack* on = nullptr;
    for (const ExtractorTrack& t : ex->tracks) {
        if (!t.selected) continue;
        if (!on) on = &t;
        if (ex->fmt->streams[t.stream]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
            on = &t;
            break;
        }
    }
    const int64_t targetUs = (seekPosUs < 0 ? 0 : seekPosUs) + ex->startUs;
    const int si = on ? on->stream : -1;
    AVStream* st = si >= 0 ? ex->fmt->streams[si] : nullptr;
    int64_t ts = st ? av_rescale_q(targetUs, kUs, st->time_base) : targetUs;

    int r = -1;
    const int m = (int)mode;
    if (m == 2 && st) {
        // AMEDIAEXTRACTOR_SEEK_CLOSEST_SYNC: the nearer of the key frames around the target, when the
        // container has an index; else the one before it.
        const AVIndexEntry* before = avformat_index_get_entry_from_timestamp(st, ts, AVSEEK_FLAG_BACKWARD);
        const AVIndexEntry* after = avformat_index_get_entry_from_timestamp(st, ts, 0);
        if (before && after) {
            ts = (ts - before->timestamp <= after->timestamp - ts) ? before->timestamp : after->timestamp;
        } else if (after && !before) {
            ts = after->timestamp;
        }
        r = av_seek_frame(ex->fmt, si, ts, AVSEEK_FLAG_BACKWARD);
    } else if (m == 1) {
        r = av_seek_frame(ex->fmt, si, ts, 0);   // AMEDIAEXTRACTOR_SEEK_NEXT_SYNC
    }
    if (r < 0) r = av_seek_frame(ex->fmt, si, ts, AVSEEK_FLAG_BACKWARD);
    if (r < 0) r = avformat_seek_file(ex->fmt, -1, INT64_MIN, targetUs, INT64_MAX, 0);
    if (r < 0) {
        ALOGW("extractor: seek to %lld us failed: %s", (long long)seekPosUs, errorText(r).c_str());
        return AMEDIA_ERROR_UNKNOWN;
    }
    // Only audio selected (NanoAudio's extractors): FFmpeg lands on the index entry at or before
    // the target, which for Matroska's sparse cues or an MP3's table of contents can be seconds
    // early, while NanoAudio counts its position from the target. Android's audio extractors land on
    // the sample that holds the target (every audio sample is a sync sample), so the samples before
    // it are dropped as they are read; NEXT_SYNC lands on the first sample at or after it. Video
    // keeps FFmpeg's key frame: its decoder needs it.
    if (st && st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
        ex->landUs = seekPosUs < 0 ? 0 : seekPosUs;
        ex->landTrack = ex->streamTrack[(size_t)si];
        ex->landAtOrAfter = m == 1;
        ex->landSkipped = 0;
    }
    return AMEDIA_OK;
}

}  // extern "C"

// ---- AMediaCodec ----------------------------------------------------------------------------------

namespace {

constexpr int kVideoInputBuffers = 4;
constexpr int kAudioInputBuffers = 8;
constexpr int kSurfaceOutputBuffers = 2;   // each holds a decoded picture (HwDecodeFfmpeg.cpp counts them)
constexpr int kVideoOutputBuffers = 4;
constexpr int kAudioOutputBuffers = 8;
constexpr size_t kMinVideoInput = 2u * 1024 * 1024;
constexpr size_t kMaxVideoInput = 12u * 1024 * 1024;
constexpr size_t kAudioInput = 256u * 1024;
constexpr size_t kLosslessAudioInput = 1024u * 1024;
// Hardware decoding keeps the packets since the last key frame, to start software from there.
constexpr size_t kMaxReplay = 320;

}  // namespace

struct AMediaCodec {
    enum class State { kUninitialized, kConfigured, kRunning, kError };

    std::mutex mu;
    std::condition_variable cv;
    State state = State::kUninitialized;
    std::string mime;           // what it was created for ("" when created by an FFmpeg name)
    std::string ffName;
    bool byName = false;        // a software decoder Nano asked for by name
    bool video = false;

    // Set by configure.
    ParPtr par;
    AVCodecContext* ctx = nullptr;
    bool hasWindow = false;
    std::shared_ptr<nm::VideoSink> sink;
    nm::Codec hwCodec = nm::Codec::kOther;
    bool hardware = false;
    bool firstFrameSeen = false;
    nm::HwTrial trial;          // whether hardware works, or the file is at fault

    struct InBuf {
        std::unique_ptr<uint8_t[]> data;
        size_t capacity = 0;
        bool client = false;    // dequeued, not queued back yet
    };
    std::vector<InBuf> in;
    std::deque<size_t> inFree;
    struct Queued {
        size_t index;
        size_t offset;
        size_t size;
        int64_t ptsUs;
        uint32_t flags;
    };
    std::deque<Queued> inQueued;
    std::deque<AVPacket*> replayQueue;   // sent before the client's packets (after a software reopen)
    std::vector<AVPacket*> replay;       // hardware: the packets since the last key frame
    bool inputEos = false;
    bool drainSent = false;

    struct OutBuf {
        std::vector<uint8_t> data;
        AVFrame* frame = nullptr;
        AMediaCodecBufferInfo info{};
        bool busy = false;      // holds output (queued or with the client)
        bool client = false;    // dequeued by the client
    };
    std::vector<OutBuf> out;
    struct Event {
        bool format;
        size_t index;
        int width, height, rate, channels;
    };
    std::deque<Event> ready;
    bool outputEos = false;
    // The output format: what the queued events announce, and what the client was told.
    int emittedW = 0, emittedH = 0, emittedRate = 0, emittedCh = 0;
    int toldW = 0, toldH = 0, toldRate = 0, toldCh = 0;

    // Audio conversion.
    SwrContext* swr = nullptr;
    AVChannelLayout swrIn{};
    int swrRate = 0;
    int swrFormat = -1;
    int outChannels = 0;
    int64_t nextAudioUs = AV_NOPTS_VALUE;
    // Video: the last frame queued for the client, and after a software reopen the frames already shown.
    int64_t lastQueuedUs = AV_NOPTS_VALUE;
    int64_t dropUntilUs = AV_NOPTS_VALUE;
    nm::SwsCache sws;

    AVFrame* frame = nullptr;
    AVPacket* packet = nullptr;
    int errorsLogged = 0;
};

namespace {

using State = AMediaCodec::State;

AMediaCodec* makeCodec(const char* ffName, const char* mime, bool byName) {
    if (!ffName) return nullptr;
    const AVCodecDescriptor* d = avcodec_descriptor_get_by_name(ffName);
    if (!d || !avcodec_find_decoder(d->id)) {
        ALOGW("codec: this FFmpeg has no %s decoder (%s)", ffName, mime ? mime : "");
        return nullptr;
    }
    initFfmpeg();
    AMediaCodec* c = new AMediaCodec();
    c->ffName = ffName;
    c->mime = mime ? mime : "";
    c->byName = byName;
    c->video = d->type == AVMEDIA_TYPE_VIDEO;
    return c;
}

nm::Bytes csdOf(const AMediaFormat* f, const char* key) {
    const std::vector<uint8_t>* b = findBuffer(f, key);
    return b ? *b : nm::Bytes();
}

// Extradata for FFmpeg from Android's csd buffers (MediaCsd.h).
nm::Bytes extradataFor(const std::string& name, const AMediaFormat* f) {
    const nm::Bytes c0 = csdOf(f, AMEDIAFORMAT_KEY_CSD_0);
    const nm::Bytes c1 = csdOf(f, AMEDIAFORMAT_KEY_CSD_1);
    const nm::Bytes c2 = csdOf(f, AMEDIAFORMAT_KEY_CSD_2);
    if (name == "vorbis") {
        if (!c0.empty() && !c1.empty()) return nm::joinXiph({c0, nm::vorbisEmptyComment(), c1});
        return c0;
    }
    if (name == "aac" || name == "opus" || name == "flac") return c0;
    nm::Bytes all = c0;
    all.insert(all.end(), c1.begin(), c1.end());
    all.insert(all.end(), c2.begin(), c2.end());
    return all;
}

// The stream to decode: the extractor's exact parameters when the format has them and the MIME type
// still names their codec, else parameters made from the keys (a format Nano built).
ParPtr parametersFor(const AMediaFormat* f, const std::string& mime, const std::string& createdFor) {
    if (f->parameters) {
        const AVCodecParameters* p = f->parameters.get();
        const char* kind = p->codec_type == AVMEDIA_TYPE_VIDEO ? "video" : "audio";
        if (nm::mimeForCodec(avcodec_get_name(p->codec_id), kind) == mime) return copyParameters(p);
    }
    const char* name = nm::codecForMime(mime.c_str());
    if (!name) name = createdFor.c_str();
    if (mime == "audio/raw") {
        int32_t enc = nm::kPcm16;
        findInt32(f, AMEDIAFORMAT_KEY_PCM_ENCODING, &enc);
        name = nm::pcmCodecName(enc);
        if (!name) {
            ALOGW("codec: audio/raw with pcm-encoding %d is not supported", enc);
            return nullptr;
        }
    }
    const AVCodecDescriptor* d = avcodec_descriptor_get_by_name(name);
    if (!d) return nullptr;
    ParPtr par = copyParameters(nullptr);
    if (!par) return nullptr;
    par->codec_type = d->type;
    par->codec_id = d->id;
    int32_t v = 0;
    if (d->type == AVMEDIA_TYPE_VIDEO) {
        if (findInt32(f, AMEDIAFORMAT_KEY_WIDTH, &v) && v > 0) par->width = v;
        if (findInt32(f, AMEDIAFORMAT_KEY_HEIGHT, &v) && v > 0) par->height = v;
    } else {
        if (findInt32(f, AMEDIAFORMAT_KEY_SAMPLE_RATE, &v) && v > 0) par->sample_rate = v;
        int32_t ch = 0;
        if (findInt32(f, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &ch) && ch > 0) av_channel_layout_default(&par->ch_layout, ch);
    }
    const nm::Bytes x = extradataFor(name, f);
    if (!x.empty()) {
        par->extradata = static_cast<uint8_t*>(av_mallocz(x.size() + AV_INPUT_BUFFER_PADDING_SIZE));
        if (!par->extradata) return nullptr;
        memcpy(par->extradata, x.data(), x.size());
        par->extradata_size = (int)x.size();
    }
    if (std::string(name) == "opus") {
        const nm::Bytes c1 = csdOf(f, AMEDIAFORMAT_KEY_CSD_1);
        const int64_t delayNs = nm::readLe64(c1.data(), c1.size());
        if (delayNs > 0) par->initial_padding = (int)(delayNs * 48000 / 1000000000LL);
    }
    return par;
}

void freePackets(std::deque<AVPacket*>* q) {
    for (AVPacket*& p : *q) av_packet_free(&p);
    q->clear();
}

void freePackets(std::vector<AVPacket*>* v) {
    for (AVPacket*& p : *v) av_packet_free(&p);
    v->clear();
}

// Opens c->ctx for c->par: hardware video when the policy says so (HwDecodeFfmpeg.h's sequence).
bool openDecoder(AMediaCodec* c, bool allowHardware) {
    const AVCodec* dec = avcodec_find_decoder(c->par->codec_id);
    if (!dec) {
        ALOGW("codec: no decoder for %s", avcodec_get_name(c->par->codec_id));
        return false;
    }
    bool tryHardware = false;
    if (c->video && c->sink && allowHardware && !c->byName) {
        const nm::Stream s = nm::ff::streamOf(c->par.get());
        c->hwCodec = s.codec;
        const nm::Choice choice = nm::policy().choose(s);
        ALOGI("video: %s %dx%d: %s, %s", avcodec_get_name(c->par->codec_id), s.width, s.height,
              nm::outputName(choice.output), choice.reason.c_str());
        tryHardware = choice.output != nm::Output::kSoftware;
        if (choice.output == nm::Output::kHardwareCopy) c->sink->useMemoryFrames();
    }
    for (int attempt = 0; attempt < 2; attempt++) {
        AVCodecContext* ctx = avcodec_alloc_context3(dec);
        if (!ctx) return false;
        if (avcodec_parameters_to_context(ctx, c->par.get()) < 0) {
            avcodec_free_context(&ctx);
            return false;
        }
        ctx->pkt_timebase = kUs;
        bool hardware = false;
        if (c->video) {
            if (tryHardware && attempt == 0) {
                hardware = nm::ff::prepareHardware(ctx);
                if (!hardware) nm::policy().report(c->hwCodec, nm::Failure::kOpen);
            }
            if (!hardware) {
                nm::ff::prepareSoftware(ctx);
                ctx->max_pixels = kMaxSoftwarePixels;
            }
        }
        const int r = avcodec_open2(ctx, dec, nullptr);
        if (r == 0) {
            c->ctx = ctx;
            c->hardware = hardware;
            c->firstFrameSeen = false;
            return true;
        }
        avcodec_free_context(&ctx);
        if (!hardware) {
            ALOGW("codec: %s did not open: %s", dec->name, errorText(r).c_str());
            return false;
        }
        nm::policy().report(c->hwCodec, nm::Failure::kOpen);   // try again in software
    }
    return false;
}

// The hardware decoder failed: software from the last key frame, the frames already queued dropped.
void reopenSoftware(AMediaCodec* c) {
    ALOGW("video: %s continues in software", avcodec_get_name(c->par->codec_id));
    avcodec_free_context(&c->ctx);
    c->hardware = false;
    if (!openDecoder(c, false)) {
        c->state = State::kError;
        return;
    }
    for (AVPacket* p : c->replay) c->replayQueue.push_back(p);
    c->replay.clear();
    c->dropUntilUs = c->lastQueuedUs;
    c->drainSent = false;
}

bool hasFreeOutput(const AMediaCodec* c) {
    for (const AMediaCodec::OutBuf& o : c->out)
        if (!o.busy) return true;
    return false;
}

size_t takeOutput(AMediaCodec* c) {
    for (size_t i = 0; i < c->out.size(); i++) {
        if (!c->out[i].busy) {
            c->out[i].busy = true;
            c->out[i].client = false;
            return i;
        }
    }
    return c->out.size();
}

void pushFormat(AMediaCodec* c, int w, int h, int rate, int ch) {
    c->emittedW = w;
    c->emittedH = h;
    c->emittedRate = rate;
    c->emittedCh = ch;
    c->ready.push_back({true, 0, w, h, rate, ch});
}

// A decoded picture into an output buffer: the frame itself for a window, else I420 bytes.
void onVideoFrame(AMediaCodec* c, AVFrame* f) {
    if (c->hardware && !c->firstFrameSeen) {
        c->firstFrameSeen = true;
        if (!nm::ff::isHardwareFrame(f)) {
            // FFmpeg fell back inside get_format: the hwaccel did not start. This picture comes
            // again from the software decoder, with its threads. A fed stream may show only now
            // that no hardware decodes it (10-bit, 4:4:4, too large): the block is not at fault.
            const nm::Stream s = nm::ff::streamOf(c->hwCodec, f);
            if (nm::policy().takes(s)) {
                nm::policy().report(c->hwCodec, nm::Failure::kOpen);
            } else {
                ALOGI("video: %s %dx%d, %d-bit%s: no hardware decoder takes it", nm::codecName(s.codec), s.width,
                      s.height, s.bitDepth, s.chroma420 ? "" : ", not 4:2:0");
            }
            reopenSoftware(c);
            return;
        }
        // Parameters made from a MediaFormat do not tell the depth: ask what came out.
        if (!nm::policy().takes(nm::ff::decodedStreamOf(c->hwCodec, c->ctx))) {
            ALOGI("video: %s in hardware gives frames Nano cannot show: software", nm::codecName(c->hwCodec));
            reopenSoftware(c);
            return;
        }
    }
    c->firstFrameSeen = true;
    if (c->hardware && c->sink && c->sink->takeCopyFailure()) {
        nm::policy().report(c->hwCodec, nm::Failure::kDecode);
        reopenSoftware(c);
        return;
    }
    const int64_t us = f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp : f->pts;
    if (nm::ff::isHardwareFrame(f)) {
        if (c->trial.hardwareFrame()) nm::policy().worked(c->hwCodec);
    } else if (c->trial.softwareFrame(us)) {
        nm::policy().report(c->hwCodec, nm::Failure::kDecode);
    }
    if (c->dropUntilUs != AV_NOPTS_VALUE) {
        if (us != AV_NOPTS_VALUE && us <= c->dropUntilUs) return;
        c->dropUntilUs = AV_NOPTS_VALUE;
    }
    // What the window shows: a hardware frame still has the stream's left and top crop.
    const nm::ff::FrameSize size = nm::ff::visibleSizeOf(f);
    if (size.width != c->emittedW || size.height != c->emittedH) pushFormat(c, size.width, size.height, 0, 0);
    const size_t slot = takeOutput(c);
    if (slot >= c->out.size()) return;
    AMediaCodec::OutBuf& o = c->out[slot];
    o.info.offset = 0;
    o.info.flags = 0;
    o.info.presentationTimeUs = us != AV_NOPTS_VALUE ? us : (c->lastQueuedUs != AV_NOPTS_VALUE ? c->lastQueuedUs : 0);
    const int cw = (size.width + 1) / 2, ch = (size.height + 1) / 2;
    if (c->hasWindow) {
        o.frame = av_frame_alloc();
        if (!o.frame) {
            o.busy = false;
            return;
        }
        av_frame_move_ref(o.frame, f);
        o.info.size = clampInt32((int64_t)size.width * size.height + 2LL * cw * ch);   // as a buffer's size
    } else {
        const enum AVPixelFormat i420 = AV_PIX_FMT_YUV420P;
        AVFrame* m = nm::memoryFrame(f, &i420, 1, AV_PIX_FMT_YUV420P, &c->sws);
        if (!m) {
            o.busy = false;
            return;
        }
        o.data.resize((size_t)m->width * m->height + 2u * (size_t)cw * ch);
        uint8_t* p = o.data.data();
        for (int plane = 0; plane < 3; plane++) {
            const int w = plane ? cw : m->width, h = plane ? ch : m->height;
            for (int y = 0; y < h; y++) {
                memcpy(p, m->data[plane] + (size_t)y * m->linesize[plane], (size_t)w);
                p += w;
            }
        }
        o.info.size = (int32_t)o.data.size();
        av_frame_free(&m);
    }
    c->lastQueuedUs = o.info.presentationTimeUs;
    c->ready.push_back({false, slot, 0, 0, 0, 0});
}

// Decoded audio into an output buffer: 16-bit interleaved, mono or stereo (a downmix above two).
void onAudioFrame(AMediaCodec* c, AVFrame* f) {
    const int inCh = f->ch_layout.nb_channels;
    if (inCh <= 0 || f->sample_rate <= 0 || f->sample_rate > kMaxSampleRate || f->nb_samples <= 0) return;
    AVChannelLayout inLayout{};
    if (f->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC) {
        av_channel_layout_default(&inLayout, inCh);
    } else if (av_channel_layout_copy(&inLayout, &f->ch_layout) < 0) {
        return;
    }
    if (!c->swr || f->sample_rate != c->swrRate || f->format != c->swrFormat ||
        av_channel_layout_compare(&inLayout, &c->swrIn) != 0) {
        swr_free(&c->swr);
        const int outCh = inCh >= 2 ? 2 : 1;
        AVChannelLayout outLayout{};
        av_channel_layout_default(&outLayout, outCh);
        int r = swr_alloc_set_opts2(&c->swr, &outLayout, AV_SAMPLE_FMT_S16, f->sample_rate, &inLayout,
                                    (enum AVSampleFormat)f->format, f->sample_rate, 0, nullptr);
        av_channel_layout_uninit(&outLayout);
        if (r >= 0) r = swr_init(c->swr);
        if (r < 0) {
            ALOGW("codec: no conversion for %d-channel %s audio: %s", inCh,
                  av_get_sample_fmt_name((enum AVSampleFormat)f->format), errorText(r).c_str());
            swr_free(&c->swr);
            av_channel_layout_uninit(&inLayout);
            return;
        }
        av_channel_layout_uninit(&c->swrIn);
        av_channel_layout_copy(&c->swrIn, &inLayout);
        c->swrRate = f->sample_rate;
        c->swrFormat = f->format;
        c->outChannels = outCh;
    }
    av_channel_layout_uninit(&inLayout);
    if (f->sample_rate != c->emittedRate || c->outChannels != c->emittedCh)
        pushFormat(c, 0, 0, f->sample_rate, c->outChannels);
    const size_t slot = takeOutput(c);
    if (slot >= c->out.size()) return;
    AMediaCodec::OutBuf& o = c->out[slot];
    const int maxOut = swr_get_out_samples(c->swr, f->nb_samples);
    if (maxOut <= 0) {
        o.busy = false;
        return;
    }
    o.data.resize((size_t)maxOut * (size_t)c->outChannels * 2);
    uint8_t* outPlanes[1] = {o.data.data()};
    const int n = swr_convert(c->swr, outPlanes, maxOut, (const uint8_t**)f->extended_data, f->nb_samples);
    if (n <= 0) {
        o.busy = false;
        return;
    }
    int64_t us = f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp : f->pts;
    if (us == AV_NOPTS_VALUE) us = c->nextAudioUs != AV_NOPTS_VALUE ? c->nextAudioUs : 0;
    c->nextAudioUs = us + (int64_t)n * 1000000 / f->sample_rate;
    o.info.offset = 0;
    o.info.size = n * c->outChannels * 2;
    o.info.presentationTimeUs = us;
    o.info.flags = 0;
    c->ready.push_back({false, slot, 0, 0, 0, 0});
}

bool emitEos(AMediaCodec* c) {
    const size_t slot = takeOutput(c);
    if (slot >= c->out.size()) return false;   // when the client frees one
    AMediaCodec::OutBuf& o = c->out[slot];
    o.info.offset = 0;
    o.info.size = 0;
    o.info.presentationTimeUs = c->lastQueuedUs != AV_NOPTS_VALUE ? c->lastQueuedUs : 0;
    o.info.flags = AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM;
    c->ready.push_back({false, slot, 0, 0, 0, 0});
    c->outputEos = true;
    return true;
}

void onDecodeError(AMediaCodec* c, int r) {
    if (c->video && c->hardware) {
        // FFmpeg refuses a damaged packet with hardware as without. Software gets the same packets
        // now, and what it makes of them says whether the block failed.
        ALOGW("video: %s in hardware: %s", c->ffName.c_str(), errorText(r).c_str());
        int64_t lastUs = AV_NOPTS_VALUE;
        for (const AVPacket* p : c->replay) lastUs = std::max(lastUs, p->pts);
        c->trial.failed(lastUs);
        reopenSoftware(c);
        return;
    }
    if (c->trial.softwareError()) ALOGI("video: software refuses it too: the file is damaged, hardware stays in use");
    // Software decoders skip a broken packet and go on, as Android's do.
    if (c->errorsLogged < 5) {
        ALOGW("codec: %s: %s", c->ffName.c_str(), errorText(r).c_str());
        c->errorsLogged++;
    }
}

// Nothing more comes from the packets the hardware refused: without a word from software, it failed.
void settleTrial(AMediaCodec* c) {
    if (c->trial.ended()) nm::policy().report(c->hwCodec, nm::Failure::kDecode);
}

void keepForReplay(AMediaCodec* c, const AVPacket* p) {
    if (!c->video || !c->hardware) return;
    const int key = nm::isKeyPacket(avcodec_get_name(c->par->codec_id), p->data, p->size > 0 ? (size_t)p->size : 0);
    if (key == 1 || (p->flags & AV_PKT_FLAG_KEY)) freePackets(&c->replay);
    if (c->replay.size() >= kMaxReplay) {
        av_packet_free(&c->replay.front());
        c->replay.erase(c->replay.begin());
    }
    AVPacket* copy = av_packet_clone(p);
    if (copy) c->replay.push_back(copy);
}

bool makePacket(AMediaCodec* c, const AMediaCodec::Queued& q) {
    av_packet_unref(c->packet);
    const uint8_t* data = c->in[q.index].data.get() + q.offset;
    const size_t size = c->par->codec_id == AV_CODEC_ID_VORBIS ? nm::vorbisPacketSize(data, q.size) : q.size;
    if (av_new_packet(c->packet, (int)size) < 0) return false;
    if (size) memcpy(c->packet->data, data, size);
    c->packet->pts = q.ptsUs;
    c->packet->dts = AV_NOPTS_VALUE;
    if (q.flags & kFlagKeyFrame) c->packet->flags |= AV_PKT_FLAG_KEY;
    return true;
}

// Moves data between the client's buffers and the decoder as far as it can without waiting.
void pump(AMediaCodec* c) {
    for (int round = 0; round < 64 && c->state == State::kRunning && c->ctx; round++) {
        bool progress = false;
        // Decoded output first, so the decoder has room for input.
        while (!c->outputEos && hasFreeOutput(c) && c->state == State::kRunning) {
            const int r = avcodec_receive_frame(c->ctx, c->frame);
            if (r == 0) {
                progress = true;
                if (c->video) {
                    onVideoFrame(c, c->frame);
                } else {
                    onAudioFrame(c, c->frame);
                }
                av_frame_unref(c->frame);
                continue;
            }
            if (r == AVERROR_EOF) {
                settleTrial(c);
                if (emitEos(c)) progress = true;
            } else if (r != AVERROR(EAGAIN)) {
                onDecodeError(c, r);
                progress = true;
            }
            break;
        }
        if (c->state != State::kRunning || !c->ctx) break;
        // Packets to replay (a software reopen), then the client's.
        while (!c->replayQueue.empty()) {
            AVPacket* p = c->replayQueue.front();
            const int r = avcodec_send_packet(c->ctx, p);
            if (r == AVERROR(EAGAIN)) break;
            c->replayQueue.pop_front();
            av_packet_free(&p);
            progress = true;
            if (r < 0 && r != AVERROR_EOF) onDecodeError(c, r);
        }
        if (c->replayQueue.empty()) {
            while (!c->inQueued.empty()) {
                const AMediaCodec::Queued q = c->inQueued.front();
                if (!makePacket(c, q)) {
                    c->inQueued.pop_front();
                    c->inFree.push_back(q.index);
                    progress = true;
                    continue;
                }
                const int r = avcodec_send_packet(c->ctx, c->packet);
                if (r == AVERROR(EAGAIN)) break;
                c->inQueued.pop_front();
                c->inFree.push_back(q.index);
                progress = true;
                // One the hardware refused is kept too: it may be the key frame software starts from.
                if (r != AVERROR_EOF) keepForReplay(c, c->packet);
                if (r < 0 && r != AVERROR_EOF) {
                    onDecodeError(c, r);
                    break;   // a reopen may have queued packets to replay
                }
            }
            av_packet_unref(c->packet);
            if (c->inQueued.empty() && c->replayQueue.empty() && c->inputEos && !c->drainSent && c->ctx) {
                const int r = avcodec_send_packet(c->ctx, nullptr);
                if (r == 0 || r == AVERROR_EOF) {
                    c->drainSent = true;
                    progress = true;
                }
            }
        }
        if (!progress) break;
    }
}

// Empties every queue and returns every buffer to the codec (flush, stop).
void resetBuffers(AMediaCodec* c) {
    settleTrial(c);
    for (AMediaCodec::OutBuf& o : c->out) {
        av_frame_free(&o.frame);
        o.busy = false;
        o.client = false;
    }
    c->ready.clear();
    c->inQueued.clear();
    c->inFree.clear();
    for (size_t i = 0; i < c->in.size(); i++) {
        c->in[i].client = false;
        c->inFree.push_back(i);
    }
    freePackets(&c->replayQueue);
    freePackets(&c->replay);
    c->inputEos = false;
    c->drainSent = false;
    c->outputEos = false;
    c->nextAudioUs = AV_NOPTS_VALUE;
    c->lastQueuedUs = AV_NOPTS_VALUE;
    c->dropUntilUs = AV_NOPTS_VALUE;
    // Format events not taken are gone; the next output compares with what the client was told.
    c->emittedW = c->toldW;
    c->emittedH = c->toldH;
    c->emittedRate = c->toldRate;
    c->emittedCh = c->toldCh;
}

void releaseAll(AMediaCodec* c) {
    resetBuffers(c);
    avcodec_free_context(&c->ctx);
    if (c->sink) c->sink->discardPending();
    c->sink.reset();
    c->par.reset();
    // The buffers' memory stays until configure or delete: closing a video stops the codec while its
    // worker may still be reading a sample into the input buffer it took.
    c->hardware = false;
    c->hasWindow = false;
    c->emittedW = c->emittedH = c->emittedRate = c->emittedCh = 0;
    c->toldW = c->toldH = c->toldRate = c->toldCh = 0;
}

ssize_t waitFor(AMediaCodec* c, std::unique_lock<std::mutex>& l, int64_t timeoutUs,
                const std::function<ssize_t()>& attempt) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::microseconds(timeoutUs > 0 ? timeoutUs : 0);
    for (;;) {
        if (c->state != State::kRunning) return AMEDIA_ERROR_UNKNOWN;
        pump(c);
        const ssize_t r = attempt();
        if (r != AMEDIACODEC_INFO_TRY_AGAIN_LATER) return r;
        if (timeoutUs == 0) return AMEDIACODEC_INFO_TRY_AGAIN_LATER;
        if (timeoutUs < 0) {
            c->cv.wait(l);
        } else if (c->cv.wait_until(l, deadline) == std::cv_status::timeout) {
            if (c->state != State::kRunning) return AMEDIA_ERROR_UNKNOWN;
            pump(c);
            return attempt();
        }
    }
}

}  // namespace

extern "C" {

AMediaCodec* AMediaCodec_createDecoderByType(const char* mimeType) {
    return makeCodec(nm::codecForMime(mimeType), mimeType, false);
}

AMediaCodec* AMediaCodec_createCodecByName(const char* name) {
    const char* ff = nm::codecForAndroidName(name);
    if (!ff) return nullptr;
    const char* mime = nm::androidMimeForCodec(ff);
    return makeCodec(ff, mime, true);
}

media_status_t AMediaCodec_delete(AMediaCodec* c) {
    if (!c) return AMEDIA_OK;
    {
        std::lock_guard<std::mutex> l(c->mu);
        releaseAll(c);
        c->state = State::kUninitialized;
        c->cv.notify_all();
    }
    swr_free(&c->swr);
    av_channel_layout_uninit(&c->swrIn);
    av_frame_free(&c->frame);
    av_packet_free(&c->packet);
    delete c;
    return AMEDIA_OK;
}

media_status_t AMediaCodec_configure(AMediaCodec* c, const AMediaFormat* format, ANativeWindow* surface,
                                     AMediaCrypto* crypto, uint32_t flags) {
    if (!c || !format) return AMEDIA_ERROR_UNKNOWN;
    std::lock_guard<std::mutex> l(c->mu);
    if (c->state != State::kUninitialized) return AMEDIA_ERROR_UNKNOWN;
    if ((flags & kConfigureEncode) || crypto) {
        ALOGW("codec: only clear decoding is supported");
        return AMEDIA_ERROR_UNKNOWN;
    }
    const char* m = findString(format, AMEDIAFORMAT_KEY_MIME);
    const std::string mime = m ? m : c->mime;
    c->par = parametersFor(format, mime, c->ffName);
    if (!c->par) {
        ALOGW("codec: cannot decode %s", mime.c_str());
        return AMEDIA_ERROR_UNKNOWN;
    }
    c->video = c->par->codec_type == AVMEDIA_TYPE_VIDEO;
    c->hasWindow = c->video && surface != nullptr;
    if (c->hasWindow) {
        c->sink = nm::sinkForWindow(surface);
        if (!c->sink) ALOGW("video: the window is not one the media back end made; frames are dropped");
        int32_t degrees = 0;
        findInt32(format, kKeyRotation, &degrees);
        if (degrees % 90 != 0) degrees = 0;
        if (c->sink) c->sink->setRotation((degrees % 360 + 360) % 360);
    }
    if (!c->frame) c->frame = av_frame_alloc();
    if (!c->packet) c->packet = av_packet_alloc();
    c->trial = nm::HwTrial();
    if (c->sink) c->sink->takeCopyFailure();   // one left by the video before
    if (!c->frame || !c->packet || !openDecoder(c, true)) {
        releaseAll(c);
        return AMEDIA_ERROR_UNKNOWN;
    }

    size_t inCount, inCapacity;
    if (c->video) {
        inCount = kVideoInputBuffers;
        const size_t pixels = (size_t)std::max(c->par->width, 0) * (size_t)std::max(c->par->height, 0);
        inCapacity = std::min(std::max(pixels * 3 / 2 + 64 * 1024, kMinVideoInput), kMaxVideoInput);
    } else {
        inCount = kAudioInputBuffers;
        const bool lossless = c->par->codec_id == AV_CODEC_ID_FLAC || nm::pcmEncodingOf(avcodec_get_name(c->par->codec_id));
        inCapacity = lossless ? kLosslessAudioInput : kAudioInput;
    }
    c->in.clear();
    c->in.resize(inCount);
    for (AMediaCodec::InBuf& b : c->in) {
        b.data.reset(new uint8_t[inCapacity]);
        b.capacity = inCapacity;
    }
    c->out.clear();
    c->out.resize(!c->video ? kAudioOutputBuffers : c->hasWindow ? kSurfaceOutputBuffers : kVideoOutputBuffers);
    resetBuffers(c);
    c->state = State::kConfigured;
    return AMEDIA_OK;
}

media_status_t AMediaCodec_start(AMediaCodec* c) {
    if (!c) return AMEDIA_ERROR_UNKNOWN;
    std::lock_guard<std::mutex> l(c->mu);
    if (c->state != State::kConfigured) return AMEDIA_ERROR_UNKNOWN;
    c->state = State::kRunning;
    return AMEDIA_OK;
}

media_status_t AMediaCodec_stop(AMediaCodec* c) {
    if (!c) return AMEDIA_ERROR_UNKNOWN;
    std::lock_guard<std::mutex> l(c->mu);
    releaseAll(c);
    c->state = State::kUninitialized;
    c->cv.notify_all();
    return AMEDIA_OK;
}

media_status_t AMediaCodec_flush(AMediaCodec* c) {
    if (!c) return AMEDIA_ERROR_UNKNOWN;
    std::lock_guard<std::mutex> l(c->mu);
    if (c->state != State::kRunning && c->state != State::kConfigured) return AMEDIA_ERROR_UNKNOWN;
    resetBuffers(c);
    if (c->ctx) avcodec_flush_buffers(c->ctx);
    if (c->sink) c->sink->discardPending();
    c->cv.notify_all();
    return AMEDIA_OK;
}

uint8_t* AMediaCodec_getInputBuffer(AMediaCodec* c, size_t idx, size_t* outSize) {
    if (outSize) *outSize = 0;
    if (!c) return nullptr;
    std::lock_guard<std::mutex> l(c->mu);
    if (idx >= c->in.size() || !c->in[idx].client) return nullptr;
    if (outSize) *outSize = c->in[idx].capacity;
    return c->in[idx].data.get();
}

uint8_t* AMediaCodec_getOutputBuffer(AMediaCodec* c, size_t idx, size_t* outSize) {
    if (outSize) *outSize = 0;
    if (!c) return nullptr;
    std::lock_guard<std::mutex> l(c->mu);
    if (idx >= c->out.size() || !c->out[idx].client) return nullptr;
    if (c->hasWindow) return nullptr;   // as Android's: a codec with a surface has no output bytes
    if (outSize) *outSize = c->out[idx].data.size();
    return c->out[idx].data.data();
}

ssize_t AMediaCodec_dequeueInputBuffer(AMediaCodec* c, int64_t timeoutUs) {
    if (!c) return AMEDIA_ERROR_UNKNOWN;
    std::unique_lock<std::mutex> l(c->mu);
    return waitFor(c, l, timeoutUs, [c]() -> ssize_t {
        if (c->inputEos || c->inFree.empty()) return AMEDIACODEC_INFO_TRY_AGAIN_LATER;
        const size_t i = c->inFree.front();
        c->inFree.pop_front();
        c->in[i].client = true;
        return (ssize_t)i;
    });
}

media_status_t AMediaCodec_queueInputBuffer(AMediaCodec* c, size_t idx, off_t offset, size_t size, uint64_t time,
                                            uint32_t flags) {
    if (!c) return AMEDIA_ERROR_UNKNOWN;
    std::lock_guard<std::mutex> l(c->mu);
    if (c->state != State::kRunning || idx >= c->in.size() || !c->in[idx].client || offset < 0 ||
        size > c->in[idx].capacity || (size_t)offset > c->in[idx].capacity - size) {
        return AMEDIA_ERROR_UNKNOWN;
    }
    c->in[idx].client = false;
    const bool eos = (flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0;
    if ((flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG) && !c->video && size > 0) {
        // Audio codec config in band (Nano gives csd keys instead): it becomes the decoder's extradata.
        uint8_t* x = static_cast<uint8_t*>(av_mallocz(size + AV_INPUT_BUFFER_PADDING_SIZE));
        if (x) {
            memcpy(x, c->in[idx].data.get() + offset, size);
            av_freep(&c->par->extradata);
            c->par->extradata = x;
            c->par->extradata_size = (int)size;
            avcodec_free_context(&c->ctx);
            if (!openDecoder(c, false)) c->state = State::kError;
        }
        c->inFree.push_back(idx);
    } else if (size > 0) {
        c->inQueued.push_back({idx, (size_t)offset, size, (int64_t)time, flags & ~(uint32_t)AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM});
    } else {
        c->inFree.push_back(idx);
    }
    if (eos) c->inputEos = true;
    pump(c);
    c->cv.notify_all();
    return AMEDIA_OK;
}

ssize_t AMediaCodec_dequeueOutputBuffer(AMediaCodec* c, AMediaCodecBufferInfo* info, int64_t timeoutUs) {
    if (!c) return AMEDIA_ERROR_UNKNOWN;
    std::unique_lock<std::mutex> l(c->mu);
    return waitFor(c, l, timeoutUs, [c, info]() -> ssize_t {
        if (c->ready.empty()) return AMEDIACODEC_INFO_TRY_AGAIN_LATER;
        const AMediaCodec::Event e = c->ready.front();
        c->ready.pop_front();
        if (e.format) {
            c->toldW = e.width;
            c->toldH = e.height;
            c->toldRate = e.rate;
            c->toldCh = e.channels;
            return AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED;
        }
        AMediaCodec::OutBuf& o = c->out[e.index];
        o.client = true;
        if (info) *info = o.info;
        return (ssize_t)e.index;
    });
}

AMediaFormat* AMediaCodec_getOutputFormat(AMediaCodec* c) {
    if (!c) return nullptr;
    std::lock_guard<std::mutex> l(c->mu);
    if (!c->par) return nullptr;
    AMediaFormat* f = new AMediaFormat();
    if (c->video) {
        const int w = c->toldW > 0 ? c->toldW : c->par->width;
        const int h = c->toldH > 0 ? c->toldH : c->par->height;
        setString(f, AMEDIAFORMAT_KEY_MIME, "video/raw");
        setInt32(f, AMEDIAFORMAT_KEY_WIDTH, w);
        setInt32(f, AMEDIAFORMAT_KEY_HEIGHT, h);
        setInt32(f, kKeyStride, w);
        setInt32(f, kKeySliceHeight, h);
        setInt32(f, kKeyColorFormat, c->hasWindow ? kColorSurface : kColorYuv420Planar);
    } else {
        const int rate = c->toldRate > 0 ? c->toldRate : c->par->sample_rate;
        const int ch = c->toldCh > 0 ? c->toldCh : std::min(std::max(c->par->ch_layout.nb_channels, 1), 2);
        setString(f, AMEDIAFORMAT_KEY_MIME, "audio/raw");
        setInt32(f, AMEDIAFORMAT_KEY_SAMPLE_RATE, rate);
        setInt32(f, AMEDIAFORMAT_KEY_CHANNEL_COUNT, ch);
        setInt32(f, AMEDIAFORMAT_KEY_PCM_ENCODING, nm::kPcm16);
    }
    return f;
}

media_status_t AMediaCodec_releaseOutputBuffer(AMediaCodec* c, size_t idx, bool render) {
    if (!c) return AMEDIA_ERROR_UNKNOWN;
    AVFrame* toSink = nullptr;
    std::shared_ptr<nm::VideoSink> sink;
    {
        std::lock_guard<std::mutex> l(c->mu);
        if (idx >= c->out.size() || !c->out[idx].client) return AMEDIA_ERROR_UNKNOWN;
        AMediaCodec::OutBuf& o = c->out[idx];
        if (o.frame && render && c->sink) {
            toSink = o.frame;
            sink = c->sink;
        } else {
            av_frame_free(&o.frame);
        }
        o.frame = nullptr;
        o.busy = false;
        o.client = false;
        c->cv.notify_all();
    }
    // Outside the lock: a sink may copy the frame out (MediaSink.h), and stop() must not wait on it.
    if (toSink) sink->queueFrame(toSink);
    return AMEDIA_OK;
}

}  // extern "C"

#endif  // NANO_MEDIA_FFMPEG
