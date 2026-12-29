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

// nano/NanoVideoGuard.h: how often a video's decoder is built again, when it counts as stalled, whether a
// picture waits for the sound, when a film is over, when its sound is fetched again, how a turned picture is
// shown, what of a picture its memory holds, and which colours its samples are.
#include <gtest/gtest.h>

#include <algorithm>

#include "NanoVideoGuard.h"

using nanovideo::codecShortName;
using nanovideo::codecsStale;
using nanovideo::decoderTurn;
using nanovideo::FilmEnd;
using nanovideo::fullRange;
using nanovideo::innerCodecName;
using nanovideo::kBrokenSoundTries;
using nanovideo::kSecNs;
using nanovideo::PicturePace;
using nanovideo::PlaneFit;
using nanovideo::planeFit;
using nanovideo::quarterTurns;
using nanovideo::RebuildBudget;
using nanovideo::ShownSize;
using nanovideo::shownSize;
using nanovideo::SoundClock;
using nanovideo::soundRejoins;
using nanovideo::StallClock;
using nanovideo::storedCorner;
using nanovideo::YuvToRgb;
using nanovideo::yuvToRgb;

namespace {

constexpr int64_t kMs = 1000000;

// Pictures every 40 ms from FROM to TO.
void play(RebuildBudget& b, int64_t from, int64_t to) {
    for (int64_t t = from; t <= to; t += 40 * kMs) b.picture(t);
}

// What the shader makes of a sample with these three bytes, as bytes again.
void expectRgb(const YuvToRgb& m, int y, int cb, int cr, int r, int g, int b) {
    const float in[3] = {(float)y / 255.0f - m.off[0], (float)cb / 255.0f - m.off[1],
                         (float)cr / 255.0f - m.off[2]};
    const int want[3] = {r, g, b};
    for (int i = 0; i < 3; i++) {
        const float out = m.mat[i] * in[0] + m.mat[3 + i] * in[1] + m.mat[6 + i] * in[2];
        EXPECT_NEAR(std::min(std::max(out, 0.0f), 1.0f) * 255.0f, (float)want[i], 1.5f) << "colour " << i;
    }
}

}  // namespace

TEST(NanoVideoRebuild, OnePictureDoesNotGiveTheRebuildBack) {
    // A 1080p clip that stalls, is rebuilt, shows one picture and stalls again leaked a pool each time.
    RebuildBudget b;
    EXPECT_EQ(b.take(false, 1920, 1080), 1);
    b.picture(10 * kSecNs);
    EXPECT_EQ(b.take(false, 1920, 1080), 0);
}

TEST(NanoVideoRebuild, ThreeHealthySecondsGiveItBack) {
    RebuildBudget b;
    EXPECT_EQ(b.take(false, 1920, 1080), 1);
    play(b, 10 * kSecNs, 12 * kSecNs);
    EXPECT_EQ(b.take(false, 1920, 1080), 0);   // 2 s: not yet
    play(b, 20 * kSecNs, 23 * kSecNs);
    EXPECT_EQ(b.take(false, 1920, 1080), 1);
}

TEST(NanoVideoRebuild, AGapStartsTheHealthyTimeAgain) {
    RebuildBudget b;
    EXPECT_EQ(b.take(false, 1920, 1080), 1);
    play(b, 10 * kSecNs, 12 * kSecNs);
    play(b, 15 * kSecNs, 17 * kSecNs);   // 7 s after the first picture, 2 s after the gap
    EXPECT_EQ(b.take(false, 1920, 1080), 0);
}

TEST(NanoVideoRebuild, AFullHdClipGetsThreeInItsLife) {
    RebuildBudget b;
    int64_t t = kSecNs;
    for (int i = 0; i < 3; i++) {
        EXPECT_EQ(b.take(false, 1920, 1080), 1);
        play(b, t, t + 4 * kSecNs);
        t += 10 * kSecNs;
    }
    EXPECT_EQ(b.take(false, 1920, 1080), 0);
    play(b, t, t + 60 * kSecNs);
    EXPECT_EQ(b.take(false, 1920, 1080), 0);   // nothing gives this back
}

