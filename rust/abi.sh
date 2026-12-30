#!/usr/bin/env bash
# Holds what the crates declare by hand of C libraries and of the kernel against their own headers: the numbers, and
# where the members of a struct are. A C compiler reads them as assertions; nothing is built or run.
#
#   [CC=...] [PKG_CONFIG=...] rust/abi.sh CRATE...      thimsy-btagent (libdbus), thimsy-sharefs (libcurl, libfuse3),
#                                                       thimsy-swap (the kernel's and glibc's headers alone)
#
# tests/run.sh rust runs it with this computer's libraries, the image's build with the image's
# (linux/package/thimsy-rust), which are other versions and, for 64-bit Arm, have other places for some members.
set -euo pipefail

[[ $# -ge 1 ]] || { sed -n '5,6p' "$0" >&2; exit 2; }
here="$(cd "$(dirname "$0")" && pwd)"

# numbers FILE RULE...: the integer constants of FILE. A RULE, "PREFIX=C_PREFIX" or "@TYPE=C_PREFIX", gives those whose
# name begins with PREFIX, or whose type is TYPE, their name in C.
numbers() {
  awk -v rules="${*:2}" '
    /^ *(pub )?const [A-Z0-9_]+: [a-zA-Z0-9_]+ = [!0-9]/ {
      line = $0
      sub(/^ *(pub )?const /, "", line); sub(/;.*/, "", line)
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

# check CRATE LEAST LIBRARIES C...: compiles standard input. LEAST: so many assertions there must be, so that a change of the Rust
# that these patterns no longer read does not pass.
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
