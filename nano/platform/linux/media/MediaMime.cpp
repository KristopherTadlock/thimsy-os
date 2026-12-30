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

// See MediaMime.h. Written, not compiled yet (decision OA-36).

#include "MediaMime.h"

#include <string.h>

#include <string>

namespace nanolinux {
namespace media {

namespace {

struct MimeRow {
    const char* codec;   // FFmpeg's codec name
    const char* mime;    // Android's MIME type
};

// The first row of a MIME type is the codec it decodes with (codecForMime).
const MimeRow kMimes[] = {
    {"h264", "video/avc"},
    {"hevc", "video/hevc"},
    {"vp8", "video/x-vnd.on2.vp8"},
    {"vp9", "video/x-vnd.on2.vp9"},
    {"av1", "video/av01"},
    {"mpeg4", "video/mp4v-es"},
    {"mpeg2video", "video/mpeg2"},
    {"mpeg1video", "video/mpeg2"},
    {"h263", "video/3gpp"},
    {"aac", "audio/mp4a-latm"},
    {"mp3", "audio/mpeg"},
    {"mp2", "audio/mpeg-L2"},
    {"mp1", "audio/mpeg-L1"},
    {"flac", "audio/flac"},
    {"vorbis", "audio/vorbis"},
    {"opus", "audio/opus"},
    {"ac3", "audio/ac3"},
    {"eac3", "audio/eac3"},
    {"pcm_s16le", "audio/raw"},
    {"pcm_u8", "audio/raw"},
    {"pcm_f32le", "audio/raw"},
    {"pcm_s24le", "audio/raw"},
    {"pcm_s32le", "audio/raw"},
    {"pcm_alaw", "audio/g711-alaw"},
    {"pcm_mulaw", "audio/g711-mlaw"},
    {"amr_nb", "audio/3gpp"},
    {"amr_wb", "audio/amr-wb"},
    {"mov_text", "text/3gpp-tt"},
    {"subrip", "application/x-subrip"},
    {"srt", "application/x-subrip"},
    {"webvtt", "text/vtt"},
    {"ass", "text/x-ssa"},
    {"ssa", "text/x-ssa"},
};

struct NameRow {
    const char* android;
    const char* codec;
};

// Codec2's and OMX's software decoders (Android 14's media_codecs_sw.xml and the older
// media_codecs_google_*.xml).
const NameRow kAndroidNames[] = {
    {"c2.android.avc.decoder", "h264"},
    {"c2.android.hevc.decoder", "hevc"},
    {"c2.android.vp8.decoder", "vp8"},
    {"c2.android.vp9.decoder", "vp9"},
    {"c2.android.av1.decoder", "av1"},
    {"c2.android.mpeg4.decoder", "mpeg4"},
    {"c2.android.mpeg2.decoder", "mpeg2video"},
    {"c2.android.h263.decoder", "h263"},
    {"c2.android.aac.decoder", "aac"},
    {"c2.android.mp3.decoder", "mp3"},
    {"c2.android.flac.decoder", "flac"},
    {"c2.android.vorbis.decoder", "vorbis"},
    {"c2.android.opus.decoder", "opus"},
    {"c2.android.raw.decoder", "pcm_s16le"},
    {"c2.android.g711.alaw.decoder", "pcm_alaw"},
    {"c2.android.g711.mlaw.decoder", "pcm_mulaw"},
    {"c2.android.amrnb.decoder", "amr_nb"},
    {"c2.android.amrwb.decoder", "amr_wb"},
    {"OMX.google.h264.decoder", "h264"},
    {"OMX.google.hevc.decoder", "hevc"},
    {"OMX.google.vp8.decoder", "vp8"},
    {"OMX.google.vp9.decoder", "vp9"},
    {"OMX.google.mpeg4.decoder", "mpeg4"},
    {"OMX.google.mpeg2.decoder", "mpeg2video"},
    {"OMX.google.h263.decoder", "h263"},
    {"OMX.google.aac.decoder", "aac"},
    {"OMX.google.mp3.decoder", "mp3"},
    {"OMX.google.flac.decoder", "flac"},
    {"OMX.google.vorbis.decoder", "vorbis"},
    {"OMX.google.opus.decoder", "opus"},
    {"OMX.google.raw.decoder", "pcm_s16le"},
};

// Every FFmpeg decoder name the back end accepts by name (createCodecByName("h264")).
const char* const kFfmpegNames[] = {
    "h264", "hevc", "vp8", "vp9", "av1", "mpeg4", "mpeg2video", "mpeg1video", "h263", "msmpeg4v1",
    "msmpeg4v2", "msmpeg4v3", "mjpeg", "aac", "mp3", "mp2", "mp1", "flac", "vorbis", "opus", "ac3",
    "eac3", "pcm_s16le", "pcm_s16be", "pcm_u8", "pcm_f32le", "pcm_s24le", "pcm_s32le", "pcm_alaw",
    "pcm_mulaw", "amr_nb", "amr_wb",
};

struct PcmRow {
    int encoding;
    const char* codec;
};

const PcmRow kPcm[] = {
    {kPcm16, "pcm_s16le"},
    {kPcm8, "pcm_u8"},
    {kPcmFloat, "pcm_f32le"},
    {kPcm24Packed, "pcm_s24le"},
    {kPcm32, "pcm_s32le"},
};

struct ContainerRow {
    const char* format;   // the first name of AVInputFormat::name's list
    const char* mime;
};

const ContainerRow kContainers[] = {
    {"mov", "video/mp4"},
    {"matroska", "video/x-matroska"},
    {"avi", "video/avi"},
    {"mpegts", "video/mp2ts"},
    {"mpeg", "video/mp2p"},
    {"ogg", "audio/ogg"},
    {"flac", "audio/flac"},
    {"mp3", "audio/mpeg"},
    {"aac", "audio/aac-adts"},
    {"wav", "audio/x-wav"},
};

bool same(const char* a, const char* b) {
    return a && b && strcmp(a, b) == 0;
}

}  // namespace

const char* androidMimeForCodec(const char* ffName) {
    if (!ffName) return nullptr;
    for (const MimeRow& r : kMimes)
        if (same(r.codec, ffName)) return r.mime;
    return nullptr;
}

std::string mimeForCodec(const char* ffName, const char* kind) {
    const char* m = androidMimeForCodec(ffName);
    if (m) return m;
    if (!ffName || !*ffName || !kind) return "";
    if (!same(kind, "audio") && !same(kind, "video")) return "";
    return std::string(kind) + kFfmpegMimeInfix + ffName;
}

const char* codecForMime(const char* mime) {
    if (!mime) return nullptr;
    for (const MimeRow& r : kMimes)
        if (same(r.mime, mime)) return r.codec;
    const char* infix = strstr(mime, kFfmpegMimeInfix);
    if (infix && (strncmp(mime, "audio/", 6) == 0 || strncmp(mime, "video/", 6) == 0)) {
        const char* name = infix + strlen(kFfmpegMimeInfix);
        for (const char* n : kFfmpegNames)
            if (same(n, name)) return n;
    }
    return nullptr;
}

const char* codecForAndroidName(const char* name) {
    if (!name) return nullptr;
    for (const NameRow& r : kAndroidNames)
        if (same(r.android, name)) return r.codec;
    for (const char* n : kFfmpegNames)
        if (same(n, name)) return n;
    return nullptr;
}

const char* pcmCodecName(int encoding) {
    for (const PcmRow& r : kPcm)
        if (r.encoding == encoding) return r.codec;
    return nullptr;
}

int pcmEncodingOf(const char* ffName) {
    for (const PcmRow& r : kPcm)
        if (same(r.codec, ffName)) return r.encoding;
    return 0;
}

const char* containerMime(const char* inputFormatName) {
    if (!inputFormatName) return "";
    const char* comma = strchr(inputFormatName, ',');
    const size_t n = comma ? (size_t)(comma - inputFormatName) : strlen(inputFormatName);
    for (const ContainerRow& r : kContainers)
        if (strlen(r.format) == n && strncmp(r.format, inputFormatName, n) == 0) return r.mime;
    return "";
}

bool listsSubtitles(const char* inputFormatName) {
    return !same(containerMime(inputFormatName), "video/x-matroska");
}

int rotationOfMatrix(const int32_t matrix[9]) {
    // A stored (x, y) is shown at (a x + c y, b x + d y), y down.
    const int64_t a = matrix[0], b = matrix[1], c = matrix[3], d = matrix[4];
    if (a * d - b * c <= 0) return 0;   // mirrored, or no picture at all
    if ((b < 0 ? -b : b) > (a < 0 ? -a : a)) return b > 0 ? 90 : 270;
    return a < 0 ? 180 : 0;
}

bool isVideoMime(const char* mime) {
    return mime && strncmp(mime, "video/", 6) == 0;
}

bool isAudioMime(const char* mime) {
    return mime && strncmp(mime, "audio/", 6) == 0;
}

}  // namespace media
}  // namespace nanolinux