TEST(NanoVideoRebuild, ASmallClipReachesTheSoftwareDecoder) {
    RebuildBudget b;
    for (int attempt = 1; attempt <= 4; attempt++) EXPECT_EQ(b.take(false, 720, 576), attempt);
    EXPECT_EQ(b.take(false, 720, 576), 0);
}

TEST(NanoVideoRebuild, ASmallClipHasALimitToo) {
    RebuildBudget b;
    int64_t t = kSecNs;
    int n = 0;
    while (n < 100 && b.take(false, 1280, 720) != 0) {
        n++;
        play(b, t, t + 4 * kSecNs);
        t += 10 * kSecNs;
    }
    EXPECT_EQ(n, 6);   // three 1080p pools hold six of 720p
}

TEST(NanoVideoRebuild, AFedFullHdStreamTriesTheSoftwareDecoderOnce) {
    RebuildBudget b;
    EXPECT_EQ(b.take(true, 1920, 1080), 1);
    EXPECT_EQ(b.take(true, 1920, 1080), 2);
    EXPECT_EQ(b.take(true, 1920, 1080), 3);
    EXPECT_EQ(b.take(true, 1920, 1080), 0);
}

TEST(NanoVideoRebuild, EveryClipGetsOne) {
    RebuildBudget big;
    EXPECT_EQ(big.take(false, 3840, 2160), 1);
    play(big, kSecNs, 5 * kSecNs);
    EXPECT_EQ(big.take(false, 3840, 2160), 0);
    RebuildBudget unknown;
    EXPECT_EQ(unknown.take(true, 0, -1), 1);
}

TEST(NanoVideoStall, ASilentDecoderStallsAfterItsWindow) {
    const int64_t t0 = 100 * kSecNs;
    StallClock c(t0);
    EXPECT_FALSE(c.stalled(t0 + 4 * kSecNs, true));
    EXPECT_TRUE(c.stalled(t0 + 4 * kSecNs + 1, true));
    EXPECT_FALSE(c.stalled(t0 + 7 * kSecNs, false));
    EXPECT_TRUE(c.stalled(t0 + 7 * kSecNs + 1, false));
    c.output(t0 + 6 * kSecNs);
    EXPECT_FALSE(c.stalled(t0 + 10 * kSecNs, true));
}

TEST(NanoVideoStall, APauseDoesNotCount) {
    StallClock c(0);
    c.output(2 * kSecNs);
    c.paused(60 * kSecNs);
    EXPECT_FALSE(c.stalled(60 * kSecNs + kMs, true));
    EXPECT_TRUE(c.stalled(65 * kSecNs, true));
}

TEST(NanoVideoStall, ADryDemuxerIsNoStallOnceItPlays) {
    StallClock c(0);
    c.input(true, 0);
    c.output(0);
    for (int64_t t = 0; t <= 20 * kSecNs; t += 100 * kMs) c.input(false, t);   // the network is gone for 20 s
    EXPECT_FALSE(c.stalled(20 * kSecNs, true));
    // Input again and still no picture: the decoder's own silence, from the end of the dry time.
    for (int64_t t = 20 * kSecNs; t <= 25 * kSecNs; t += 100 * kMs) c.input(true, t);
    EXPECT_TRUE(c.stalled(25 * kSecNs, true));
}

TEST(NanoVideoStall, ADecoderThatNeverGaveAPictureIsNotExcused) {
    StallClock c(0);
    c.input(true, 0);
    for (int64_t t = 0; t <= 5 * kSecNs; t += 100 * kMs) c.input(false, t);
    EXPECT_TRUE(c.stalled(5 * kSecNs, true));
    c.output(5 * kSecNs);
    c.emptied(6 * kSecNs);   // a seek: the first picture after it is waited for in the same way
    for (int64_t t = 6 * kSecNs; t <= 11 * kSecNs; t += 100 * kMs) c.input(false, t);
    EXPECT_TRUE(c.stalled(11 * kSecNs, true));
}

