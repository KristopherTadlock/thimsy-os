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

#define FUSE_USE_VERSION 31

#include "FuseGlue.h"

#include <errno.h>
#include <fuse.h>
#include <stdio.h>
#include <string.h>
#include <sys/statvfs.h>

#include <string>
#include <vector>

namespace thimsysharefs {

namespace {

FsCore* core() {
    return static_cast<FsCore*>(fuse_get_context()->private_data);
}

// libfuse has no path (NULL) for a call on an open file that has been removed: the handle says which.
std::string nameOf(const char* path) {
    return path != nullptr ? std::string(path) : std::string();
}

void* opInit(struct fuse_conn_info*, struct fuse_config* cfg) {
    // The kernel keeps attributes and names for 5 s (FsCore's own cache keeps them 10 s), and a name
    // that is not there for 1 s. The page cache stays while a file's size and time are unchanged.
    cfg->use_ino = 0;
    cfg->entry_timeout = 5.0;
    cfg->attr_timeout = 5.0;
    cfg->negative_timeout = 1.0;
    cfg->hard_remove = 1;   // no .fuse_hidden files: an unlinked open file is the client's to keep
    cfg->kernel_cache = 0;
    cfg->auto_cache = 1;
    return fuse_get_context()->private_data;
}

int opGetattr(const char* path, struct stat* st, struct fuse_file_info* fi) {
    return core()->getattr(nameOf(path), fi != nullptr ? fi->fh : 0, st);
}

int opReaddir(const char* path, void* buf, fuse_fill_dir_t filler, off_t, struct fuse_file_info*,
              enum fuse_readdir_flags) {
    std::vector<Entry> entries;
    const int r = core()->readdir(path, &entries);
    if (r != 0) return r;
    const enum fuse_fill_dir_flags none = static_cast<enum fuse_fill_dir_flags>(0);
    filler(buf, ".", nullptr, 0, none);
    filler(buf, "..", nullptr, 0, none);
    for (const Entry& e : entries) {
        struct stat st;
        core()->fillStat(e, &st);
        if (filler(buf, e.name.c_str(), &st, 0, FUSE_FILL_DIR_PLUS) != 0) break;
    }
    return 0;
}

int opOpen(const char* path, struct fuse_file_info* fi) {
    uint64_t fh = 0;
    const int r = core()->open(path, fi->flags, &fh);
    if (r == 0) fi->fh = fh;
    return r;
}

int opCreate(const char* path, mode_t, struct fuse_file_info* fi) {
    uint64_t fh = 0;
    const int r = core()->create(path, &fh);
    if (r == 0) fi->fh = fh;
    return r;
}

int opRead(const char*, char* buf, size_t size, off_t off, struct fuse_file_info* fi) {
    if (off < 0) return -EINVAL;
    return core()->read(fi->fh, buf, size, static_cast<uint64_t>(off));
}

int opWrite(const char*, const char* buf, size_t size, off_t off, struct fuse_file_info* fi) {
    if (off < 0) return -EINVAL;
    return core()->write(fi->fh, buf, size, static_cast<uint64_t>(off));
}

int opTruncate(const char* path, off_t size, struct fuse_file_info* fi) {
    if (size < 0) return -EINVAL;
    return core()->truncate(nameOf(path), static_cast<uint64_t>(size), fi != nullptr ? fi->fh : 0);
}

int opFlush(const char*, struct fuse_file_info* fi) {
    return core()->flush(fi->fh);
}

int opFsync(const char*, int, struct fuse_file_info* fi) {
    return core()->flush(fi->fh);
}

int opRelease(const char*, struct fuse_file_info* fi) {
    return core()->release(fi->fh);
}

int opMkdir(const char* path, mode_t) {
    return core()->mkdir(path);
}

int opUnlink(const char* path) {
    return core()->unlink(path);
}

int opRmdir(const char* path) {
    return core()->rmdir(path);
}

int opRename(const char* from, const char* to, unsigned int flags) {
    return core()->rename(from, to, flags);
}

// The servers keep no modes, owners or times the client could set: accepted, changing nothing.
int opChmod(const char*, mode_t, struct fuse_file_info*) {
    return 0;
}

int opChown(const char*, uid_t, gid_t, struct fuse_file_info*) {
    return 0;
}

int opUtimens(const char*, const struct timespec*, struct fuse_file_info*) {
    return 0;
}

int opStatfs(const char*, struct statvfs* st) {
    uint64_t total = 0;
    uint64_t available = 0;
    const int r = core()->statfs(&total, &available);
    if (r != 0) return r;
    memset(st, 0, sizeof *st);
    st->f_bsize = 4096;
    st->f_frsize = 4096;
    st->f_blocks = static_cast<fsblkcnt_t>(total / 4096);
    st->f_bfree = static_cast<fsblkcnt_t>(available / 4096);
    st->f_bavail = static_cast<fsblkcnt_t>(available / 4096);
    st->f_namemax = 255;
    return 0;
}

struct fuse_operations makeOperations() {
    struct fuse_operations ops;
    memset(&ops, 0, sizeof ops);
    ops.init = opInit;
    ops.getattr = opGetattr;
    ops.readdir = opReaddir;
    ops.open = opOpen;
    ops.create = opCreate;
    ops.read = opRead;
    ops.write = opWrite;
    ops.truncate = opTruncate;
    ops.flush = opFlush;
    ops.fsync = opFsync;
    ops.release = opRelease;
    ops.mkdir = opMkdir;
    ops.unlink = opUnlink;
    ops.rmdir = opRmdir;
    ops.rename = opRename;
    ops.chmod = opChmod;
    ops.chown = opChown;
    ops.utimens = opUtimens;
    ops.statfs = opStatfs;
    return ops;
}

}  // namespace

int runFuse(FsCore& fs, int fuseFd) {
    const struct fuse_operations ops = makeOperations();
    struct fuse_args args = FUSE_ARGS_INIT(0, nullptr);
    if (fuse_opt_add_arg(&args, "thimsy-sharefs") != 0) return -ENOMEM;
    struct fuse* f = fuse_new(&args, &ops, sizeof ops, &fs);
    fuse_opt_free_args(&args);
    if (f == nullptr) return -EIO;
    // "/dev/fd/N": libfuse serves the descriptor the session mounted, and mounts nothing itself.
    char mountpoint[32];
    snprintf(mountpoint, sizeof mountpoint, "/dev/fd/%d", fuseFd);
    if (fuse_mount(f, mountpoint) != 0) {
        fuse_destroy(f);
        return -EIO;
    }
    struct fuse_session* se = fuse_get_session(f);
    const bool handlers = fuse_set_signal_handlers(se) == 0;
    const int r = fuse_loop(f);
    if (handlers) fuse_remove_signal_handlers(se);
    fuse_unmount(f);
    fuse_destroy(f);
    return r < 0 ? r : 0;
}

}  // namespace thimsysharefs
