// NanoCea608 - CEA-608 / EIA-608 line-21 closed-caption decoder.
//
// Ported from VLC's modules/codec/cc.c (eia608 state machine) + cc.h (the ATSC "GA94"
// cc_data extraction). ATSC / HDHomeRun MPEG-2 captures carry line-21 captions inside the
// video picture user_data (00 00 01 B2 'GA94' 0x03 cc_data); NanoTsDemux pulls that payload
// out per picture and feeds it here with the picture PTS. We decode the selected caption
// channel (CC1..CC4) into timed text cues that the video player renders like a text subtitle.
//
// Self-contained + cheap: a few fixed-size screen buffers, nothing resident (NanoTsDemux owns one
// instance only while a .ts plays and resets it on seek/close). The code is Rust:
// rust/crates/nano-core/src/cea608.rs.
#ifndef GAMMAOS_NANO_CEA608_H
#define GAMMAOS_NANO_CEA608_H

#include <cstdint>
#include <string>
#include <vector>

#include "NanoFfiCall.h"

namespace android {

class NanoCea608 {
public:
    struct Cue { double startSec = 0, endSec = 0; std::string text; };

    NanoCea608() { reset(); }

    // Select the line-21 caption channel to decode: 0 = CC1, 1 = CC2, 2 = CC3, 3 = CC4.
    // (field = ch>>1, channel = 1 + (ch&1), matching cc.c.) Re-initialises the decoder.
    void setChannel(int ch);
    int  channel() const { return mChannel; }

    void reset();          // clear all screen state (on seek / track switch / open)

    // Feed one picture's GA94 cc_data payload (the bytes AFTER the 'GA94' 0x03 marker, i.e.
    // starting at the cc_count byte) at the picture PTS (seconds). Extracts the cc triplets,
    // routes the selected field/channel through the eia608 state machine, and appends a Cue
    // whenever the displayed caption changes. Returns true if the cue list changed.
    bool feedGa94(const uint8_t* p, size_t len, double ptsSec);

    bool sawData() const { return mSawData; }     // any cc_data seen at all (presence probe)
    bool hasCaptions() const { return mHasCaptions; } // a non-empty caption was produced

    void copyCues(std::vector<Cue>& out) const;
    size_t cueCount() const { return mCueCount; }

private:
    nanoffi::Object mRust;
    int mChannel = 0;        // as setChannel() takes it
    bool mSawData = false;
    bool mHasCaptions = false;
    size_t mCueCount = 0;
};

} // namespace android

#endif // GAMMAOS_NANO_CEA608_H