TEST(NanoVideoStall, ASlowReadIsTheNetworksTime) {
    StallClock c(0);
    c.read(9 * kSecNs);
    EXPECT_FALSE(c.stalled(9 * kSecNs + 5 * kMs, false));
    EXPECT_TRUE(c.stalled(17 * kSecNs, false));
    StallClock quick(0);
    quick.read(3 * kMs);   // an ordinary read changes nothing
    EXPECT_TRUE(quick.stalled(7 * kSecNs + 1, false));
}

TEST(NanoVideoSoundClock, OneThatStandsOrCrawlsIsStalled) {
    SoundClock c;
    EXPECT_FALSE(c.stalled(5.0, 10 * kSecNs));
    EXPECT_FALSE(c.stalled(5.0, 10 * kSecNs + 900 * kMs));    // not looked at yet
    EXPECT_TRUE(c.stalled(5.1, 12 * kSecNs));
    EXPECT_TRUE(c.stalled(5.6, 12 * kSecNs + 500 * kMs));
    EXPECT_FALSE(c.stalled(6.6, 13 * kSecNs + 500 * kMs));    // it runs again
}

TEST(NanoVideoSoundClock, APauseIsNoStall) {
    SoundClock c;
    EXPECT_FALSE(c.stalled(5.0, 10 * kSecNs));
    c.restart();                                              // paused for 20 s
    EXPECT_FALSE(c.stalled(5.5, 30 * kSecNs));
    EXPECT_FALSE(c.stalled(6.7, 31 * kSecNs + 200 * kMs));
}

// An .avi with two seconds of a still scene stored as pictures that were left out.
TEST(NanoVideoPace, AStillSceneIsWaitedOut) {
    PicturePace p(true);
    EXPECT_EQ(p.next(0.0, 0, PicturePace::kNoClock, false), PicturePace::kWait);
    EXPECT_EQ(p.next(0.04, 40 * kMs, PicturePace::kRuns, false), PicturePace::kWait);
    p.seek(10.0);
    EXPECT_EQ(p.next(10.0, 0, PicturePace::kRuns, false), PicturePace::kWait);
    EXPECT_FALSE(p.still(40 * kMs));
    EXPECT_EQ(p.next(12.0, 1960 * kMs, PicturePace::kRuns, false), PicturePace::kWait);
    EXPECT_TRUE(p.still(1960 * kMs));
    EXPECT_EQ(p.next(12.04, 40 * kMs, PicturePace::kRuns, false), PicturePace::kWait);
    // The gap is used up: a long wait is a wrong clock again.
    EXPECT_EQ(p.next(12.08, 2 * kSecNs, PicturePace::kRuns, false), PicturePace::kWildAhead);
}

TEST(NanoVideoPace, AStillSceneWithoutSoundTakesItsTimeToo) {
    PicturePace p(true);
    EXPECT_EQ(p.next(0.0, 0, PicturePace::kNoClock, false), PicturePace::kWait);
    EXPECT_EQ(p.next(8.0, 8 * kSecNs, PicturePace::kNoClock, false), PicturePace::kWait);
}

// The film's first picture is shown at once, as the sound only starts with it; the next ones wait.
TEST(NanoVideoPace, PicturesThatStartAfterTheSound) {
    PicturePace p(true);
    EXPECT_EQ(p.next(2.0, 0, PicturePace::kNoClock, false), PicturePace::kWait);
    EXPECT_EQ(p.next(2.04, 40 * kMs, PicturePace::kNoClock, false), PicturePace::kWait);
    EXPECT_EQ(p.next(2.08, 2060 * kMs, PicturePace::kRuns, false), PicturePace::kWait);
    EXPECT_EQ(p.next(2.12, 2 * kSecNs, PicturePace::kRuns, false), PicturePace::kWildAhead);
}

// A paused seek into a still scene shows its own picture; playing on waits for the one after it.
TEST(NanoVideoPace, APausedSeekIntoAStillScene) {
    PicturePace p(true);
    p.seek(10.0);
    p.passed(9.978);
    p.passed(10.0);
    EXPECT_EQ(p.next(13.0, 3 * kSecNs, PicturePace::kRuns, false), PicturePace::kWait);
    EXPECT_TRUE(p.still(3 * kSecNs));
}

