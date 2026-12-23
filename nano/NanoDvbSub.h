#pragma once

// NanoDvbSub - self-contained DVB subtitle decoder (ETSI EN 300 743) for the
// GammaOS Nano video player.
//
// Reads an MPEG-TS file in pieces with a minimal TS demuxer (PAT -> PMT -> the DVB
// subtitle elementary stream), reassembles the PES packets on the subtitle PID,
// decodes the DVB subtitle segments inside them and produces a timeline of
// palette pictures (regions), each with an on-screen position and a time range.
//
// Pure C++17 + the standard library only. No Android, no GL, no third-party
// headers. Compiles both in the Android tree and standalone with g++.
//
// The bitstream parsing (segment layout, the 2/4/8-bit run-length pixel decode
// and the field interlacing) is a faithful translation of VLC's
// modules/codec/dvbsub.c. The default CLUTs, the page's time-out and the canvas
// that holds between sets follow the standard instead; the CLUT YCbCr->RGB
// conversion uses BT.601 video levels.
//
// Translated in part from VLC's modules/codec/dvbsub.c:
//   Copyright (C) 2003 ANEVIA
//   Copyright (C) 2003-2009 VLC authors and VideoLAN
//   Authors: Gildas Bazin, Damien Lucas, Laurent Aimar, Jean-Paul Saman, Derk-Jan Hartman, Simon Hailes
// That file, and so this one, is under the GNU Lesser General Public License, version 2.1 or (at your
// option) any later version. It comes without any warranty; see the license for details.

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

class NanoDvbSub {
public:
    // One decoded subtitle region: a picture of size w*h placed at absolute
    // screen position (x, y) on a canvas of canvasW x canvasH,
    // visible for [startSec, endSec). It is kept as runs of one palette colour: a
    // film has a thousand or more of these, each some hundred KB as RGBA.
    struct Region {
        double startSec = 0, endSec = 0;
        int x = 0, y = 0, w = 0, h = 0;
        int canvasW = 720, canvasH = 576;
        std::vector<std::array<uint8_t, 4>> palette;   // RGBA, straight alpha; 4, 16 or 256 colours
        std::vector<uint8_t> runs;                     // up to 16 colours: (length - 1) << 4 | colour;
                                                       // else two bytes: length - 1, colour

        // The picture as RGBA8, straight alpha, row by row from the top: w * h * 4 bytes.
        void paint(std::vector<uint8_t>& rgba) const;
    };

    NanoDvbSub() = default;
    ~NanoDvbSub();

    NanoDvbSub(const NanoDvbSub&) = delete;
    NanoDvbSub& operator=(const NanoDvbSub&) = delete;

    // Cheap detection: does this file carry a DVB subtitle elementary stream?
    // Parses only PAT/PMT from a bounded prefix (no subtitle decode, no whole-file
    // load), filling outPid with the subtitle PID. Use for track listing so the
    // full timeline is only decoded when the user actually selects the track.
    static bool probe(const std::string& path, int& outPid);

    // What the player's position 0 is. A broadcast's clock (PTS) starts anywhere (19300 s, say), and
    // each player takes its own zero off; the regions' times are on the same scale.
    enum class Zero {
        FirstVideo,       // the first picture's time: NanoTsDemux
        EarliestStream,   // the earliest first time of picture and sound: the system's extractor
    };

    // Decode the whole file. If pid >= 0 it is used as the subtitle PID directly;
    // otherwise the PAT/PMT name the DVB subtitle stream. Returns false if no DVB
    // subtitle track could be decoded.
    // If abort is non-null it is polled during the (potentially long) streaming
    // read of a large .ts; once set, the decode bails out early and returns false.
    bool open(const std::string& path, int pid = -1, const std::atomic<bool>* abort = nullptr,
              Zero zero = Zero::FirstVideo);

    // Release every buffer. After this the object holds no allocated memory.
    void close();

    bool isOpen() const { return mOpen; }

    // The decoded regions, sorted by startSec.
    const std::vector<Region>& regions() const { return mRegions; }

private:
    bool mOpen = false;
    std::vector<Region> mRegions;
};
