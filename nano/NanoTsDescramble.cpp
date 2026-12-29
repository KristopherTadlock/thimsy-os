// NanoTsDescramble - shared MPEG-TS descramble data source. See NanoTsDescramble.h.
#include "NanoTsDescramble.h"

#include <sys/stat.h>
#include <unistd.h>
#include <cstdint>

namespace android {
namespace {
// The data source's userdata. Nothing in it changes: the extractor reads from its own threads.
struct TsPatch {
    int fd;                         // dup'd
    off64_t size;
    nanots::MarkedProgram program;
    bool stripAudio;
};

ssize_t tsReadAt(void* u, off64_t offset, void* buffer, size_t size) {
    const TsPatch* t = static_cast<const TsPatch*>(u);
    const auto read = [t](uint8_t* to, size_t bytes, int64_t at) { return pread64(t->fd, to, bytes, (off64_t)at); };
    return (ssize_t)nanots::readCleaned(read, t->size, t->program, t->stripAudio, offset,
                                        static_cast<uint8_t*>(buffer), size);
}
ssize_t tsGetSize(void* u) { return (ssize_t)((TsPatch*)u)->size; }
void    tsCloseCb(void* /*u*/) {}   // fd is freed in tsFreeDataSource after the source is deleted
}  // namespace

bool tsNeedsDescramble(int fd, nanots::MarkedProgram& out, bool longLook) {
    struct stat st;
    if (fstat(fd, &st) != 0) return false;
    const auto read = [fd](uint8_t* to, size_t bytes, int64_t at) { return pread64(fd, to, bytes, (off64_t)at); };
    return nanots::findMarked(read, (int64_t)st.st_size, longLook, out);
}

AMediaDataSource* tsMakeDataSource(int fd, off64_t size, const nanots::MarkedProgram& program,
                                   void** outUserdata, bool stripAudio) {
    int dfd = dup(fd);
    if (dfd < 0) return nullptr;
    TsPatch* t = new TsPatch{dfd, size, program, stripAudio};
    AMediaDataSource* ds = AMediaDataSource_new();
    if (!ds) { ::close(dfd); delete t; return nullptr; }
    AMediaDataSource_setUserdata(ds, t);
    AMediaDataSource_setReadAt(ds, tsReadAt);
    AMediaDataSource_setGetSize(ds, tsGetSize);
    AMediaDataSource_setClose(ds, tsCloseCb);
    *outUserdata = t;
    return ds;
}

void tsFreeDataSource(AMediaDataSource* ds, void* userdata) {
    if (ds) AMediaDataSource_delete(ds);
    if (userdata) {
        TsPatch* t = (TsPatch*)userdata;
        if (t->fd >= 0) ::close(t->fd);
        delete t;
    }
}

} // namespace android
