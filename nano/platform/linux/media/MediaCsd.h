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

// Codec-specific data between Android's form and FFmpeg's (OA-24; compat/src/ndk_media_ffmpeg.cpp).
//
// Android's extractors and Nano's own demuxers (NanoTsDemux, NanoAviDemux, NanoIcyDemux, NanoAacDec)
// describe a stream with csd-0, csd-1 and csd-2 buffers: H.264's SPS and PPS with start codes,
// HEVC's VPS, SPS and PPS in csd-0, AAC's AudioSpecificConfig, Vorbis's identification and setup
// headers, OpusHead with the pre-skip and seek pre-roll in nanoseconds, FLAC's "fLaC" and
// STREAMINFO, MPEG-4's VOL header. FFmpeg's decoders take one extradata buffer. The extractor makes
// csd from FFmpeg's extradata (after the mp4toannexb filters, so H.264 and HEVC samples and csd are
// Annex B as on Android), and the codec makes extradata from csd.
//
// Also the key-frame test the codec's software fallback uses (it replays from the last key frame).
//
// No FFmpeg header here: the host tests build this file alone (tests/mediacsd_test.cpp).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <vector>

namespace nanolinux {
namespace media {

using Bytes = std::vector<uint8_t>;

struct NalSpan {
    size_t offset;   // the NAL unit's first byte (after its start code)
    size_t size;
};

// The NAL units of an Annex B buffer (start codes 00 00 01 and 00 00 00 01).
std::vector<NalSpan> annexbNals(const uint8_t* data, size_t size);

// H.264's csd from Annex B extradata: every SPS (type 7) into sps and every PPS (type 8) into pps,
// each behind a 4-byte start code. False when either is missing.
bool h264Csd(const uint8_t* data, size_t size, Bytes* sps, Bytes* pps);

// HEVC's csd-0: every VPS, SPS and PPS (types 32, 33, 34), each behind a 4-byte start code. Empty
// when there is no SPS.
Bytes hevcCsd(const uint8_t* data, size_t size);

// Xiph lacing (Vorbis headers in Ogg and Matroska extradata): the three headers of FFmpeg's two
// forms, "2, laced sizes, data" and three 16-bit big-endian sizes each before its header. False
// for anything else.
bool splitXiph(const uint8_t* data, size_t size, std::vector<Bytes>* headers);

// The first form above for these headers.
Bytes joinXiph(const std::vector<Bytes>& headers);

// A Vorbis comment header with no vendor string and no comments (Android's csd has none, and
// FFmpeg's Vorbis decoder wants three headers).
Bytes vorbisEmptyComment();

// The bytes of a Vorbis packet that are FFmpeg's. Android's decoder wants the number of samples left on
// the packet's page in 4 bytes behind it; NanoIcyDemux gives it -1 (not known) there.
size_t vorbisPacketSize(const uint8_t* data, size_t size);

// FLAC's csd-0: "fLaC", a last-block STREAMINFO header and the 34-byte STREAMINFO. Empty when
// streaminfo is not 34 bytes.
Bytes flacCsd(const uint8_t* streaminfo, size_t size);

// MPEG-4 audio's sampling frequency index for a rate; 15 (explicit) when it has none.
int aacRateIndex(int sampleRate);

// A 2-byte AudioSpecificConfig: object type (1 to 30), rate index, channel configuration. Empty
// for a rate without an index or an object type out of range.
Bytes aacConfig(int objectType, int sampleRate, int channels);

// The AudioSpecificConfig for an ADTS stream (.aac, AAC in MPEG-TS), which carries none: its
// samples go to the decoder without their ADTS headers, so the decoder needs this one.
// adtsObjectType is ADTS's object type (1 to 4; anything else means AAC LC). For HE-AAC (sbr) and
// HE-AACv2 (ps) it is AAC LC at half outputRate (the core rate), mono for HE-AACv2, so SBR and PS
// stay implicit: a 2-byte config cannot name object type 5 or 29 (they need the extension rate and
// the core object type). 8 channels are configuration 7; channel counts with no configuration are 0
// (the stream's own program config). Empty when the rate has no index.
Bytes adtsConfig(int adtsObjectType, bool sbr, bool ps, int outputRate, int channels);

// The length of the ADTS header data starts with (7, or 9 with a CRC); 0 when it starts with none.
size_t adtsHeaderSize(const uint8_t* data, size_t size);

// A value as 8 little-endian bytes (Opus's csd-1 and csd-2), and back (0 when size is not 8).
Bytes le64(int64_t value);
int64_t readLe64(const uint8_t* data, size_t size);

// Whether a coded packet of the FFmpeg codec starts a picture the decoder can begin at: 1 yes,
// 0 no, -1 unknown (an audio codec, or a codec this does not parse). H.264 and HEVC in Annex B
// (an IDR, or an IRAP picture), MPEG-1 and MPEG-2 (a sequence header or an I picture), MPEG-4
// Part 2 (an I-VOP), VP8 and VP9 (a key frame).
int isKeyPacket(const char* ffName, const uint8_t* data, size_t size);

}  // namespace media
}  // namespace nanolinux
