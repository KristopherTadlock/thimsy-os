// SPDX-License-Identifier: MIT
//
// Thimsy's stand-in for GoogleTest's gtest/gtest_prod.h (thimsy-ziparchive; docs/linux/DECISIONS.md
// CU-ARCHIVE-2): ziparchive/zip_writer.h names one of its own tests a friend. The definition is
// token for token GoogleTest's, so a program that also includes the real header compiles.

#pragma once

#ifndef FRIEND_TEST
#define FRIEND_TEST(test_case_name, test_name) friend class test_case_name##_##test_name##_Test
#endif