// Paused at 0:32 in a still scene, by a seek or while it played, with the next picture at 0:45: playing on
// has 13 s to go until then. Taken for the start of its own time, that picture came at once.
TEST(NanoVideoPace, PlayingOnInAStillSceneWaitsForTheNextPicture) {
    PicturePace p(true);
    p.seek(32.0);
    p.passed(32.0);
    EXPECT_EQ(p.anchor(45.0, 32.0), 32.0);
    EXPECT_EQ(p.next(45.0, 13 * kSecNs, PicturePace::kNoClock, false), PicturePace::kWait);
    EXPECT_EQ(p.anchor(45.04, 45.0), 45.0);                  // an ordinary pause: a picture's time
}

TEST(NanoVideoPace, TheFirstPictureStartsTheTime) {
    PicturePace p(true);
    EXPECT_EQ(p.anchor(2.0, 0.0), 2.0);                      // the film's first one
    p.next(2.0, 0, PicturePace::kNoClock, false);
    p.seek(100.0);
    EXPECT_EQ(p.anchor(101.0, 100.0), 101.0);                // and the one after a seek
    PicturePace broadcast(false);
    broadcast.next(5000.0, 0, PicturePace::kNoClock, false);
    EXPECT_EQ(broadcast.anchor(5060.0, 5000.0), 5060.0);     // its times can jump
}

// A slide show without sound, a slide every 15 s: the last one from 0:45 stays as long as the others.
TEST(NanoVideoFilmEnd, TheLastPictureStaysForItsTime) {
    FilmEnd e(45.0, 60.0);
    EXPECT_FALSE(e.over(-1.0, 14.0));
    EXPECT_NEAR(e.place(), 59.0, 1e-9);
    EXPECT_TRUE(e.over(-1.0, 1.5));
    FilmEnd past(60.5, 60.0);
    EXPECT_TRUE(past.over(-1.0, 0.016));
    EXPECT_EQ(past.place(), 60.5);                           // never back
}

TEST(NanoVideoFilmEnd, LongerSoundPlaysToItsEnd) {
    FilmEnd e(59.96, 60.0);
    EXPECT_FALSE(e.over(59.5, 0.016));                       // the sound is a little behind
    EXPECT_EQ(e.place(), 59.96);
    EXPECT_FALSE(e.over(63.0, 3.5));
    EXPECT_EQ(e.place(), 63.0);
    EXPECT_TRUE(e.over(-1.0, 0.016));                        // now it ended
}

// The sound ended or stands before the film's end: the rest goes by the time that passes.
TEST(NanoVideoFilmEnd, ShorterSoundDoesNotEndTheFilm) {
    FilmEnd e(45.0, 60.0);
    EXPECT_FALSE(e.over(50.0, 5.0));
    EXPECT_FALSE(e.over(-1.0, 5.0));
    EXPECT_NEAR(e.place(), 55.0, 1e-9);
    EXPECT_TRUE(e.over(-1.0, 5.0));
}

TEST(NanoVideoSoundRejoins, SoundThatFellBehind) {
    EXPECT_FALSE(soundRejoins(102.0, 100.0, false, 0.0, 0));
    EXPECT_TRUE(soundRejoins(104.0, 100.0, false, 0.0, 0));
    EXPECT_TRUE(soundRejoins(104.0, 100.0, false, 0.0, kBrokenSoundTries));
    EXPECT_FALSE(soundRejoins(104.0, 0.0, false, 0.0, 0));   // it has not started yet
}

// A film of 90 minutes whose sound cannot be decoded for a while from 0:40:00 on.
TEST(NanoVideoSoundRejoins, SoundThatBrokeOff) {
    EXPECT_FALSE(soundRejoins(2402.0, 2400.0, true, 5400.0, 0));
    EXPECT_TRUE(soundRejoins(2404.0, 2400.0, true, 5400.0, 0));
    EXPECT_TRUE(soundRejoins(2424.0, 2400.0, true, 5400.0, kBrokenSoundTries - 1));
    EXPECT_FALSE(soundRejoins(2434.0, 2400.0, true, 5400.0, kBrokenSoundTries));   // there is no more
}

