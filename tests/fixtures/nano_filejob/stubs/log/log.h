// Android's log, for building Nano's copy engine (NanoFileJob.cpp) and its helpers on the host: to
// stderr.
#pragma once

#include <cstdio>

#define ALOGD(...) ((void)0)
#define ALOGI(...) (fprintf(stderr, "I: " __VA_ARGS__), fputc('\n', stderr))
#define ALOGW(...) (fprintf(stderr, "W: " __VA_ARGS__), fputc('\n', stderr))
#define ALOGE(...) (fprintf(stderr, "E: " __VA_ARGS__), fputc('\n', stderr))
