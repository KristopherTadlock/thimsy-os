// NanoTsDescramble - shared MPEG-TS "descramble" data source.
//
// HDHomeRun / ATSC .ts captures and set-top box recordings carry a CA_descriptor (tag
// 0x09) in the PMT even though the payload is clear, and HDHomeRun multiplexes a
// proprietary table (table_id 0xc0) onto the PMT pid. Android's ATSParser then marks
// every track scrambled and bails with "PMT data error!", so the file will not decode.
//
// tsMakeDataSource() builds an AMediaDataSource that gives the file with a PMT without CA
// descriptors and with nothing else on the PMT pid. The extractor then sees a clean,
// clear program. Used by the video path (NanoVideo, vidBuildTracks) and the audio path
// (NanoAudio) so a scrambled-flagged .ts plays both picture and sound. How the tables are
// found and rewritten is in NanoTsRead.h, which the host tests build.
#ifndef GAMMAOS_NANO_TS_DESCRAMBLE_H
#define GAMMAOS_NANO_TS_DESCRAMBLE_H

#include <sys/types.h>
#include <media/NdkMediaDataSource.h>

#include "NanoTsRead.h"

namespace android {

// Sniff a bounded prefix of `fd`: returns true if it is an MPEG-TS whose PMT carries a
// CA descriptor (so Android would flag it scrambled) and fills `out`. Returns false for
// non-TS / clean-PMT files and for a recording that really is scrambled (which should use
// the plain fd data source: the extractor then says that it is scrambled).
//
// longLook: read further when the prefix does not settle it (nanots::findMarked). For a
// worker thread; the render thread leaves it out.
bool tsNeedsDescramble(int fd, nanots::MarkedProgram& out, bool longLook = false);

// Build a descrambling AMediaDataSource for an already-detected TS fd (dup's fd). The
// returned source + its userdata must be freed with tsFreeDataSource() AFTER the
// AMediaExtractor that used them is deleted. Returns nullptr on failure (outUserdata
// untouched).
//
// stripAudio: also nullify every audio elementary-stream PID listed in the PMT (turn
// those packets into null packets). The video path uses this so the system MPEG2TS
// extractor's ATSParser never parses the audio - on some HDHomeRun captures its AC-3 /
// E-AC-3 access-unit parser crashes (memcpy overflow in dequeueAccessUnitEAC3) on a
// seek, taking the process down. For whoever needs only the picture, or takes the sound
// from NanoTsDemux: a list of the file's sound tracks made with it is empty.
AMediaDataSource* tsMakeDataSource(int fd, off64_t size, const nanots::MarkedProgram& program,
                                   void** outUserdata, bool stripAudio = false);

// Delete the data source + free its userdata (closes the dup'd fd). nullptr-safe.
void tsFreeDataSource(AMediaDataSource* ds, void* userdata);

} // namespace android

#endif // GAMMAOS_NANO_TS_DESCRAMBLE_H