TEST(NanoVideoSoundRejoins, SoundThatIsOver) {
    EXPECT_FALSE(soundRejoins(2404.0, 2399.0, true, 2400.0, 0));   // its track is shorter than the picture
    EXPECT_FALSE(soundRejoins(2404.0, 2380.0, true, 2400.0, 0));   // broken near the end, which has passed
    EXPECT_FALSE(soundRejoins(2404.0, 2400.0, true, 0.0, 0));      // a length nobody knows
}

// The sound ended a minute before the picture. Its clock stands: followed, it would count as stalled and the
// rest would be shown as fast as it decodes. No clock at all is what lets each picture have its time.
TEST(NanoVideoPace, AfterTheSoundsEndThePicturesKeepTheirTime) {
    SoundClock c;
    c.stalled(60.0, 0);
    EXPECT_TRUE(c.stalled(60.0, 1100 * kMs));
    PicturePace p(true);
    p.seek(60.0);
    for (int n = 1; n <= 50; n++)
        EXPECT_EQ(p.next(60.0 + n * 0.04, 40 * kMs, PicturePace::kNoClock, false), PicturePace::kWait);
    EXPECT_EQ(p.next(70.0, 8 * kSecNs, PicturePace::kNoClock, false), PicturePace::kWait);   // a still scene
}

// The sound ran dry in the gap: the picture must go on, or the thread that feeds both never does.
TEST(NanoVideoPace, AStalledClockIsNotWaitedFor) {
    PicturePace p(true);
    p.seek(10.0);
    EXPECT_EQ(p.next(12.0, 0, PicturePace::kStalled, false), PicturePace::kWait);   // the caller's wait is 0
    EXPECT_EQ(p.next(12.04, 2 * kSecNs, PicturePace::kRuns, false), PicturePace::kWildAhead);
}

// A broadcast's times jump, ahead and back: shown now, as is a picture that is late or far too early.
TEST(NanoVideoPace, ABroadcastsJumpIsNotWaitedFor) {
    PicturePace p(false);
    EXPECT_EQ(p.next(5000.0, 0, PicturePace::kNoClock, false), PicturePace::kWait);   // it starts anywhere
    EXPECT_EQ(p.next(5002.0, 2 * kSecNs, PicturePace::kRuns, false), PicturePace::kJump);
    EXPECT_FALSE(p.still(2 * kSecNs));
    EXPECT_EQ(p.next(5001.0, 0, PicturePace::kRuns, false), PicturePace::kJump);
    EXPECT_EQ(p.next(5001.04, -600 * kMs, PicturePace::kRuns, false), PicturePace::kLate);
    EXPECT_EQ(p.next(5001.08, 1500 * kMs, PicturePace::kRuns, false), PicturePace::kWait);
    EXPECT_EQ(p.next(5001.12, 1600 * kMs, PicturePace::kRuns, false), PicturePace::kWildAhead);
    EXPECT_EQ(p.next(5001.16, 1600 * kMs, PicturePace::kRuns, true), PicturePace::kWait);   // after a seek
}

// Forward by a minute from 0:10. The picture for 1:10 came while the sound still played at 0:10, and it was
// held for the minute that clock said.
TEST(NanoVideoPace, AWaitByTheOldPlacesClockEndsWithTheSoundsSeek) {
    PicturePace p(false);
    EXPECT_EQ(p.next(70.0, 60 * kSecNs, PicturePace::kRuns, true), PicturePace::kWait);
    const int64_t left = 60 * kSecNs - 30 * kMs;
    EXPECT_EQ(p.heldFor(70.0, left, 10.03, true), left);   // the sound has not moved yet
    EXPECT_EQ(p.heldFor(70.0, left, 70.0, true), 0);       // it has
    EXPECT_NEAR((double)p.heldFor(70.0, left, 69.8, true), 200.0 * kMs, 1000.0);   // and began a little earlier
    EXPECT_EQ(p.heldFor(70.0, left, 71.0, true), 0);       // or later
}

