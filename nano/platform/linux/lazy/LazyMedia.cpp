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

// FFmpeg's functions that Nano calls (compat/src/ndk_media_ffmpeg.cpp and imagedecoder.cpp, media/), found
// at their first use (LazyLib.h). The five libraries need each other: without libavutil none loads.

#include "LazyLib.h"

#ifdef NANO_LAZY_SONAME_AVUTIL

#include <errno.h>
#include <stdio.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavcodec/bsf.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/dict.h>
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/log.h>
#include <libavutil/mathematics.h>
#include <libavutil/mem.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace {
constexpr int kGone = AVERROR(ENOSYS);
int emptyLine(char* line, int size) {
    if (size > 0) *line = 0;
    return 0;
}
}

NANO_LAZY1(avutil, av_buffer_ref, nullptr)
NANO_LAZY1(avutil, av_buffer_unref, void())
NANO_LAZY2(avutil, av_channel_layout_compare, kGone)
NANO_LAZY2(avutil, av_channel_layout_copy, kGone)
NANO_LAZY2(avutil, av_channel_layout_default, void(*a0 = AVChannelLayout()))
NANO_LAZY1(avutil, av_channel_layout_uninit, void())
NANO_LAZY4(avutil, av_dict_get, nullptr)
NANO_LAZY0(avutil, av_frame_alloc, nullptr)
NANO_LAZY2(avutil, av_frame_apply_cropping, kGone)
NANO_LAZY1(avutil, av_frame_clone, nullptr)
NANO_LAZY2(avutil, av_frame_copy_props, kGone)
NANO_LAZY1(avutil, av_frame_free, void())
NANO_LAZY2(avutil, av_frame_get_buffer, kGone)
NANO_LAZY2(avutil, av_frame_move_ref, void())
NANO_LAZY1(avutil, av_frame_unref, void())
NANO_LAZY1(avutil, av_free, void())
NANO_LAZY1(avutil, av_freep, void())
NANO_LAZY1(avutil, av_get_pix_fmt_name, nullptr)
NANO_LAZY1(avutil, av_get_sample_fmt_name, nullptr)
NANO_LAZY5(avutil, av_hwdevice_ctx_create, kGone)
NANO_LAZY1(avutil, av_hwdevice_find_type_by_name, AV_HWDEVICE_TYPE_NONE)
NANO_LAZY3(avutil, av_hwframe_transfer_data, kGone)
NANO_LAZY7(avutil, av_log_format_line2, emptyLine(a4, a5))
NANO_LAZY0(avutil, av_log_get_level, AV_LOG_QUIET)
NANO_LAZY1(avutil, av_log_set_callback, void())
NANO_LAZY1(avutil, av_log_set_level, void())
NANO_LAZY1(avutil, av_malloc, nullptr)
NANO_LAZY1(avutil, av_mallocz, nullptr)
NANO_LAZY4(avutil, av_opt_set_chlayout, kGone)
NANO_LAZY1(avutil, av_pix_fmt_desc_get, nullptr)
NANO_LAZY3(avutil, av_rescale_q, 0)
NANO_LAZY3(avutil, av_strerror, (snprintf(a1, a2, "FFmpeg is missing"), kGone))

NANO_LAZY9(swresample, swr_alloc_set_opts2, kGone)
NANO_LAZY5(swresample, swr_convert, kGone)
NANO_LAZY1(swresample, swr_free, void())
NANO_LAZY2(swresample, swr_get_out_samples, kGone)
NANO_LAZY1(swresample, swr_init, kGone)

NANO_LAZY1(swscale, sws_freeContext, void())
NANO_LAZY1(swscale, sws_getCoefficients, nullptr)
NANO_LAZY10(swscale, sws_getContext, nullptr)
NANO_LAZY7(swscale, sws_scale, kGone)
NANO_LAZY8(swscale, sws_setColorspaceDetails, -1)

NANO_LAZY2(avcodec, av_bsf_alloc, kGone)
NANO_LAZY1(avcodec, av_bsf_flush, void())
NANO_LAZY1(avcodec, av_bsf_free, void())
NANO_LAZY1(avcodec, av_bsf_get_by_name, nullptr)
NANO_LAZY1(avcodec, av_bsf_init, kGone)
NANO_LAZY2(avcodec, av_bsf_receive_packet, kGone)
NANO_LAZY2(avcodec, av_bsf_send_packet, kGone)
NANO_LAZY2(avcodec, av_new_packet, kGone)
NANO_LAZY0(avcodec, av_packet_alloc, nullptr)
NANO_LAZY1(avcodec, av_packet_clone, nullptr)
NANO_LAZY1(avcodec, av_packet_free, void())
NANO_LAZY2(avcodec, av_packet_move_ref, void())
NANO_LAZY3(avcodec, av_packet_side_data_get, nullptr)
NANO_LAZY1(avcodec, av_packet_unref, void())
NANO_LAZY1(avcodec, avcodec_alloc_context3, nullptr)
NANO_LAZY1(avcodec, avcodec_descriptor_get_by_name, nullptr)
NANO_LAZY1(avcodec, avcodec_find_decoder, nullptr)
NANO_LAZY1(avcodec, avcodec_flush_buffers, void())
NANO_LAZY1(avcodec, avcodec_free_context, void())
NANO_LAZY1(avcodec, avcodec_get_name, "unknown_codec")
NANO_LAZY3(avcodec, avcodec_open2, kGone)
NANO_LAZY0(avcodec, avcodec_parameters_alloc, nullptr)
NANO_LAZY2(avcodec, avcodec_parameters_copy, kGone)
NANO_LAZY1(avcodec, avcodec_parameters_free, void())
NANO_LAZY2(avcodec, avcodec_parameters_to_context, kGone)
NANO_LAZY2(avcodec, avcodec_receive_frame, kGone)
NANO_LAZY2(avcodec, avcodec_send_packet, kGone)

NANO_LAZY1(avformat, av_find_input_format, nullptr)
NANO_LAZY2(avformat, av_read_frame, kGone)
NANO_LAZY4(avformat, av_seek_frame, kGone)
NANO_LAZY0(avformat, avformat_alloc_context, nullptr)
NANO_LAZY1(avformat, avformat_close_input, void())
NANO_LAZY2(avformat, avformat_find_stream_info, kGone)
NANO_LAZY3(avformat, avformat_index_get_entry_from_timestamp, nullptr)
NANO_LAZY4(avformat, avformat_open_input, kGone)
NANO_LAZY6(avformat, avformat_seek_file, kGone)
NANO_LAZY7(avformat, avio_alloc_context, nullptr)
NANO_LAZY1(avformat, avio_context_free, void())

#endif
