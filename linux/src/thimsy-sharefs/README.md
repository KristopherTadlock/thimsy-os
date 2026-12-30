# thimsy-sharefs

WebDAV and FTP network shares as a FUSE file system (FEATURE-GAPS N-1/webdav-ftp; package WEBDAV;
`docs/linux/DECISIONS.md` CU-WEBDAV). It has run on a PC, on real
mounts, and not yet on a device.

System Settings > Network Shares stores a share in `persist.gammaos.share.<n>.*`. For an SMB or NFS
share thimsy-session's Shares module mounts it with the kernel's clients. For a WebDAV or FTP share
it starts this program, which keeps the share mounted at `/mnt/shares/<name>` for as long as the
share is switched on. Android does the same with GammaOS's `gammaos-sharefs` daemon and its libcurl
back end; the owner chose to port that back end (OA-83, OQ-WEBDAV) rather than ship rclone or
davfs2 and curlftpfs.

Apache-2.0, as GammaOS's daemon. It is a program of its own, so the MIT session takes none of its
code (I5). The two talk through a command line, four descriptors and an exit code, written down
below; neither links the other. The daemon's source lives in the AOSP tree, which this port could
not read, so this is a new program written to the daemon's documented behaviour
(`network_storage_plan.md` 1.1 and 1.2, `nano/NanoShareConfig.h`). It keeps the daemon's licence so
its code can be merged in later (TODO.md, "Catch-up WEBDAV").

## Who starts it, and how

thimsy-session (`src/io/ShareIo.cpp`, `src/core/ShareMounts.cpp` `fuseClient`), for each switched-on
WebDAV or FTP slot:

1. The session (root) opens `/dev/fuse`, a pipe holding the password, a status pipe and a "go" pipe,
   and makes the spool folder `/storage/.cache/thimsy-sharefs/<slot>` (nano's, mode 0700; a link
   anywhere in that path refuses the start).
2. It starts `/usr/libexec/thimsy/thimsy-sharefs` as **nano** (uid and gid 1000, no other groups,
   `PR_SET_NO_NEW_PRIVS`), with the descriptors as 3 to 6. The program never runs as root (it refuses
   to, but for `--probe-only`), so no network answer is ever parsed with root's rights.
3. The program reads the password to its end, reaches the share's folder and signs in. On failure it
   exits with 20 + the error (below) and nothing is mounted.
4. It writes `probed` on the status pipe. The session mounts `fuse.thimsy-sharefs` at
   `/mnt/shares/<name>` with the opened `/dev/fuse` (`fd=N,rootmode=40000,user_id=1000,group_id=1000,
   allow_other,default_permissions`, plus `nosuid,nodev`, and `ro` for a read-only share), then
   writes `go`.
5. The program serves the mount through libfuse's `/dev/fd/3` mount point (libfuse 3.3 and later
   take an opened descriptor and mount nothing themselves) until the kernel ends the session (the
   share was taken down and let go) or SIGTERM arrives.

If the program ends while its mount is up, the session takes the dead mount down and tries again
after 5 s, 10 s, 30 s, 60 s, then every 2 minutes, backing off further each time it ends again.

## Command line

```
thimsy-sharefs --type webdav|ftp --host HOST [--port N] [--path DIR] [--user NAME]
               [--password-fd FD] [--tls [--insecure]] [--read-only] [--slot N] [--name NAME]
               (--fuse-fd FD --status-fd FD --go-fd FD --spool-dir DIR [--gid GID] | --probe-only)
```

`--probe-only` reaches the server, prints `ok` or the error's name and exits: for a person at a shell
(`thimsy-sharefs --type webdav --host nas --tls --probe-only --password-fd 0 <<< 'secret'`).

## Exit codes

0 when the mount was taken down (or the session did not mount). Otherwise 20 + the error, in Nano's
order (`nano/NanoShareConfig.h` `ShareError`, the names the session writes into
`sys.gammaos.share.<n>.error`):

| Code | Name | When |
|---|---|---|
| 21 | `unreachable` | The name does not resolve, nothing answers, or the connection times out |
| 22 | `signin` | HTTP 401 (but see 27 and 28), FTP 530 |
| 23 | `notfound` | HTTP 404, 409 or 410; FTP cannot enter the folder; the path is a file |
| 24 | `denied` | HTTP 403 |
| 25 | `certificate` | The certificate is self-signed or for another name (and Allow Self-Signed is off) |
| 26 | `tls` | The TLS connection cannot be set up (no HTTPS on that port, AUTH TLS refused) |
| 27 | `protocol` | Something answered, but not as WebDAV (no 207 Multi-Status to PROPFIND, 405, 400) or FTP. Also a 401 behind a redirect to another scheme or port: curl leaves the sign-in out there, and Nano's text for this error names the port and the encryption setting. And an untrusted certificate behind one from http to https |
| 28 | `failed` | Anything else. Also a 401 behind a redirect that changes only the host: the sign-in is left out there too, and Nano's text for this error names the server address |