// The sound stops for its own seek, which can take seconds: the picture is shown meanwhile, as one that
// comes in that time is.
TEST(NanoVideoPace, AWaitWhoseClockWentAwayAfterASeekEnds) {
    PicturePace p(false);
    EXPECT_EQ(p.heldFor(70.0, 50 * kSecNs, -1.0, true), 0);
    EXPECT_EQ(p.heldFor(70.0, 300 * kMs, -1.0, true), 300 * kMs);    // a picture's own time
    EXPECT_EQ(p.heldFor(70.0, kSecNs, -1.0, false), kSecNs);         // no seek: the wait was a right one
}

// The sound of a still scene can end in it, or be on its way after a seek: the scene keeps its time.
TEST(NanoVideoPace, AStillSceneIsHeldWithoutAClock) {
    PicturePace p(true);
    p.seek(10.0);
    EXPECT_EQ(p.next(14.0, 4 * kSecNs, PicturePace::kNoClock, true), PicturePace::kWait);
    EXPECT_EQ(p.heldFor(14.0, 3 * kSecNs, -1.0, true), 3 * kSecNs);
}

// Sound that stands (it ran dry) must not add to a wait, or the picture never goes on.
TEST(NanoVideoPace, AWaitNeverGrows) {
    PicturePace p(false);
    EXPECT_EQ(p.heldFor(20.0, 200 * kMs, 15.0, false), 200 * kMs);
    EXPECT_EQ(p.heldFor(20.0, 200 * kMs, 19.85, false), 200 * kMs);   // 50 ms apart: left alone
}

// Linux: Motion JPEG and DivX 3 films, and a camera's big-endian sound, have no Android type.
TEST(NanoVideoCodecName, FfmpegsPrefixIsNotShown) {
    EXPECT_EQ(codecShortName("video/x-ffmpeg-mjpeg"), "MJPEG");
    EXPECT_EQ(codecShortName("video/x-ffmpeg-msmpeg4v3"), "MSMPEG4V3");
    EXPECT_EQ(codecShortName("audio/x-ffmpeg-pcm_s16be"), "PCM");
}

TEST(NanoVideoCodecName, TheOthersStayAsTheyWere) {
    EXPECT_EQ(codecShortName("video/avc"), "AVC");
    EXPECT_EQ(codecShortName("video/mpeg2"), "MPEG2");
    EXPECT_EQ(codecShortName("audio/raw"), "PCM");
    EXPECT_EQ(codecShortName("audio/3gpp"), "3GPP");
    EXPECT_EQ(codecShortName(nullptr), "");
}

// Which films in a library of an older version are read again for their names.
TEST(NanoVideoCodecName, OnlyFfmpegsNamesAreStale) {
    EXPECT_TRUE(innerCodecName("X-FFMPEG-MJPEG"));
    EXPECT_TRUE(innerCodecName("X-FFMPEG-PCM_S16BE"));
    EXPECT_FALSE(innerCodecName("MJPEG"));
    EXPECT_FALSE(innerCodecName("AVC"));
    EXPECT_FALSE(innerCodecName(""));
}

// An old phone's .3gp was kept without a sound codec while its AMR sound could not be played.
TEST(NanoVideoCodecName, AFilmKeptWithoutSoundIsReadAgain) {
    EXPECT_TRUE(codecsStale("H263", ""));
    EXPECT_TRUE(codecsStale("AVC", "X-FFMPEG-PCM_S16BE"));
    EXPECT_FALSE(codecsStale("AVC", "AAC"));
    EXPECT_FALSE(codecsStale("", ""));           // nothing in it could be read: nor can it now
}

