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

// NanoIcyDemux - in-process streaming demuxer for Internet Radio codecs the platform
// AMediaExtractor cannot open over a streaming (size==-1) custom data source.
//
// The platform extractor enumerates ZERO tracks for raw Ogg (Vorbis/FLAC/Opus), native
// FLAC and ADTS HE-AAC icecast streams fed through a custom AMediaDataSource (verified on
// the Brick: setDataSourceCustom succeeds but getTrackCount()==0; local files are fine, so
// it is specific to the streaming source). MP3 and HLS work through the extractor and are
// NOT handled here, nor is native FLAC (radio sends FLAC in Ogg).
//
// This demuxer bypasses the extractor: it fetches the stream with NanoHls (the same Http seam ->
// temp-file fetcher the IPTV/radio player uses, in directHint continuous mode), parses the
// container framing itself (Ogg pages + packet reassembly, or ADTS frames), builds the codec
// specific data (CSD) the way the AOSP extractors do, configures an AMediaCodec decoder, and
// pushes the decoded PCM into a NanoAudioPlayer in "fed" mode (openFed/feedPcm). The real
// sample rate / channel count come from the codec's OUTPUT_FORMAT_CHANGED, exactly like the
// deferred-AAC path in NanoAudio. One worker thread owns the whole pipeline.

#ifndef GAMMAOS_NANO_ICY_DEMUX_H
#define GAMMAOS_NANO_ICY_DEMUX_H

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "NanoMediaFetch.h"   // OggPages, Framed

namespace android {

class NanoHls;
class NanoAudioPlayer;

class NanoIcyDemux {
public:
    enum Codec { kUnknown = 0, kOgg, kAac, kHls };   // detected container

    // Sniff the first bytes of `url` (a short standalone fetch) to decide whether this stream
    // is one NanoIcyDemux handles (Ogg/ADTS-AAC). Returns kHls for an HLS list
    // (NanoHls::takeAsList) and kUnknown for MP3 / anything else (both stay on the AMediaExtractor
    // path). Cheap: grabs ~a few KB. A station pointer (.pls, .m3u, .asx, or a text that is one)
    // is followed: *playUrl is the first of its addresses that answers,
    // else `url`. `cancel` stops it.
    static Codec probe(const std::string& url, const std::function<bool()>& cancel, std::string* playUrl);

    NanoIcyDemux(const std::string& url, NanoAudioPlayer* sink, Codec codec);
    ~NanoIcyDemux();

    bool start();              // launch the worker; false only on immediate setup failure
    void requestStop();        // ask the worker to stop (unblocks the fetch + decode), then join in dtor

private:
    void workerFunc();
    // Sequential reader over the NanoHls byte stream. Returns false on stop/EOS.
    bool readBytes(uint8_t* dst, size_t n);
    // The next whole Ogg page or ADTS frame (`find`: mediafetch::nextOggPage, nextAdtsFrame) into `out`.
    // False on stop/EOS, and after 1 MB with none.
    bool nextFramed(mediafetch::Framed (*find)(const uint8_t*, size_t), std::vector<uint8_t>& out);
    // Ogg: yield the next reassembled packet (spans pages via the lacing table). False on stop/EOS,
    // and before the next song's first packet (mOggNewSong).
    bool oggNextPacket(std::vector<uint8_t>& out);
    // The decode pipelines (each owns the AMediaCodec loop; push PCM via feedPcm).
    void runOgg();
    void runOggSong();
    void runAac();
    // Configure + start AMediaCodec for `mime` with up to three CSD buffers; returns the codec.
    void* openCodec(const char* mime, int sampleRate, int channels,
                    const uint8_t* csd0, size_t csd0n,
                    const uint8_t* csd1, size_t csd1n,
                    const uint8_t* csd2, size_t csd2n);
    // Feed one access unit (eos: the end instead) through the codec and drain any ready PCM to the sink.
    // Returns false when asked to stop, and when the codec answers with nothing but errors.
    bool codecFeed(void* codec, const uint8_t* au, size_t n, bool eos);
    // Manages the deferred openFed on the first OUTPUT_FORMAT_CHANGED.
    void drainCodec(void* codec, bool toEos);
    // Plays what the codec still holds (playOut), then frees it.
    void closeCodec(void* codec, bool playOut);
    void pcmToSink(const uint8_t* data, size_t bytes, int pcmEncoding);

    std::string mUrl;
    NanoAudioPlayer* mSink = nullptr;
    Codec mCodec = kUnknown;
    NanoHls* mHls = nullptr;
    std::thread mThread;
    std::atomic<bool> mStop{false};

    int64_t mReadOff = 0;          // sequential read cursor into the NanoHls stream
    std::vector<uint8_t> mHeld;    // bytes read and not yet part of a page or frame (worker-thread only)

    // Ogg packet-reassembly scratch (worker-thread only)
    std::deque<std::vector<uint8_t>> mOggPkts;   // completed packets queued from a page
    std::vector<uint8_t> mOggAccum;              // packet carried across page boundaries
    mediafetch::OggPages mOggPages;              // which pages are the music's
    bool mOggNewSong = false;                    // the page just read begins the next song

    // Codec output format (learned from OUTPUT_FORMAT_CHANGED), and whether the sink ring is up.
    int mOutRate = 0;
    int mOutChans = 0;
    int mPcmEnc = 2;               // AudioFormat.ENCODING_PCM_16BIT=2, PCM_FLOAT=4
    bool mFedOpen = false;
    int64_t mFramesFed = 0;        // coarse pts source (live stream; absolute pts unimportant)
    std::vector<int16_t> mConv;    // float->int16 scratch
    const char* mCodecLabel = "";  // badge text for the Now-Playing screen (FLAC/OGG/OPUS/AAC)
};

} // namespace android

#endif // GAMMAOS_NANO_ICY_DEMUX_H
