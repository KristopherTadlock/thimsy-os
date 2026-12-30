// NanoTsDescramble - shared MPEG-TS descramble data source. See NanoTsDescramble.h.
#include "NanoTsDescramble.h"

#include <cstdint>
#include <optional>
#include <utility>

namespace android {
namespace {
// The data source's userdata: nanots::readCleaned() over a descriptor of its own. The extractor reads from
// its own threads.
struct TsPatch {
    nanoffi::Object file;
    off64_t size;
};

ssize_t tsReadAt(void* u, off64_t offset, void* buffer, size_t size) {
    return (ssize_t)static_cast<const TsPatch*>(u)->file.fill(nano_ffi_ts_cleaned_read, buffer, size, offset);
}
ssize_t tsGetSize(void* u) { return (ssize_t)((TsPatch*)u)->size; }
void    tsCloseCb(void* /*u*/) {}   // the file is closed in tsFreeDataSource after the source is deleted
}  // namespace

bool tsNeedsDescramble(int fd, nanots::MarkedProgram& out, bool longLook) {
    auto program = nanoffi::call<std::optional<nanots::MarkedProgram>>(nano_ffi_ts_find_marked, fd, longLook);
    if (program) out = std::move(*program);
    return program.has_value();
}

AMediaDataSource* tsMakeDataSource(int fd, off64_t size, const nanots::MarkedProgram& program,
                                   void** outUserdata, bool stripAudio) {
    nanoffi::Object file(nano_ffi_ts_cleaned_new, nano_ffi_ts_cleaned_free, nullptr, fd, size, program, stripAudio);
    if (!file.call<bool>(nano_ffi_ts_cleaned_is_open)) return nullptr;
    AMediaDataSource* ds = AMediaDataSource_new();
    if (!ds) return nullptr;
    TsPatch* t = new TsPatch{std::move(file), size};
    AMediaDataSource_setUserdata(ds, t);
    AMediaDataSource_setReadAt(ds, tsReadAt);
    AMediaDataSource_setGetSize(ds, tsGetSize);
    AMediaDataSource_setClose(ds, tsCloseCb);
    *outUserdata = t;
    return ds;
}

void tsFreeDataSource(AMediaDataSource* ds, void* userdata) {
    if (ds) AMediaDataSource_delete(ds);
    delete static_cast<TsPatch*>(userdata);
}

} // namespace android