TEST(NanoVideoTurn, OnlyQuarterTurnsCount) {
    EXPECT_EQ(quarterTurns(0), 0);
    EXPECT_EQ(quarterTurns(90), 1);
    EXPECT_EQ(quarterTurns(270), 3);
    EXPECT_EQ(quarterTurns(360), 0);
    EXPECT_EQ(quarterTurns(-90), 3);
    EXPECT_EQ(quarterTurns(45), 0);
}

// A phone held upright stores 1920x1080 and asks for a quarter turn: the picture is taller than wide. Fitted
// as 1920x1080 it was squashed.
TEST(NanoVideoTurn, AnUprightPhoneVideoIsTallerThanWide) {
    const ShownSize up = shownSize(1920.0f, 1080.0f, 0.0f, 1);
    EXPECT_EQ(up.w, 1080.0f);
    EXPECT_EQ(up.h, 1920.0f);
    const ShownSize over = shownSize(1920.0f, 1080.0f, 0.0f, 2);   // held upside down
    EXPECT_EQ(over.w, 1920.0f);
    EXPECT_EQ(over.h, 1080.0f);
    const ShownSize wide = shownSize(720.0f, 480.0f, 1.5f, 3);     // the pixels' shape is the stored picture's
    EXPECT_EQ(wide.w, 480.0f);
    EXPECT_EQ(wide.h, 720.0f);
}

// Turned clockwise, the stored picture's top left comes to the top right.
TEST(NanoVideoTurn, TheCornersGoRoundClockwise) {
    for (int k = 0; k < 4; k++) EXPECT_EQ(storedCorner(k, 0), k);
    EXPECT_EQ(storedCorner(1, 1), 0);
    EXPECT_EQ(storedCorner(0, 1), 3);
    EXPECT_EQ(storedCorner(2, 2), 0);
    EXPECT_EQ(storedCorner(3, 3), 0);
}

// The picker's next preview, or the wallpaper chosen in it, on a device with one decoder.
TEST(NanoVideoDecoderTurn, AFreeDecoderIsTakenAtOnce) {
    int64_t since = 0;
    EXPECT_TRUE(decoderTurn(true, 1000, &since));
    EXPECT_EQ(since, 0);
}

TEST(NanoVideoDecoderTurn, TheNextVideoWaitsUntilTheLastOneHasClosed) {
    int64_t since = 0;
    EXPECT_FALSE(decoderTurn(false, 1000, &since));
    EXPECT_FALSE(decoderTurn(false, 3500, &since));
    EXPECT_TRUE(decoderTurn(true, 3516, &since));
    EXPECT_EQ(since, 0);
}

TEST(NanoVideoDecoderTurn, OneThatNeverClosesHoldsEachVideoUpForSixSeconds) {
    int64_t since = 0;
    EXPECT_FALSE(decoderTurn(false, 1000, &since));
    EXPECT_FALSE(decoderTurn(false, 6999, &since));
    EXPECT_TRUE(decoderTurn(false, 7000, &since));
    EXPECT_FALSE(decoderTurn(false, 7016, &since));   // the one after it waits anew
    EXPECT_TRUE(decoderTurn(false, 13016, &since));
}

TEST(NanoVideoPlane, ASoundFrameGetsAllItAsksFor) {
    // 1080 visible lines of a 1920x1088 buffer.
    PlaneFit y = planeFit(1920 * 1088, 1920, 1, 0, 0, 1920, 1080);
    EXPECT_EQ(y.cols, 1920);
    EXPECT_EQ(y.rows, 1080);
    // Its Cb, two bytes a sample; Android's length ends at the last sample.
    PlaneFit u = planeFit(1920 * 543 + 2 * 959 + 1, 1920, 2, 0, 0, 960, 544);
    EXPECT_EQ(u.cols, 960);
    EXPECT_EQ(u.rows, 544);
}

TEST(NanoVideoPlane, AnOriginInsideThePlaneIsCounted) {
    PlaneFit f = planeFit(100 * 50, 100, 1, 10, 5, 100, 50);
    EXPECT_EQ(f.cols, 90);
    EXPECT_EQ(f.rows, 45);
}

