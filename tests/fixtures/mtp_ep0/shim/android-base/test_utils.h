// Host shim: TemporaryFile.
#pragma once
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
class TemporaryFile {
public:
    TemporaryFile() { strcpy(path, "/tmp/mtpjam-XXXXXX"); fd = mkstemp(path); }
    ~TemporaryFile() { if (fd >= 0) close(fd); unlink(path); }
    int fd;
    char path[64];
};