## What the mount does

- **WebDAV** (RFC 4918): PROPFIND (Depth 0 and 1) for attributes and listings, GET with a Range for
  reads, PUT for a whole file, MKCOL, DELETE, and MOVE with `Overwrite: T`. Quota from RFC 4331's
  `quota-available-bytes` when the server gives it. `--tls` is HTTPS. The sign-in method is the
  server's own after the first answer (Basic when offered, else Digest).
- **A WebDAV listing is whole or an error** (EIO), never a shorter one: not when it is cut or broken
  XML, longer than 64 MiB, an entry in it has no path, or the server says it could not finish. "Empty"
  is believed only when the server named the folder itself and nothing else in it. A file that the
  server names but refuses to describe is not shown; asked for by name it is refused, not "no such
  file", and its folder counts as not empty. "Not there" is believed only while the share's own folder
  is there: a proxy whose server is off can answer 404 to everything. Behind a proxy that rewrites the
  paths, the folder itself is the path that all the others are below. A DELETE or a MOVE that the
  server did only in part (207) has failed.
- **FTP**: MLSD listings (LIST, Unix or DOS layout, once the server shows it has no MLSD), RETR from
  an offset for reads, STOR for a whole file, MKD, DELE, RMD, RNFR and RNTO. `--tls` is AUTH TLS on
  the control port (explicit), or TLS from the start on port 990 (implicit). Paths are relative to
  the folder the server signs the user in to. A name with a line break is refused (EINVAL).
- **Links on an FTP share** show and open as the file or folder they point to. The server's listing
  marks them without saying what they are, so each costs one request more (a folder) or two (a file)
  when its folder is listed; nothing else does. Left out of the listing: a link to nothing, one the
  server refuses to follow, and one to a folder on the way to it, which would lead round in a circle
  (`ftp_links.rs`). If the server stops answering while asked, the listing fails: a save's link must not
  look like a missing save. Deleting or renaming a link acts on the link, a linked folder's too
  (`rmdir` removes the link, whatever is in the folder); a program that empties a folder before it
  removes it empties the linked one. Writing to a link in place writes the file it points to; a file
  renamed over a link takes the link's place, and what it pointed to stays as it was.
- **Attributes** are kept 10 s, a folder at a time: looking up a file lists its folder once, and the
  next lookups in it are answered from that listing, however many files it has. The kernel keeps them
  5 s more.
- **Reading** asks for 256 KiB at a time per open file, so a game or a video streams in 256 KiB
  requests. A server that sends less than it was asked for is asked for the rest; one that stops
  before the file's end is a read error, never a shorter file.
- **Writing**: a file opened for writing is kept in an unlinked file in the spool folder (the data
  partition), filled from the server first unless truncated, and sent whole on close or fsync. A
  failed send is close's error. The last one, after which the content is gone, is tried again for
  about 10 s when the server does not answer or is busy with the file (files up to 64 MiB; not again
  until a send has worked). No try begins later than that, but each has its own limits (10 s to
  connect, 30 s without a byte), and nothing else on the share is answered meanwhile: about half a
  minute from the close on when the server is off, about a minute and a half when it stops in the
  middle of each try. Once a WebDAV upload is out whole, the server has a second more for each 16 MiB
  to answer (4 GiB: 286 s), as a proxy may hand the file on only then, or the server move it to
  another disk. A server switched off in that time is noticed after about a minute, by TCP's own
  probes, if the last bytes had arrived. Past 16 MiB a spool file leaves a quarter of the
  partition free, 128 MiB at most: what does not fit is refused (ENOSPC), before it is fetched. A file one of whose writes was refused is not sent, and
  close gives the error again: the server keeps the old one. A new file is visible in the mount from its
  creation; opening a file that another handle is still writing first sends what that handle has. A
  temporary file renamed over the old one (how ES-DE and Nano save) replaces it; what was still open
  under that name no longer reaches the server.
