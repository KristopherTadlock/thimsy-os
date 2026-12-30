// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/DeviceMapper.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/dm-ioctl.h>
#include <stddef.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef DM_SECURE_DATA_FLAG
#define DM_SECURE_DATA_FLAG (1 << 15)
#endif
#ifndef DM_DEFERRED_REMOVE
#define DM_DEFERRED_REMOVE (1 << 17)
#endif

namespace thimsy {
namespace session {

DeviceMapper::~DeviceMapper() {
    if (fd_ >= 0) close(fd_);
}

struct dm_ioctl* DeviceMapper::head(std::vector<char>* b) { return reinterpret_cast<struct dm_ioctl*>(b->data()); }

std::vector<char> DeviceMapper::header(const std::string& name) {
    std::vector<char> b(sizeof(struct dm_ioctl), 0);
    struct dm_ioctl* h = head(&b);
    h->version[0] = DM_VERSION_MAJOR;   // the oldest interface: nothing newer is needed
    h->data_start = sizeof(struct dm_ioctl);
    strncpy(h->name, name.c_str(), sizeof h->name - 1);
    return b;
}

int DeviceMapper::control(unsigned long request, std::vector<char>* b) {
    if (fd_ < 0) fd_ = open("/dev/mapper/control", O_RDWR | O_CLOEXEC);
    if (fd_ < 0) return ENXIO;   // no device mapper, so no device either
    head(b)->data_size = static_cast<__u32>(b->size());
    return ioctl(fd_, request, b->data()) == 0 ? 0 : errno;
}

int DeviceMapper::create(const std::string& name, bool readOnly) {
    std::vector<char> b = header(name);
    if (readOnly) head(&b)->flags |= DM_READONLY_FLAG;
    return control(DM_DEV_CREATE, &b);
}

int DeviceMapper::load(const std::string& name, const std::vector<DmTarget>& table, bool readOnly, bool secret) {
    std::vector<char> b = header(name);
    for (const DmTarget& t : table) {
        struct dm_target_spec spec;
        memset(&spec, 0, sizeof spec);
        spec.sector_start = t.start;
        spec.length = t.length;
        strncpy(spec.target_type, t.type.c_str(), sizeof spec.target_type - 1);
        const size_t params = (t.params.size() + 1 + 7) / 8 * 8;
        spec.next = static_cast<__u32>(sizeof spec + params);
        const char* raw = reinterpret_cast<const char*>(&spec);
        b.insert(b.end(), raw, raw + sizeof spec);
        b.insert(b.end(), t.params.begin(), t.params.end());
        b.resize(b.size() + params - t.params.size(), 0);
    }
    head(&b)->target_count = static_cast<__u32>(table.size());
    if (readOnly) head(&b)->flags |= DM_READONLY_FLAG;
    if (secret) head(&b)->flags |= DM_SECURE_DATA_FLAG;
    return control(DM_TABLE_LOAD, &b);
}

int DeviceMapper::resume(const std::string& name) {
    std::vector<char> b = header(name);
    head(&b)->flags |= DM_SKIP_LOCKFS_FLAG;
    return control(DM_DEV_SUSPEND, &b);
}

int DeviceMapper::clear(const std::string& name) {
    std::vector<char> b = header(name);
    return control(DM_TABLE_CLEAR, &b);
}

int DeviceMapper::remove(const std::string& name, bool deferred) {
    std::vector<char> b = header(name);
    if (deferred) head(&b)->flags |= DM_DEFERRED_REMOVE;
    return control(DM_DEV_REMOVE, &b);
}

int DeviceMapper::table(const std::string& name, DmInfo* info) { return ask(name, DM_STATUS_TABLE_FLAG, info); }
int DeviceMapper::status(const std::string& name, DmInfo* info) { return ask(name, DM_NOFLUSH_FLAG, info); }

int DeviceMapper::ask(const std::string& name, uint32_t flags, DmInfo* info) {
    std::vector<char> b = header(name);
    b.resize(16384, 0);
    head(&b)->flags |= flags;
    const int e = control(DM_TABLE_STATUS, &b);
    if (e != 0) return e;
    const struct dm_ioctl* h = head(&b);
    const dev_t dev = static_cast<dev_t>(h->dev);
    info->major = major(dev);
    info->minor = minor(dev);
    info->loaded = (h->flags & DM_INACTIVE_PRESENT_FLAG) != 0;
    info->table.clear();
    size_t at = h->data_start;
    for (__u32 i = 0; i < h->target_count && at + sizeof(struct dm_target_spec) < b.size(); ++i) {
        struct dm_target_spec spec;
        memcpy(&spec, b.data() + at, sizeof spec);
        DmTarget t;
        t.start = spec.sector_start;
        t.length = spec.length;
        t.type.assign(spec.target_type, strnlen(spec.target_type, sizeof spec.target_type));
        const char* p = b.data() + at + sizeof spec;
        t.params.assign(p, strnlen(p, b.size() - at - sizeof spec));
        info->table.push_back(t);
        at = h->data_start + spec.next;
    }
    return 0;
}

int DeviceMapper::list(std::vector<std::string>* names) {
    names->clear();
    std::vector<char> b = header("");
    b.resize(65536, 0);
    const int e = control(DM_LIST_DEVICES, &b);
    if (e != 0) return e;
    if (head(&b)->flags & DM_BUFFER_FULL_FLAG) return ENOSPC;
    size_t at = head(&b)->data_start;
    while (at + sizeof(struct dm_name_list) < b.size()) {
        struct dm_name_list n;
        memcpy(&n, b.data() + at, sizeof n);
        if (n.dev == 0) break;   // no device at all
        const char* name = b.data() + at + offsetof(struct dm_name_list, name);
        names->push_back(std::string(name, strnlen(name, b.size() - at - offsetof(struct dm_name_list, name))));
        if (n.next == 0) break;
        at += n.next;
    }
    return 0;
}

}  // namespace session
}  // namespace thimsy
