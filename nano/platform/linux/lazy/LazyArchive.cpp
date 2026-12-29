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

// libarchive's functions that the .cbr reader calls (ArchiveRar.cpp), found at their first use (LazyLib.h).
// Without archive_read_new's reader it calls none of the others.

#include "LazyLib.h"

#ifdef NANO_LAZY_SONAME_ARCHIVE

#include <archive.h>
#include <archive_entry.h>

NANO_LAZY1(archive, archive_entry_filetype, 0)
NANO_LAZY1(archive, archive_entry_hardlink, nullptr)
NANO_LAZY1(archive, archive_entry_is_data_encrypted, 0)
NANO_LAZY1(archive, archive_entry_is_encrypted, 0)
NANO_LAZY1(archive, archive_entry_pathname, nullptr)
NANO_LAZY1(archive, archive_entry_pathname_utf8, nullptr)
NANO_LAZY1(archive, archive_entry_size, 0)
NANO_LAZY1(archive, archive_entry_size_is_set, 0)
NANO_LAZY1(archive, archive_error_string, nullptr)
NANO_LAZY3(archive, archive_read_data, ARCHIVE_FATAL)
NANO_LAZY1(archive, archive_read_data_skip, ARCHIVE_FATAL)
NANO_LAZY1(archive, archive_read_free, ARCHIVE_FATAL)
NANO_LAZY1(archive, archive_read_has_encrypted_entries, 0)
NANO_LAZY0(archive, archive_read_new, nullptr)
NANO_LAZY2(archive, archive_read_next_header, ARCHIVE_FATAL)
NANO_LAZY3(archive, archive_read_open_filename, ARCHIVE_FATAL)
NANO_LAZY1(archive, archive_read_support_format_rar, ARCHIVE_FATAL)
NANO_LAZY1(archive, archive_read_support_format_rar5, ARCHIVE_FATAL)

#endif
