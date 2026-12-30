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

// Nano's Rust, as its C++ sees it: one line here for each function that rust/crates/nano-ffi exports, all in one static
// library (libnano_ffi). Android: built before Android's own build and put beside Android.bp (scripts/aosp/system.sh).
// Linux: linux/package/thimsy-rust. tests/rust.sh holds the names to the library's.
//
// A module that is Rust keeps its header and a .cpp file that calls these functions through NanoFfiCall.h. All have one
// form: the arguments and the answer are values written one after another (NanoFfiWire.h), and what each takes and gives
// is in the module's file in rust/crates/nano-ffi/src.
//
// A program that links the library links with --gc-sections: the library calls zlib and libcrypto for some modules, and a
// program without those modules does not have them. Where another of its libraries needs one of the two, GNU's linker
// still wants to see it: then it goes last, after --as-needed.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <atomic>
#include <string>

extern "C" {

// The library's version and the compiler's, "nano-ffi 0.1.0, rustc 1.97.1", as snprintf writes: at most
// `size` bytes at `out` with the closing NUL, and the length of the whole text is returned.
size_t nano_ffi_version(char* out, size_t size);

// Values that the library owns until nano_ffi_free gets them back.
struct NanoFfiAnswer {
    uint8_t* data;
    size_t size;
    size_t room;
};
void nano_ffi_free(NanoFfiAnswer answer);

// What the Rust may ask of its caller while it runs (NanoFfiCall.h's Host). `ask` answers with one nano_ffi_answer.
struct NanoFfiHost {
    void* context;
    void (*ask)(void* context, uint32_t which, const uint8_t* asked, size_t size, void* to);
    const std::atomic<bool>* stopped;
};
void nano_ffi_answer(void* to, const uint8_t* bytes, size_t size);
// Before that answer, where the Rust takes one in pieces (NanoFfiCall.h's Reply). False: it wants no more.
bool nano_ffi_piece(void* to, const uint8_t* bytes, size_t size);

typedef NanoFfiAnswer (*NanoFfiFunction)(void* self, const NanoFfiHost* host, const uint8_t* data, size_t size);
typedef void* (*NanoFfiNew)(const NanoFfiHost* host, const uint8_t* data, size_t size);
typedef void (*NanoFfiDrop)(void* self);
// One that writes into the caller's own memory, `room` bytes at `to`, and answers with a number.
typedef int64_t (*NanoFfiFill)(const void* self, const uint8_t* data, size_t size, uint8_t* to, size_t room);
#define NANO_FFI_CALL(name) NanoFfiAnswer name(void* self, const NanoFfiHost* host, const uint8_t* data, size_t size)
#define NANO_FFI_NEW(name) void* name(const NanoFfiHost* host, const uint8_t* data, size_t size)
#define NANO_FFI_DROP(name) void name(void* self)
#define NANO_FFI_FILL(name) int64_t name(const void* self, const uint8_t* data, size_t size, uint8_t* to, size_t room)

// NanoJson.cpp
NANO_FFI_CALL(nano_ffi_json_parse);
NANO_FFI_CALL(nano_ffi_json_serialize);
NANO_FFI_CALL(nano_ffi_json_utf8_text);

// NanoAtomicFile.h
NANO_FFI_CALL(nano_ffi_atomic_write);
NANO_FFI_CALL(nano_ffi_atomic_copy);
NANO_FFI_CALL(nano_ffi_atomic_open_temp);

// NanoArchive.cpp, NanoArchiveMem.h and NanoZipCheck.h
NANO_FFI_CALL(nano_ffi_archive_format_of_name);
NANO_FFI_CALL(nano_ffi_archive_format_of_start);
NANO_FFI_CALL(nano_ffi_archive_format_of_file);
NANO_FFI_NEW(nano_ffi_archive_open);
NANO_FFI_CALL(nano_ffi_archive_list);
NANO_FFI_CALL(nano_ffi_archive_read);
NANO_FFI_DROP(nano_ffi_archive_close);
NANO_FFI_CALL(nano_ffi_archive_extract);
NANO_FFI_CALL(nano_ffi_archive_compress);
NANO_FFI_CALL(nano_ffi_archive_solid_block_cap);
NANO_FFI_CALL(nano_ffi_archive_read_block_cap);
NANO_FFI_CALL(nano_ffi_zip_list_missing);
NANO_FFI_CALL(nano_ffi_zip_file_list_missing);

// NanoManual.cpp
NANO_FFI_CALL(nano_ffi_manual_kind_of);
NANO_FFI_CALL(nano_ffi_manual_comic_format);
NANO_FFI_CALL(nano_ffi_manual_is_page_name);
NANO_FFI_CALL(nano_ffi_manual_natural_less);
NANO_FFI_CALL(nano_ffi_manual_comic_pages);
NANO_FFI_CALL(nano_ffi_manual_page_decodable);
NANO_FFI_CALL(nano_ffi_manual_page_size);

// NanoNdsBanner.cpp
NANO_FFI_CALL(nano_ffi_nds_banner_read);
NANO_FFI_CALL(nano_ffi_nds_banner_load);
NANO_FFI_NEW(nano_ffi_nds_book_new);
NANO_FFI_DROP(nano_ffi_nds_book_free);
NANO_FFI_CALL(nano_ffi_nds_book_look);
NANO_FFI_CALL(nano_ffi_nds_book_icon);
NANO_FFI_CALL(nano_ffi_nds_book_next);
NANO_FFI_CALL(nano_ffi_nds_book_land);
NANO_FFI_CALL(nano_ffi_nds_book_queued);
NANO_FFI_CALL(nano_ffi_nds_book_title);
NANO_FFI_CALL(nano_ffi_nds_book_take_stale);
NANO_FFI_CALL(nano_ffi_nds_book_icons_held);

// NanoSharedFiles.h
NANO_FFI_CALL(nano_ffi_shared_is_private);
NANO_FFI_CALL(nano_ffi_shared_may_lead_to);
NANO_FFI_CALL(nano_ffi_shared_real_path);
NANO_FFI_CALL(nano_ffi_shared_open_folder);
NANO_FFI_CALL(nano_ffi_shared_open_read);
NANO_FFI_CALL(nano_ffi_shared_folder_of);
NANO_FFI_CALL(nano_ffi_shared_create_new);
NANO_FFI_CALL(nano_ffi_shared_may_write_in);
NANO_FFI_CALL(nano_ffi_shared_replace);
NANO_FFI_CALL(nano_ffi_shared_copy);
NANO_FFI_CALL(nano_ffi_shared_move);
NANO_FFI_NEW(nano_ffi_new_file);
NANO_FFI_CALL(nano_ffi_new_file_fd);
NANO_FFI_CALL(nano_ffi_new_file_write);
NANO_FFI_CALL(nano_ffi_new_file_commit);
NANO_FFI_DROP(nano_ffi_new_file_free);

// NanoOwnedFiles.cpp
NANO_FFI_CALL(nano_ffi_owned_migration_done);
NANO_FFI_CALL(nano_ffi_owned_record_migration);
NANO_FFI_CALL(nano_ffi_owned_migration_records);
NANO_FFI_CALL(nano_ffi_owned_file_record);
NANO_FFI_CALL(nano_ffi_owned_file_records);
NANO_FFI_CALL(nano_ffi_owned_record_files);
NANO_FFI_CALL(nano_ffi_owned_forget_file);
NANO_FFI_CALL(nano_ffi_owned_owns_text);
NANO_FFI_CALL(nano_ffi_owned_sha256_hex);

// NanoAppFiles.cpp, and those of prefs for NanoBiosUtil.cpp too
NANO_FFI_CALL(nano_ffi_app_canon);
NANO_FFI_CALL(nano_ffi_app_on_share);
NANO_FFI_CALL(nano_ffi_app_lexical);
NANO_FFI_CALL(nano_ffi_app_too_broad);
NANO_FFI_CALL(nano_ffi_app_source_root);
NANO_FFI_CALL(nano_ffi_app_volume_of);
NANO_FFI_CALL(nano_ffi_app_same_volume);
NANO_FFI_CALL(nano_ffi_app_card_place);
NANO_FFI_CALL(nano_ffi_app_is_private_folder);
NANO_FFI_CALL(nano_ffi_app_azahar_move_parts);
NANO_FFI_CALL(nano_ffi_app_game_extensions);
NANO_FFI_CALL(nano_ffi_app_seedless_saves_only);
NANO_FFI_CALL(nano_ffi_app_ppsspp_memstick_at);
NANO_FFI_CALL(nano_ffi_app_flycast_home_at);
NANO_FFI_CALL(nano_ffi_prefs_string);
NANO_FFI_CALL(nano_ffi_prefs_set_string);
NANO_FFI_CALL(nano_ffi_prefs_remove_string);
NANO_FFI_CALL(nano_ffi_prefs_int);
NANO_FFI_CALL(nano_ffi_prefs_set_int);
NANO_FFI_CALL(nano_ffi_prefs_bool);
NANO_FFI_CALL(nano_ffi_prefs_set_bool);
NANO_FFI_CALL(nano_ffi_prefs_remove_bool);
NANO_FFI_CALL(nano_ffi_app_file_uri);
NANO_FFI_CALL(nano_ffi_app_uri_decode);
NANO_FFI_CALL(nano_ffi_app_trim_dir);
NANO_FFI_CALL(nano_ffi_app_ini_key);
NANO_FFI_CALL(nano_ffi_app_flycast_home);
NANO_FFI_CALL(nano_ffi_app_mupen_data_dir);
NANO_FFI_CALL(nano_ffi_app_armsx2_system_dir);
NANO_FFI_CALL(nano_ffi_app_ppsspp_memstick);
NANO_FFI_CALL(nano_ffi_app_vita3k_pref_path);
NANO_FFI_CALL(nano_ffi_app_vita3k_set_pref_path);
NANO_FFI_CALL(nano_ffi_app_scummvm_save_path);
NANO_FFI_CALL(nano_ffi_app_scummvm_set_save_path);
NANO_FFI_CALL(nano_ffi_app_azahar_dir);
NANO_FFI_CALL(nano_ffi_app_tree_uri);
NANO_FFI_CALL(nano_ffi_app_seedless_save_dir);
NANO_FFI_CALL(nano_ffi_app_flycast_rewrite);
NANO_FFI_CALL(nano_ffi_app_armsx2_rewrite_json);
NANO_FFI_CALL(nano_ffi_app_armsx2_rewrite_ini);

// NanoBiosUtil.cpp
NANO_FFI_CALL(nano_ffi_bios_lower);
NANO_FFI_CALL(nano_ffi_bios_base_name);
NANO_FFI_CALL(nano_ffi_bios_dir_name);
NANO_FFI_CALL(nano_ffi_bios_exists);
NANO_FFI_CALL(nano_ffi_bios_is_dir);
NANO_FFI_CALL(nano_ffi_bios_app_view);
NANO_FFI_CALL(nano_ffi_bios_raw_view);
NANO_FFI_CALL(nano_ffi_bios_canonical);
NANO_FFI_CALL(nano_ffi_bios_is_inside);
NANO_FFI_CALL(nano_ffi_bios_is_safe);
NANO_FFI_CALL(nano_ffi_bios_is_in_system);
NANO_FFI_CALL(nano_ffi_bios_part_after);
NANO_FFI_CALL(nano_ffi_bios_round_up);
NANO_FFI_CALL(nano_ffi_bios_admit);
NANO_FFI_CALL(nano_ffi_bios_is_card_move_folder);
NANO_FFI_CALL(nano_ffi_bios_through_move_links);
NANO_FFI_CALL(nano_ffi_bios_owner_for);
NANO_FFI_CALL(nano_ffi_bios_set_plain_roots);
NANO_FFI_CALL(nano_ffi_bios_packages);
NANO_FFI_CALL(nano_ffi_bios_open_dir);
NANO_FFI_CALL(nano_ffi_bios_make_dir);
NANO_FFI_CALL(nano_ffi_bios_remove);
NANO_FFI_CALL(nano_ffi_bios_copy_new);
NANO_FFI_CALL(nano_ffi_bios_write_new);
NANO_FFI_CALL(nano_ffi_ini_main_get);
NANO_FFI_CALL(nano_ffi_ini_main_set);
NANO_FFI_CALL(nano_ffi_ini_plain_get);
NANO_FFI_CALL(nano_ffi_ini_plain_set);
NANO_FFI_CALL(nano_ffi_app_file_owner);
NANO_FFI_CALL(nano_ffi_app_file_read);
NANO_FFI_CALL(nano_ffi_app_file_read_prefs);
NANO_FFI_CALL(nano_ffi_app_file_is_backup_there);
NANO_FFI_CALL(nano_ffi_app_file_write);
NANO_FFI_CALL(nano_ffi_app_file_move_if_free);

// NanoDigest.h
NANO_FFI_NEW(nano_ffi_digest);
NANO_FFI_CALL(nano_ffi_digest_update);
NANO_FFI_CALL(nano_ffi_digest_finish);
NANO_FFI_DROP(nano_ffi_digest_free);
NANO_FFI_CALL(nano_ffi_digest_hex);
NANO_FFI_CALL(nano_ffi_digest_md5_hex);

// NanoLibraryFile.h and NanoLibraryRead.h
NANO_FFI_CALL(nano_ffi_library_stamp);
NANO_FFI_CALL(nano_ffi_library_write);
NANO_FFI_NEW(nano_ffi_library_read);
NANO_FFI_CALL(nano_ffi_library_read_scan_started);
NANO_FFI_CALL(nano_ffi_library_read_result_in);
NANO_FFI_CALL(nano_ffi_library_read_look_due);
NANO_FFI_DROP(nano_ffi_library_read_free);
// NanoEsdeArt.h
NANO_FFI_NEW(nano_ffi_esde_art_use);
NANO_FFI_CALL(nano_ffi_esde_art_use_made);
NANO_FFI_CALL(nano_ffi_esde_art_use_drawn);
NANO_FFI_CALL(nano_ffi_esde_art_use_forget);
NANO_FFI_CALL(nano_ffi_esde_art_use_clear);
NANO_FFI_CALL(nano_ffi_esde_art_use_frame);
NANO_FFI_CALL(nano_ffi_esde_art_use_over);
NANO_FFI_CALL(nano_ffi_esde_art_use_size);
NANO_FFI_DROP(nano_ffi_esde_art_use_free);
NANO_FFI_CALL(nano_ffi_esde_art_resting_scale);
NANO_FFI_CALL(nano_ffi_esde_art_fit);
NANO_FFI_CALL(nano_ffi_esde_art_stands_in_better);

// NanoEsdeFiles.h
NANO_FFI_CALL(nano_ffi_esde_file_readable);
NANO_FFI_CALL(nano_ffi_esde_file_read);
NANO_FFI_CALL(nano_ffi_esde_folder_holds);
NANO_FFI_CALL(nano_ffi_esde_is_game_path);
NANO_FFI_NEW(nano_ffi_esde_folder_names);
NANO_FFI_CALL(nano_ffi_esde_folder_names_has);
NANO_FFI_DROP(nano_ffi_esde_folder_names_free);

// NanoEsdePlatforms.h
NANO_FFI_CALL(nano_ffi_esde_platforms_append);
NANO_FFI_CALL(nano_ffi_esde_platforms_step);

// NanoEsdeSystemName.h and .cpp
NANO_FFI_CALL(nano_ffi_esde_system_known);
NANO_FFI_CALL(nano_ffi_esde_system_full_name);
NANO_FFI_CALL(nano_ffi_esde_system_second_of);
NANO_FFI_CALL(nano_ffi_esde_system_canonical);
NANO_FFI_CALL(nano_ffi_esde_system_platform);
NANO_FFI_CALL(nano_ffi_esde_system_played);
NANO_FFI_CALL(nano_ffi_esde_system_in_theme);
NANO_FFI_CALL(nano_ffi_esde_system_art);
NANO_FFI_CALL(nano_ffi_esde_system_catalog_alias);
NANO_FFI_CALL(nano_ffi_esde_system_is_catalog_platform);
NANO_FFI_CALL(nano_ffi_esde_system_commands);
NANO_FFI_CALL(nano_ffi_esde_system_definition);
NANO_FFI_CALL(nano_ffi_esde_system_emulator_key);
NANO_FFI_CALL(nano_ffi_esde_system_label_for_key);
NANO_FFI_CALL(nano_ffi_esde_system_default_label);
NANO_FFI_CALL(nano_ffi_esde_system_keys_for_label);
NANO_FFI_CALL(nano_ffi_esde_gamelists_in_order);
NANO_FFI_CALL(nano_ffi_esde_path_in_gamelist);

// NanoEsdeTheme.cpp
NANO_FFI_CALL(nano_ffi_esde_theme_load);
NANO_FFI_CALL(nano_ffi_esde_theme_capabilities);
NANO_FFI_CALL(nano_ffi_esde_theme_variant_for_media);

// NanoEsdeThemeDownload.h
NANO_FFI_CALL(nano_ffi_esde_download_zip_urls);
NANO_FFI_CALL(nano_ffi_esde_download_find_theme);
NANO_FFI_CALL(nano_ffi_esde_download_read_list);
NANO_FFI_CALL(nano_ffi_esde_download_installed);
NANO_FFI_CALL(nano_ffi_esde_download_staging);
NANO_FFI_CALL(nano_ffi_esde_download_list_file);
NANO_FFI_CALL(nano_ffi_esde_download_fetch);
NANO_FFI_CALL(nano_ffi_esde_download_install);
// NanoAviFile.cpp
NANO_FFI_NEW(nano_ffi_avi_new);
NANO_FFI_DROP(nano_ffi_avi_free);
NANO_FFI_CALL(nano_ffi_avi_open);
NANO_FFI_CALL(nano_ffi_avi_samples);
NANO_FFI_FILL(nano_ffi_avi_read);
NANO_FFI_CALL(nano_ffi_avi_seek_place);
NANO_FFI_CALL(nano_ffi_avi_audio_place);
NANO_FFI_CALL(nano_ffi_avi_sound_start);
NANO_FFI_CALL(nano_ffi_avi_sound_seconds);
NANO_FFI_CALL(nano_ffi_avi_video_csd);
NANO_FFI_CALL(nano_ffi_avi_lead_time);
NANO_FFI_FILL(nano_ffi_avi_pcm_to_16);
NANO_FFI_CALL(nano_ffi_avi_place_gaps);

// NanoTsRead.h
NANO_FFI_CALL(nano_ffi_ts_clock_seek);
NANO_FFI_CALL(nano_ffi_ts_clock_at);
NANO_FFI_CALL(nano_ffi_ts_clock_next);
NANO_FFI_CALL(nano_ffi_ts_sound_start);
NANO_FFI_CALL(nano_ffi_ts_sound_next);
NANO_FFI_CALL(nano_ffi_ts_sound_silence);
NANO_FFI_CALL(nano_ffi_ts_sound_played);
NANO_FFI_NEW(nano_ffi_ts_pieces_new);
NANO_FFI_DROP(nano_ffi_ts_pieces_free);
NANO_FFI_CALL(nano_ffi_ts_pieces_feed);
NANO_FFI_CALL(nano_ffi_ts_pieces_end);
NANO_FFI_CALL(nano_ffi_ts_pieces_bytes);
NANO_FFI_CALL(nano_ffi_ts_section_feed);
NANO_FFI_CALL(nano_ffi_ts_section_intact);
NANO_FFI_CALL(nano_ffi_ts_program);
NANO_FFI_CALL(nano_ffi_ts_follow_tracks);
NANO_FFI_NEW(nano_ffi_ts_tables_new);
NANO_FFI_DROP(nano_ffi_ts_tables_free);
NANO_FFI_CALL(nano_ffi_ts_tables_feed);
NANO_FFI_CALL(nano_ffi_ts_without_ca);
NANO_FFI_CALL(nano_ffi_ts_find_marked_with);
NANO_FFI_CALL(nano_ffi_ts_read_cleaned_with);
NANO_FFI_CALL(nano_ffi_ts_map_add);
NANO_FFI_CALL(nano_ffi_ts_map_finish);
NANO_FFI_CALL(nano_ffi_ts_map_find);
NANO_FFI_CALL(nano_ffi_ts_sps_size);

// NanoTsDescramble.cpp
NANO_FFI_CALL(nano_ffi_ts_find_marked);
NANO_FFI_NEW(nano_ffi_ts_cleaned_new);
NANO_FFI_DROP(nano_ffi_ts_cleaned_free);
NANO_FFI_CALL(nano_ffi_ts_cleaned_is_open);
NANO_FFI_FILL(nano_ffi_ts_cleaned_read);

// NanoCea608.cpp
NANO_FFI_NEW(nano_ffi_cea608_new);
NANO_FFI_DROP(nano_ffi_cea608_free);
NANO_FFI_CALL(nano_ffi_cea608_feed);
NANO_FFI_CALL(nano_ffi_cea608_cues);

// NanoDvbSub.cpp
NANO_FFI_CALL(nano_ffi_dvb_probe);
NANO_FFI_NEW(nano_ffi_dvb_new);
NANO_FFI_DROP(nano_ffi_dvb_free);
NANO_FFI_CALL(nano_ffi_dvb_take);
NANO_FFI_FILL(nano_ffi_dvb_paint);

// NanoMkvText.h
NANO_FFI_CALL(nano_ffi_mkv_kind);
NANO_FFI_CALL(nano_ffi_mkv_packing);
NANO_FFI_CALL(nano_ffi_mkv_unpack);
NANO_FFI_CALL(nano_ffi_mkv_cue);
NANO_FFI_CALL(nano_ffi_mkv_vtt_text);

// NanoVidContainer.h
NANO_FFI_FILL(nano_ffi_vid_read_at);
NANO_FFI_CALL(nano_ffi_vid_box_at);
NANO_FFI_CALL(nano_ffi_vid_boxes);
NANO_FFI_CALL(nano_ffi_vid_table_entries);
NANO_FFI_CALL(nano_ffi_vid_sample_offsets);
NANO_FFI_CALL(nano_ffi_vid_ticks_to_ns);
NANO_FFI_CALL(nano_ffi_vid_cut_cue_text);
NANO_FFI_CALL(nano_ffi_vid_starts_number);
NANO_FFI_CALL(nano_ffi_vid_style_int);
NANO_FFI_CALL(nano_ffi_vid_style_float);

// NanoHttpAddress.h
NANO_FFI_CALL(nano_ffi_http_scheme_length);
NANO_FFI_CALL(nano_ffi_http_repair);

// NanoLogUrl.h
NANO_FFI_CALL(nano_ffi_log_url);

// NanoM3u.h
NANO_FFI_CALL(nano_ffi_m3u_clean_path);
NANO_FFI_CALL(nano_ffi_m3u_storage_of);
NANO_FFI_NEW(nano_ffi_m3u_new);
NANO_FFI_DROP(nano_ffi_m3u_free);
NANO_FFI_CALL(nano_ffi_m3u_entries);
NANO_FFI_CALL(nano_ffi_m3u_apply);
NANO_FFI_CALL(nano_ffi_m3u_apply_all);
NANO_FFI_CALL(nano_ffi_m3u_text);
NANO_FFI_CALL(nano_ffi_m3u_lay_over);
NANO_FFI_CALL(nano_ffi_m3u_merge_scan);
NANO_FFI_CALL(nano_ffi_m3u_in_card_folder);
NANO_FFI_CALL(nano_ffi_m3u_file_name_for);
NANO_FFI_CALL(nano_ffi_m3u_same_file_name);
NANO_FFI_CALL(nano_ffi_m3u_names_in_folder);

// NanoM3uFile.h
NANO_FFI_CALL(nano_ffi_m3u_read_file);
NANO_FFI_CALL(nano_ffi_m3u_mode_without);
NANO_FFI_CALL(nano_ffi_m3u_is_mounted);
NANO_FFI_CALL(nano_ffi_m3u_write_edits);
NANO_FFI_CALL(nano_ffi_m3u_remove_file);

// NanoStreamList.h
NANO_FFI_CALL(nano_ffi_streams_trimmed);
NANO_FFI_CALL(nano_ffi_streams_shortened);
NANO_FFI_CALL(nano_ffi_streams_address);
NANO_FFI_CALL(nano_ffi_streams_on_site);
NANO_FFI_CALL(nano_ffi_streams_is_video_page);
NANO_FFI_CALL(nano_ffi_streams_is_due);
NANO_FFI_CALL(nano_ffi_streams_attribute);
NANO_FFI_CALL(nano_ffi_streams_name_of);
NANO_FFI_CALL(nano_ffi_streams_lead);
NANO_FFI_CALL(nano_ffi_streams_parse);
NANO_FFI_CALL(nano_ffi_streams_read_list);
NANO_FFI_CALL(nano_ffi_streams_read_marker);
NANO_FFI_CALL(nano_ffi_streams_address_of);
NANO_FFI_CALL(nano_ffi_streams_address_to_ask);
NANO_FFI_CALL(nano_ffi_streams_save_address);
NANO_FFI_CALL(nano_ffi_streams_row_text);
NANO_FFI_CALL(nano_ffi_streams_refresh);
NANO_FFI_CALL(nano_ffi_streams_place_of);

// NanoMediaFetch.h
NANO_FFI_CALL(nano_ffi_fetch_resolve);
NANO_FFI_CALL(nano_ffi_fetch_ending);
NANO_FFI_CALL(nano_ffi_fetch_beginning);
NANO_FFI_CALL(nano_ffi_fetch_is_hls);
NANO_FFI_CALL(nano_ffi_fetch_is_master);
NANO_FFI_CALL(nano_ffi_fetch_is_text);
NANO_FFI_CALL(nano_ffi_fetch_icy_refuses);
NANO_FFI_CALL(nano_ffi_fetch_station_pointers);
NANO_FFI_CALL(nano_ffi_fetch_attribute);
NANO_FFI_CALL(nano_ffi_fetch_lowest_variant);
NANO_FFI_CALL(nano_ffi_fetch_audio_rendition);
NANO_FFI_CALL(nano_ffi_fetch_byte_range);
NANO_FFI_CALL(nano_ffi_fetch_media_playlist);
NANO_FFI_CALL(nano_ffi_fetch_first_segment);
NANO_FFI_CALL(nano_ffi_fetch_resync);
NANO_FFI_CALL(nano_ffi_fetch_takes_over);
NANO_FFI_CALL(nano_ffi_fetch_index_behind_film);
NANO_FFI_CALL(nano_ffi_fetch_sniff);
NANO_FFI_CALL(nano_ffi_fetch_ask_station);
NANO_FFI_CALL(nano_ffi_fetch_is_list_head);
NANO_FFI_CALL(nano_ffi_fetch_is_list_file);

// NanoHls.cpp
NANO_FFI_NEW(nano_ffi_hls_new);
NANO_FFI_DROP(nano_ffi_hls_free);
NANO_FFI_CALL(nano_ffi_hls_start);
NANO_FFI_FILL(nano_ffi_hls_fetch);
NANO_FFI_FILL(nano_ffi_hls_write);
NANO_FFI_FILL(nano_ffi_hls_read);
NANO_FFI_FILL(nano_ffi_hls_produced);
NANO_FFI_FILL(nano_ffi_hls_state);
// NanoBidi.cpp
NANO_FFI_CALL(nano_ffi_bidi_is_rtl);
NANO_FFI_CALL(nano_ffi_bidi_has_rtl);
NANO_FFI_CALL(nano_ffi_bidi_ltr);
NANO_FFI_CALL(nano_ffi_bidi_visual);

// NanoTextWrap.cpp
NANO_FFI_CALL(nano_ffi_wrap_text);
NANO_FFI_CALL(nano_ffi_wrap_cut);
NANO_FFI_CALL(nano_ffi_wrap_classes);

// NanoUtf8Case.cpp
NANO_FFI_CALL(nano_ffi_case_upper);
NANO_FFI_CALL(nano_ffi_case_lower);
NANO_FFI_CALL(nano_ffi_case_convert);

// NanoI18n.cpp
NANO_FFI_CALL(nano_ffi_i18n_is_code);
NANO_FFI_CALL(nano_ffi_i18n_read_file);
NANO_FFI_CALL(nano_ffi_i18n_read);
NANO_FFI_CALL(nano_ffi_i18n_parse);
NANO_FFI_CALL(nano_ffi_i18n_format_safe);

// NanoLocaleCode.h
NANO_FFI_CALL(nano_ffi_locale_subtags);
NANO_FFI_CALL(nano_ffi_locale_region);
NANO_FFI_CALL(nano_ffi_locale_code);
NANO_FFI_CALL(nano_ffi_locale_names_choice);
NANO_FFI_CALL(nano_ffi_locale_list);
NANO_FFI_CALL(nano_ffi_locale_theme);

// NanoFontIndex.cpp
NANO_FFI_CALL(nano_ffi_font_index_parse);
NANO_FFI_CALL(nano_ffi_font_index_make);
NANO_FFI_CALL(nano_ffi_font_index_runs);
NANO_FFI_CALL(nano_ffi_font_joined);
NANO_FFI_CALL(nano_ffi_font_crc32);

// NanoFontStore.h
NANO_FFI_CALL(nano_ffi_font_part_ranges);
NANO_FFI_CALL(nano_ffi_font_part_head);

// NanoFontStream.cpp
NANO_FFI_CALL(nano_ffi_font_layout);
NANO_FFI_CALL(nano_ffi_font_keep_ranges);

// NanoFontQueue.h
NANO_FFI_NEW(nano_ffi_font_queue_new);
NANO_FFI_CALL(nano_ffi_font_queue_ask);
NANO_FFI_CALL(nano_ffi_font_queue_take);
NANO_FFI_CALL(nano_ffi_font_queue_done);
NANO_FFI_CALL(nano_ffi_font_queue_next_try);
NANO_FFI_CALL(nano_ffi_font_queue_refuse_ahead);
NANO_FFI_CALL(nano_ffi_font_queue_waiting);
NANO_FFI_DROP(nano_ffi_font_queue_free);
NANO_FFI_CALL(nano_ffi_font_to_let_go);

}  // extern "C"

static_assert(sizeof(std::atomic<bool>) == 1, "Rust has it as an AtomicBool");

namespace android {
namespace nanoffi {

// What each main logs once at its start, so that a device's log says which Rust it runs.
inline std::string version() {
    char text[96] = {};
    nano_ffi_version(text, sizeof(text));
    return text;
}

}  // namespace nanoffi
}  // namespace android
