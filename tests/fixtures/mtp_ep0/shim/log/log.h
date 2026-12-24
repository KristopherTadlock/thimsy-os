// Host shim.
#pragma once
#include <stdio.h>
#define ALOGE(...) (fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))
#define ALOGW(...) (fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))
#define ALOGI(...) (fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))
#define ALOGD(...) (fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))
#define ALOGV(...) ((void)0)