- **An existing file** is not stored over, as a broken connection would leave a part of the new
  content in place of the old (every FTP server; the WebDAV servers that empty a file before they
  write to it): it goes to `.<name>.thimsy-part` beside it, which is then renamed (`store_beside.rs`). It
  is written to in place only on a server that refuses the other name for good, for an empty file too,
  or that refuses the rename. One that has no room for both keeps the old file, and the save fails with
  "no space" (or an input/output error, where the server does not say why): emptying the old file first
  would give no room back on a server with snapshots. One that refuses for now, or has the part still in
  use, is tried again, and a part that is there whole is not stored a second time. Where the server
  neither renames nor deletes, the parts of the first two saves in a folder stay, and what follows is
  written in place for as long as the last of them cannot be deleted. An FTP link is written through
  instead. On Nextcloud, ownCloud and OpenCloud (a folder below `/remote.php/` or `/public.php/`,
  or an address of `/dav/spaces/`, `/dav/public-files/` or `/dav/files/<user>/`) the file is PUT in
  place: they do this themselves and keep its older versions.
- **What is left to chance**: on an FTP server that does not rename onto a file, the old one is deleted
  just before the rename. If the connection breaks right there and stays away, the server has the new
  content under the part's name only. A full server that refuses even an empty new file, without saying
  that it is full, looks like one that refuses the name: there the old file is written over.
- **What the rename costs**: the file on the server is a new one after each save, as with a program
  that saves beside and renames. It has the permissions the server gives new files (vsftpd: readable
  by its owner alone, unless `local_umask` says otherwise), and a link that the server does not show
  as one (ProFTPD with `ShowSymlinks off`, any WebDAV server) is replaced by it.
- **Renaming a file only to other capitals** never takes a file away that the server does not list
  under the new name: where it does not tell capitals apart, the file in the way is the one being
  renamed. A file renamed from any other name replaces what is there, under whatever capitals.
- **Removing a folder** that is not empty is refused (ENOTEMPTY): WebDAV's DELETE would take its
  contents. A file in it that is still being written counts, and so does one the server does not
  let be seen.
- **Ownership**: files are nano's, 0664, folders 0775 (0444 and 0555 on a read-only share).
  chmod, chown and utimens succeed and change nothing.
- **Free space**: the server's quota, else 1 TiB (never 0, which programs read as "full"). When it
  does not answer later, what it said last.
- One thread, as Android's daemon: a slow request holds the others.

## Files

In `rust/crates/thimsy-sharefs/src`:

| Path | |
|---|---|
| `main.rs` | The start: the password, the probe, the handshake with the session. |
| `fuse.rs` | The mount, over libfuse3: the only file that calls it. `fuse/tests.rs` makes every call on a real mount. |
| `net/curl.rs` | A request, over libcurl: the only file that calls it. |
| `net/dav.rs`, `net/ftp.rs` | The two back ends. `net/tests/` runs them against real servers. |
| `core/options.rs`, `core/types.rs` | The command line; the errors and exit codes. |
| `core/url.rs`, `core/dav_xml.rs`, `core/ftp_list.rs`, `core/ftp_links.rs` | URLs and hrefs, PROPFIND's answer, FTP's listings, the links in them. |
| `core/attr_cache.rs`, `core/fs_core.rs`, `core/store_beside.rs` | The cache, the file system, how new content takes a file's place. |
| `core/tests/` | Their tests, over a fake server. |

## Building and tests

In the image it is one of the programs of `linux/package/thimsy-rust` (`BR2_PACKAGE_THIMSY_RUST_SHAREFS`), linking
libcurl and libfuse3. Where their development files are installed, `rust/build.sh x86_64-unknown-linux-gnu OUT
thimsy-sharefs` builds it for a PC, and `tests/run.sh rust` runs its tests:

- the core's, over a fake server;
- the requests themselves against Apache's mod_dav and ProFTPD, with and without MLSD, which the tests start on
  127.0.0.1 and stop (Ubuntu's `apache2-bin` and `proftpd-core`, and a user other than root; without them they are
  skipped, on GitHub they fail), and against a small server of their own for what those two never answer (a proxy that
  rewrites paths, a DELETE done in part, a long silence after an upload, a Digest sign-in). The redirects between http
  and https need the `openssl` program too, for a certificate;
- one that makes every call on a real mount of the fake server, in namespaces of its own (`/dev/fuse`);
- `rust/abi.sh`, which holds the numbers and structs that `net/curl.rs` and `fuse.rs` declare against the libraries'
  headers.

The session's side is
tested in `linux/src/thimsy-session/tests/share_mounts_test.cpp` and its E2E (`WebdavShare`,
`WebdavShareRefused`, `WebdavShareStillReaching`, `WebdavWithoutTheClient`, with a script standing in for this program).
