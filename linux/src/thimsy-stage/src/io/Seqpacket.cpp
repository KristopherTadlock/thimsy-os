// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/Seqpacket.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace thimsy {
namespace stage {

ssize_t recvPacket(int fd, std::string* text, std::vector<int>* fds) {
    char buf[kMaxPacket];
    union {
        char raw[CMSG_SPACE(sizeof(int) * kMaxFds)];
        struct cmsghdr align;
    } control;
    memset(&control, 0, sizeof control);
    struct iovec iov;
    iov.iov_base = buf;
    iov.iov_len = sizeof buf;
    struct msghdr msg;
    memset(&msg, 0, sizeof msg);
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = control.raw;
    msg.msg_controllen = sizeof control.raw;
    ssize_t n = recvmsg(fd, &msg, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
    if (n < 0) return -1;
    if (fds) fds->clear();
    for (struct cmsghdr* c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
        if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
        const size_t count = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
        const unsigned char* data = CMSG_DATA(c);
        for (size_t i = 0; i < count; ++i) {
            int got;
            memcpy(&got, data + i * sizeof(int), sizeof got);
            if (fds) {
                fds->push_back(got);
            } else {
                ::close(got);
            }
        }
    }
    if (text) text->assign(buf, static_cast<size_t>(n) > sizeof buf ? sizeof buf : static_cast<size_t>(n));
    return n;
}

bool sendPacket(int fd, const std::string& text, const std::vector<int>& fds) {
    struct iovec iov;
    iov.iov_base = const_cast<char*>(text.data());
    iov.iov_len = text.size();
    struct msghdr msg;
    memset(&msg, 0, sizeof msg);
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    union {
        char raw[CMSG_SPACE(sizeof(int) * kMaxFds)];
        struct cmsghdr align;
    } control;
    if (!fds.empty()) {
        if (fds.size() > kMaxFds) {
            errno = EINVAL;
            return false;
        }
        memset(&control, 0, sizeof control);
        msg.msg_control = control.raw;
        msg.msg_controllen = CMSG_SPACE(sizeof(int) * fds.size());
        struct cmsghdr* c = CMSG_FIRSTHDR(&msg);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int) * fds.size());
        memcpy(CMSG_DATA(c), fds.data(), sizeof(int) * fds.size());
    }
    ssize_t n = sendmsg(fd, &msg, MSG_DONTWAIT | MSG_NOSIGNAL);
    return n == static_cast<ssize_t>(text.size());
}

bool peerUid(int fd, uid_t* uid, pid_t* pid) {
    struct ucred cred;
    socklen_t len = sizeof cred;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0 || len != sizeof cred) return false;
    if (uid) *uid = cred.uid;
    if (pid) *pid = cred.pid;
    return true;
}

int listenSeqpacket(const std::string& path, std::string* err) {
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    if (path.empty() || path.size() >= sizeof addr.sun_path) {
        if (err) *err = "socket path too long: " + path;
        return -1;
    }
    memcpy(addr.sun_path, path.data(), path.size());
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        if (err) *err = std::string("socket: ") + strerror(errno);
        return -1;
    }
    struct stat st;
    if (lstat(path.c_str(), &st) == 0 && S_ISSOCK(st.st_mode)) unlink(path.c_str());   // a stale one
    if (bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof addr) != 0) {
        if (err) *err = path + ": bind: " + strerror(errno);
        ::close(fd);
        return -1;
    }
    chmod(path.c_str(), 0660);
    if (listen(fd, 16) != 0) {
        if (err) *err = path + ": listen: " + strerror(errno);
        ::close(fd);
        unlink(path.c_str());
        return -1;
    }
    return fd;
}

int acceptConnection(int listenFd) { return accept4(listenFd, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC); }

}  // namespace stage
}  // namespace thimsy
