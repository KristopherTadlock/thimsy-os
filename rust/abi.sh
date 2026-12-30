#!/usr/bin/env bash
# Holds what the crates declare by hand of C libraries and of the kernel against their own headers: the numbers, and
# where the members of a struct are. A C compiler reads them as assertions; nothing is built or run.
#
#   [CC=...] [PKG_CONFIG=...] rust/abi.sh CRATE...
#
#   nano-sys (zlib, libcrypto, the kernel's and the C library's), thimsy-btagent (libdbus), thimsy-sharefs (libcurl, libfuse3)
#   thimsy-session, thimsy-swap (the kernel's and glibc's headers alone)
#
# tests/run.sh rust runs it with this computer's libraries, the image's build with the image's
# (linux/package/thimsy-rust), which are other versions and, for 64-bit Arm, have other places for some members.
set -euo pipefail

[[ $# -ge 1 ]] || { sed -n '5,8p' "$0" >&2; exit 2; }
here="$(cd "$(dirname "$0")" && pwd)"

# numbers FILE RULE...: the integer constants of FILE. A RULE, "PREFIX=C_PREFIX" or "@TYPE=C_PREFIX", gives those whose
# name begins with PREFIX, or whose type is TYPE, their name in C.
numbers() {
  awk -v rules="${*:2}" '
    /^ *(pub(\([a-z]+\))? )?const [A-Z0-9_]+: [a-zA-Z0-9_]+ = [-!0-9]/ {
      line = $0
      sub(/^ *(pub(\([a-z]+\))? )?const /, "", line); sub(/;.*/, "", line)
      split(line, half, " = "); split(half[1], left, ": ")
      name = left[1]; value = half[2]
      gsub(/_/, "", value); sub(/^!/, "~", value); sub(/^0o/, "0", value)
      n = split(rules, rule, " ")
      for (i = 1; i <= n; i++) {
        split(rule[i], r, "=")
        if (r[1] == "@" left[2]) c = r[2] name
        else if (index(name, r[1]) == 1) c = r[2] substr(name, length(r[1]) + 1)
        else continue
        printf "_Static_assert((long long)(%s) == (long long)(%s), \"%s\");\n", c, value, name
        next
      }
    }' "$1"
}
# members FILE: its lines same_in_c!(RUST, C, MEMBER, PLACE[, PLACE ON ARM]).
members() {
  sed -nE \
    -e 's/^same_in_c!\(\w+, (\w+), (\w+), ([0-9]+)\);$/_Static_assert(offsetof(struct \1, \2) == \3, "\1.\2");/p' \
    -e 's/^same_in_c!\(\w+, (\w+), (\w+), ([0-9]+), ([0-9]+)\);$/_Static_assert(offsetof(struct \1, \2) == ON(\3, \4), "\1.\2");/p' "$1"
}

# check CRATE LEAST LIBRARIES C...: compiles standard input. LEAST: so many assertions there must be, so that a change of
# the Rust that these patterns no longer read does not pass. LIBRARIES: pkg-config's names, or "" for the C library
# alone.
check() {
  local crate="$1" least="$2" flags="" source
  # shellcheck disable=SC2086  # several names
  [[ -z "$3" ]] || flags="$("${PKG_CONFIG:-pkg-config}" --cflags $3)"
  source="$(cat)"
  [[ "$(grep -c _Static_assert <<<"$source")" -ge "$least" ]] || {
    echo "rust/abi.sh: $crate: fewer than $least declarations were found in its source" >&2
    return 1
  }
  # shellcheck disable=SC2086  # flags, and CC with its own
  ${CC:-cc} $flags -std=gnu11 -Wall -Werror -fsyntax-only -x c - <<<"$source" || {
    echo "rust/abi.sh: $crate does not declare what the library's header does" >&2
    return 1
  }
}

for crate; do
  src="$here/crates/$crate/src"
  case "$crate" in
    nano-sys)
      {
        cat <<'EOF'
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <openssl/evp.h>
#include <stddef.h>
#include <stdio.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <zlib.h>
#ifdef __aarch64__
#define ON(pc, arm) (arm)
#else
#define ON(pc, arm) (pc)
#endif
EOF
        for file in "$src"/*.rs; do
          numbers "$file" E=E O_=O_ AT_=AT_ RENAME_=RENAME_ FALLOC_=FALLOC_ Z_=Z_ MAX_WBITS=MAX_WBITS \
            F_DUPFD_=F_DUPFD_ EVP_=EVP_
          members "$file"
        done
        cat <<'EOF'
_Static_assert(sizeof(struct statvfs) == 112 && sizeof(struct statfs) == 120, "sizes");
_Static_assert(sizeof(struct z_stream_s) == 112 && sizeof(uInt) == 4 && sizeof(uLong) == 8, "zlib's sizes");
_Static_assert(O_NOFOLLOW == ON(0400000, 0100000) && O_DIRECTORY == ON(0200000, 040000), "the flags that differ");
_Static_assert(__NR_renameat2 == ON(316, 276), "SYS_RENAMEAT2");
_Static_assert(DT_REG == 8 && DT_DIR == 4 && DT_LNK == 10 && DT_UNKNOWN == 0, "Kind");
#define SAME(function, type) _Static_assert(__builtin_types_compatible_p(__typeof__(&function), type), #function)
SAME(EVP_md5, const EVP_MD *(*)(void));
SAME(EVP_sha1, const EVP_MD *(*)(void));
SAME(EVP_sha256, const EVP_MD *(*)(void));
SAME(EVP_MD_CTX_new, EVP_MD_CTX *(*)(void));
SAME(EVP_MD_CTX_free, void (*)(EVP_MD_CTX *));
SAME(EVP_DigestInit_ex, int (*)(EVP_MD_CTX *, const EVP_MD *, ENGINE *));
SAME(EVP_DigestUpdate, int (*)(EVP_MD_CTX *, const void *, size_t));
SAME(EVP_DigestFinal_ex, int (*)(EVP_MD_CTX *, unsigned char *, unsigned int *));
EOF
      } | check "$crate" 64 "zlib libcrypto"
      ;;
    thimsy-btagent)
      {
        cat <<'EOF'
#include <dbus/dbus.h>
#include <stddef.h>
EOF
        numbers "$src/dbus.rs" BUS_=DBUS_BUS_ DISPATCH_=DBUS_DISPATCH_ HANDLER_=DBUS_HANDLER_ MESSAGE_=DBUS_MESSAGE_ \
          TYPE_=DBUS_TYPE_
        members "$src/dbus.rs"
        echo '_Static_assert(sizeof(DBusMessageIter) == 72 && sizeof(DBusError) == 32, "sizes");'
        echo '_Static_assert(sizeof(DBusObjectPathVTable) == 48 && sizeof(dbus_bool_t) == 4, "sizes");'
      } | check "$crate" 24 dbus-1
      ;;
    thimsy-sharefs)
      {
        cat <<'EOF'
#define FUSE_USE_VERSION 31
#define _FILE_OFFSET_BITS 64
#include <curl/curl.h>
#include <fcntl.h>
#include <fuse.h>
#include <stddef.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#ifdef __aarch64__
#define ON(pc, arm) (arm)
#else
#define ON(pc, arm) (pc)
#endif
EOF
        numbers "$src/net/curl.rs" @Code=CURLE_ OPT_=CURLOPT_ INFO_=CURLINFO_ UPART_=CURLUPART_ AUTH_=CURLAUTH_ \
          FTPMETHOD_=CURLFTPMETHOD_ USESSL_=CURLUSESSL_ REDIR_=CURL_REDIR_ READFUNC_=CURL_READFUNC_ \
          SEEKFUNC_=CURL_SEEKFUNC_ ERROR_=CURL_ERROR_ U_=CURLU_
        numbers "$src/fuse.rs" O_=O_ FUSE_=FUSE_
        members "$src/fuse.rs"
        echo '_Static_assert(sizeof(struct stat) == ON(144, 128) && sizeof(struct statvfs) == 112, "sizes");'
      } | check "$crate" 140 "libcurl fuse3"
      ;;
    thimsy-session)
      {
        cat <<'EOF'
#define _GNU_SOURCE
#include <asm/ioctls.h>
#include <asm/termbits.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/capability.h>
#include <linux/fs.h>
#include <linux/input.h>
#include <linux/ioprio.h>
#include <linux/loop.h>
#include <linux/mount.h>
#include <linux/rtc.h>
#include <linux/netlink.h>
#include <linux/securebits.h>
#include <netdb.h>
#include <netinet/in.h>
#include <regex.h>
#include <sched.h>
#include <signal.h>
#include <stddef.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/reboot.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
// The Rust has the system calls' names in upper case.
#define __NR_OPEN_TREE __NR_open_tree
#define __NR_MOVE_MOUNT __NR_move_mount
#define __NR_MOUNT_SETATTR __NR_mount_setattr
#define __NR_FSOPEN __NR_fsopen
#define __NR_FSCONFIG __NR_fsconfig
#define __NR_FSMOUNT __NR_fsmount
EOF
        for file in "$src/io/sys.rs" "$src"/io/sys/*.rs; do
          numbers "$file" MS_=MS_ MNT_=MNT_ CLONE_=CLONE_ SYS_OPEN=__NR_OPEN SYS_MO=__NR_MO SYS_FS=__NR_FS \
            OPEN_TREE_=OPEN_TREE_ FSOPEN_=FSOPEN_ FSCONFIG_=FSCONFIG_ FSMOUNT_=FSMOUNT_ \
            MOVE_MOUNT_=MOVE_MOUNT_ MOUNT_ATTR_=MOUNT_ATTR_ AT_=AT_ ST_=ST_ O_=O_ RB_=RB_ CLOCK_=CLOCK_ \
            "KEY_BYTES=(KEY_MAX/8+1)" "EVIOCGBIT_KEYS=EVIOCGBIT(EV_KEY,96)" "EVIOCGKEY_ALL=EVIOCGKEY(96)" \
            "EVIOCGSW_ALL=EVIOCGSW(8)" EVIOCSCLOCKID=EVIOCSCLOCKID E=E FS_=FS_ LOOP_=LOOP_ \
            LO_FLAGS_=LO_FLAGS_ RLIMIT_=RLIMIT_ PR_=PR_ SECBIT_=SECBIT_ CAP_=CAP_ REG_=REG_ \
            VERSION_3=_LINUX_CAPABILITY_VERSION_3 RTC_=RTC_ TCGETS=TCGETS TCSETS=TCSETS TC_= \
            UMOUNT_=UMOUNT_ EAI_=EAI_ AI_=AI_ AF_=AF_ SOCK_=SOCK_ X_OK=X_OK W_OK=W_OK R_OK=R_OK F_DUPFD_=F_DUPFD_ \
            BLKFLSBUF=BLKFLSBUF SEEK_=SEEK_ IOPRIO_=IOPRIO_ MCL_=MCL_ P_=P_ WNOHANG=WNOHANG WEXITED=WEXITED WNOWAIT=WNOWAIT \
            CLD_=CLD_
          members "$file"
        done
        numbers "$src/core/input_codes.rs" EV_=EV_ KEY_=KEY_ SW_=SW_ BTN_=BTN_
        numbers "$src/modules/jack.rs" SW_=SW_
        numbers "$src/io/watch.rs" IN_=IN_
        numbers "$src/session/shutdown.rs" SIG=SIG
        numbers "$src/session/children.rs" SIG=SIG
        # The lines ("NAME", TYPE, number), of its table of names.
        sed -nE 's/^    \("(\w+)", EV_\w+, (\w+)\),$/_Static_assert(\1 == \2, "\1");/p' "$src/core/input_codes.rs"
        numbers "$here/crates/thimsy-base/src/socket.rs" AF_=AF_ SOCK_=SOCK_ SOL_=SOL_ SO_=SO_ SCM_=SCM_ MSG_=MSG_ \
          NETLINK_=NETLINK_
        cat <<'EOF'
_Static_assert(sizeof(struct termios) == 36, "Termios");
_Static_assert(SW_CNT <= 64, "node_switches");
_Static_assert(sizeof(siginfo_t) == 128 && offsetof(siginfo_t, si_code) == 8 && offsetof(siginfo_t, si_pid) == 16,
               "ChildInfo");
_Static_assert(sizeof(struct mount_attr) == 32, "MountAttr");
_Static_assert(sizeof(struct loop_info64) == 232 && sizeof(struct loop_config) == 304, "LoopInfo, LoopConfig");
_Static_assert(sizeof(struct statvfs) == 14 * 8 && offsetof(struct statvfs, f_flag) == 9 * 8, "STATVFS_WORDS, _FLAG");
_Static_assert(offsetof(struct statvfs, f_frsize) == 8 && offsetof(struct statvfs, f_blocks) == 2 * 8 &&
               offsetof(struct statvfs, f_bavail) == 4 * 8, "STATVFS_FRAGMENT, _BLOCKS, _FREE");
_Static_assert(sizeof(struct rtc_time) == 36 && offsetof(struct rtc_time, tm_mday) == 12 &&
               offsetof(struct rtc_time, tm_isdst) == 32, "RtcTime");
_Static_assert(sizeof(struct timespec) == 16 && offsetof(struct timespec, tv_nsec) == 8, "set_clock's time");
_Static_assert(sizeof(struct rlimit) == 16 && sizeof(rlim_t) == 8 && RLIM_INFINITY == ~0UL, "struct rlimit");
_Static_assert(sizeof(struct __user_cap_header_struct) == 8 && sizeof(struct __user_cap_data_struct) == 12, "capset");
_Static_assert(sizeof(regex_t) == 64 && _Alignof(regex_t) == 8 && sizeof(regmatch_t) == 8, "RegexT");
_Static_assert(sizeof(struct input_event) == 24 && offsetof(struct input_event, type) == 16 &&
               offsetof(struct input_event, code) == 18 && offsetof(struct input_event, value) == 20, "EVENT_SIZE");
_Static_assert(sizeof(struct addrinfo) == 48, "AddrInfo");
_Static_assert(offsetof(struct sockaddr_in, sin_addr) == 4 && offsetof(struct sockaddr_in6, sin6_addr) == 8,
               "an address's place in its sockaddr");
EOF
      } | check "$crate" 242 ""
      ;;
    thimsy-swap)
      {
        cat <<'EOF'
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/dm-ioctl.h>
#include <linux/fs.h>
#include <linux/keyctl.h>
#include <linux/loop.h>
#include <linux/magic.h>
#include <linux/msdos_fs.h>
#include <signal.h>
#include <stddef.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <unistd.h>
#ifndef OPEN_TREE_CLONE
#define OPEN_TREE_CLONE 1
#endif
EOF
        numbers "$src/calls.rs" E=E O_=O_ AT_=AT_ OPEN_TREE_CLONE=OPEN_TREE_CLONE MS_=MS_ MNT_=MNT_ UMOUNT_=UMOUNT_ \
          FAT_=FAT_ ATTR_=ATTR_ LOOP_=LOOP_ LO_=LO_ BLK=BLK DM_=DM_ KEYCTL_=KEYCTL_ MCL_=MCL_ SC_=_SC_
        members "$src/calls.rs"
        echo '_Static_assert(sizeof(struct dm_ioctl) == 312 && sizeof(struct dm_target_spec) == 40, "sizes");'
        echo '_Static_assert(sizeof(struct loop_info64) == 232 && sizeof(struct loop_config) == 304, "sizes");'
        echo '_Static_assert(sizeof(struct statfs) == 120 && sizeof(struct sigaction) == 152, "sizes");'
        echo '_Static_assert(KEY_SPEC_PROCESS_KEYRING == -2 && SYS_open_tree == 428, "numbers");'
        echo '#ifdef __aarch64__'
        echo '_Static_assert(SYS_add_key == 217 && SYS_keyctl == 219, "numbers");'
        echo '#else'
        echo '_Static_assert(SYS_add_key == 248 && SYS_keyctl == 250, "numbers");'
        echo '#endif'
      } | check "$crate" 70 ""
      ;;
    *) echo "rust/abi.sh: $crate declares no C library" >&2; exit 2 ;;
  esac
done