TEST(NanoVideoPlane, ACropLargerThanTheMemoryIsCut) {
    PlaneFit f = planeFit(640, 64, 1, 0, 0, 100, 1000);
    EXPECT_EQ(f.cols, 64);
    EXPECT_EQ(f.rows, 10);
    // The memory ends inside the last line: that line is not used.
    f = planeFit(639, 64, 1, 0, 0, 64, 10);
    EXPECT_EQ(f.rows, 9);
}

TEST(NanoVideoPlane, NonsenseHoldsNothing) {
    EXPECT_EQ(planeFit(0, 64, 1, 0, 0, 64, 10).rows, 0);
    EXPECT_EQ(planeFit(640, 0, 1, 0, 0, 64, 10).rows, 0);
    EXPECT_EQ(planeFit(640, -64, 1, 0, 0, 64, 10).rows, 0);
    EXPECT_EQ(planeFit(640, 64, 0, 0, 0, 64, 10).rows, 0);
    EXPECT_EQ(planeFit(640, 64, 1, -1, 0, 64, 10).rows, 0);
    EXPECT_EQ(planeFit(640, 64, 1, 0, -1, 64, 10).rows, 0);
    EXPECT_EQ(planeFit(640, 64, 1, 64, 0, 64, 10).rows, 0);   // right of the plane
    EXPECT_EQ(planeFit(640, 64, 1, 0, 10, 64, 10).rows, 0);   // below it
    EXPECT_EQ(planeFit(30, 64, 1, 0, 0, 64, 10).rows, 0);     // not one whole line
    EXPECT_EQ(planeFit(640, 64, 2, 2147483647, 2147483647, 2147483647, 2147483647).rows, 0);
}

// A phone's recording: MP4 often says nothing, and the decoder finds the range in the picture stream.
TEST(NanoVideoRange, TheDecodersWordCountsBeforeTheTracks) {
    EXPECT_TRUE(fullRange(1, false));
    EXPECT_TRUE(fullRange(1, true));
    EXPECT_FALSE(fullRange(2, true));
    EXPECT_FALSE(fullRange(2, false));
}

TEST(NanoVideoRange, ADecoderThatSaysNothingLeavesItToTheTrack) {
    for (int told : {0, 3, -1, 65535}) {
        EXPECT_TRUE(fullRange(told, true)) << told;
        EXPECT_FALSE(fullRange(told, false)) << told;
    }
}

TEST(NanoVideoColours, LimitedRangeBt601) {
    const YuvToRgb m = yuvToRgb(false, false);
    expectRgb(m, 16, 128, 128, 0, 0, 0);
    expectRgb(m, 235, 128, 128, 255, 255, 255);
    expectRgb(m, 81, 90, 240, 255, 0, 0);
    expectRgb(m, 41, 240, 110, 0, 0, 255);
}

TEST(NanoVideoColours, LimitedRangeBt709) {
    const YuvToRgb m = yuvToRgb(false, true);
    expectRgb(m, 16, 128, 128, 0, 0, 0);
    expectRgb(m, 235, 128, 128, 255, 255, 255);
    expectRgb(m, 63, 102, 240, 255, 0, 0);
    expectRgb(m, 32, 240, 118, 0, 0, 255);
}

// Dark and bright greys stay what they are, and colours are not made stronger.
TEST(NanoVideoColours, FullRangeBt601) {
    const YuvToRgb m = yuvToRgb(true, false);
    for (int grey : {0, 8, 16, 128, 235, 245, 255}) expectRgb(m, grey, 128, 128, grey, grey, grey);
    expectRgb(m, 76, 85, 255, 255, 0, 0);
    expectRgb(m, 113, 118, 163, 162, 91, 95);
}

TEST(NanoVideoColours, FullRangeBt709) {
    const YuvToRgb m = yuvToRgb(true, true);
    for (int grey : {0, 8, 16, 128, 235, 245, 255}) expectRgb(m, grey, 128, 128, grey, grey, grey);
    expectRgb(m, 54, 99, 255, 255, 0, 0);
    expectRgb(m, 106, 122, 164, 163, 90, 95);
}
