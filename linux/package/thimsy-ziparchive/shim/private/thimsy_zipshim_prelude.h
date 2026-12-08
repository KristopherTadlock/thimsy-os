// SPDX-License-Identifier: MIT
//
// Force-included (-include) into every libziparchive source that build/Makefile compiles
// (thimsy-ziparchive; docs/linux/DECISIONS.md CU-ARCHIVE-2): bionic's branch hints, which glibc does
// not have. Nothing else.

#pragma once

#ifndef __predict_true
#define __predict_true(exp) __builtin_expect((exp) != 0, 1)
#endif
#ifndef __predict_false
#define __predict_false(exp) __builtin_expect((exp) != 0, 0)
#endif
