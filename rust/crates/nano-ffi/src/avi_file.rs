// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoAviFile.h's calls. The object is an open file.

use nano_core::avi_file::{
    self, AudioInfo, AviFile, Gap, Part, Place, Sample, SoundGaps, SoundStart, VideoInfo,
};

/// The file, once it could be opened.
#[derive(Default)]
pub struct Avi(Option<AviFile>);

impl Avi {
    fn file(&self) -> &AviFile {
        self.0.as_ref().expect("NanoAviFile asks only an open file")
    }
}

/// What NanoAviFile keeps of an open file.
type Opened = (Option<VideoInfo>, Vec<AudioInfo>, Vec<i32>, f64, i32, bool);

crate::ffi! {
    new nano_ffi_avi_new() -> Avi { Avi::default() }
    drop nano_ffi_avi_free(Avi);

    /// The pictures, the sound streams, those of them that are tracks, the film's length, the number of samples, and
    /// whether the pictures are MPEG-4. None: it is no AVI with anything in it, or this was stopped.
    on nano_ffi_avi_open(avi: Avi, host; path: &[u8]) -> Option<Opened> {
        avi.0 = AviFile::open(path, host.stop_flag());
        avi.0.as_ref().map(|file| {
            let count = file.samples.len() as i32;
            let (audio, playable) = (file.audio.clone(), file.playable.clone());
            (file.video.clone(), audio, playable, file.duration, count, file.is_mpeg4())
        })
    }
    /// So many samples from this one on, as far as there are.
    on nano_ffi_avi_samples(avi: Avi; from: usize, count: usize) -> Vec<Sample> {
        avi.file().samples.iter().skip(from).take(count).copied().collect()
    }
    /// 1 when the buffer, which has the sample's size, was filled, else 0.
    fill nano_ffi_avi_read(avi: Avi, to; sample: usize) -> i64 {
        avi.file().read_sample(sample, to).into()
    }
    on nano_ffi_avi_seek_place(avi: Avi, host; time: f64, track: i32) -> Place {
        match &mut avi.0 {
            Some(file) => file.seek_place(time, track, host.stop_flag()),
            None => Place { video: -1, lead: 0, is_held: false, audio: -1 },
        }
    }
    on nano_ffi_avi_audio_place(avi: Avi; track: i32, time: f64, from: i32) -> i32 {
        avi.file().audio_place(track, time, from).map_or(-1, |i| i as i32)
    }
    on nano_ffi_avi_sound_start(avi: Avi; track: i32, time: f64, from: i32) -> SoundStart {
        avi.file().sound_start(track, time, from)
    }
    on nano_ffi_avi_sound_seconds(avi: Avi; sample: usize) -> f64 {
        avi.file().sound_seconds(sample)
    }
    on nano_ffi_avi_video_csd(avi: Avi;) -> Option<Vec<u8>> {
        avi.file().video_csd()
    }

    fn nano_ffi_avi_lead_time(time: f64, left: i32) -> f64 { avi_file::lead_time(time, left) }
    /// The buffer has two bytes for each sample.
    fill nano_ffi_avi_pcm_to_16(to; data: &[u8], bits: i32) -> i64 {
        avi_file::pcm_to_16(data, bits, to);
        0
    }
    fn nano_ffi_avi_place_gaps(
        state: SoundGaps, gaps: Vec<Gap>, samples: usize, frame_bytes: i32, guess: f64,
    ) -> (SoundGaps, Vec<Part>) {
        let mut state = state;
        let parts = state.place(&gaps, samples, frame_bytes, guess);
        (state, parts)
    }
}
