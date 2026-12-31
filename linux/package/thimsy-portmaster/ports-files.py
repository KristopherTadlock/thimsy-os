#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The files of ports on a games drive that keeps no links (CU-PORTS-FOLDERS).

ports-files.py home start|end HOME SAVES    (run-port)
    HOME, a port's home folder, is on the data partition, since exFAT holds no links and ports make them there. What a
    port saves in it belongs on the card: each real file or folder moves to SAVES and a link stays in its place.
    `start` is before a port: something is left only after a power cut or a kill. `end` is after it.

ports-files.py move SOURCE PORTS RELEASE NAME [KEY]    (run-port --move)
    Ports that were kept in another place go to PORTS, one by one: PortMaster.img of older systems (NAME "image"), or
    the folder on the device from before there was a card ("device"). SOURCE is only read. RELEASE is the system's
    PortMaster, whose own files are not taken along. KEY says which state of SOURCE this is: one that could not be
    moved whole is not tried again until it changes. Can be cut at any point and run again.
    Ends with 0 when everything is over and compared, so that SOURCE can go; 11 too little room, nothing or a part is
    over; 13 something cannot be moved (PORTS/.thimsy-move/<NAME>/not-moved.txt names it); 1 anything else.

Nothing is overwritten and no link is followed out of the folder it is in. The logic is unit tested
(tests/test_ports_files.py); it needs no exFAT.
"""
import errno
import fcntl
import os
import shutil
import stat
import sys
import time
from pathlib import Path

DONE, FAILED, NO_ROOM, KEPT = 0, 1, 11, 13
CHUNK = 1 << 20
LEAVE_FREE = 64 << 20
OURS = ".thimsy-"           # Thimsy's own marks and unfinished copies


class NotAllowed(Exception):
    """The file system of the card cannot hold this, or it is no file."""


def log(text: str) -> None:
    print("ports-files: " + text, file=sys.stderr)


# ---- Copying ----

def open_copy(src: str, dst: str) -> None:
    """dst is new. On the card, and read back from there."""
    try:
        out = open(dst, "xb")
    except FileExistsError:
        raise NotAllowed("another name that differs only in capitals")
    except OSError as e:
        if e.errno in (errno.EINVAL, errno.ENAMETOOLONG):
            raise NotAllowed("the card's format does not take the name")
        raise
    with open(src, "rb") as f, out:
        shutil.copyfileobj(f, out, CHUNK)
        out.flush()
        os.fsync(out.fileno())
        os.posix_fadvise(out.fileno(), 0, 0, os.POSIX_FADV_DONTNEED)
    st = os.stat(src)
    for do in (lambda: os.chmod(dst, 0o755 if st.st_mode & 0o100 else 0o644),
               lambda: os.utime(dst, ns=(st.st_atime_ns, st.st_mtime_ns))):
        try:
            do()
        except OSError:
            pass            # the content is what counts


def same_file(a: str, b: str) -> bool:
    with open(a, "rb") as x, open(b, "rb") as y:
        while True:
            p, q = x.read(CHUNK), y.read(CHUNK)
            if p != q:
                return False
            if not p:
                return True


def is_dir(path: str) -> bool:
    return os.path.isdir(path) and not os.path.islink(path)


def no_data(st: os.stat_result) -> bool:
    return stat.S_ISFIFO(st.st_mode) or stat.S_ISSOCK(st.st_mode)


class Tree:
    """A folder or file to copy. `resolve(path)`: the file a link stands for, or None when it cannot be copied."""

    def __init__(self, resolve, skip=lambda rel, st: False):
        self.resolve, self.skip = resolve, skip

    def entries(self, src: str, rel: str):
        """(name, the file to read or None for a folder) of a folder; a problem has the text in the file's place."""
        for name in sorted(os.listdir(src)):
            path = os.path.join(src, name)
            st = os.lstat(path)
            here = rel + "/" + name if rel else name
            if no_data(st) or self.skip(here, st):
                continue
            if stat.S_ISDIR(st.st_mode):
                yield name, None, ""
            elif stat.S_ISREG(st.st_mode):
                yield name, path, ""
            elif stat.S_ISLNK(st.st_mode) and self.resolve(path):
                yield name, self.resolve(path), ""
            else:
                yield name, None, "a link or a device: " + here

    def copy(self, src: str, dst: str, problems: list, rel: str = "") -> None:
        st = os.lstat(src)
        if not stat.S_ISDIR(st.st_mode):
            file = src if stat.S_ISREG(st.st_mode) else self.resolve(src)
            if not file:
                problems.append(rel + ": a link or a device")
                return
            try:
                open_copy(file, dst)
            except NotAllowed as e:
                problems.append("%s: %s" % (rel, e))
            else:
                if not same_file(file, dst):
                    raise OSError(errno.EIO, "it reads back wrong", dst)
            return
        try:
            os.mkdir(dst, 0o755)
        except FileExistsError:
            problems.append("%s: another name that differs only in capitals" % rel)
            return
        except OSError as e:
            if e.errno not in (errno.EINVAL, errno.ENAMETOOLONG):
                raise
            problems.append("%s: the card's format does not take the name" % rel)
            return
        for name, file, problem in self.entries(src, rel):
            here = rel + "/" + name if rel else name
            if problem:
                problems.append(problem)
            elif file is None:
                self.copy(os.path.join(src, name), os.path.join(dst, name), problems, here)
            else:
                self.copy(file, os.path.join(dst, name), problems, here)

    def same(self, src: str, dst: str, rel: str = "") -> bool:
        """dst has all of src, with the same content. It may have more."""
        st = os.lstat(src)
        if not stat.S_ISDIR(st.st_mode):
            file = src if stat.S_ISREG(st.st_mode) else self.resolve(src)
            return bool(file) and os.path.isfile(dst) and same_file(file, dst)
        if not is_dir(dst):
            return False
        for name, file, problem in self.entries(src, rel):
            if problem or not self.same(file or os.path.join(src, name), os.path.join(dst, name),
                                        rel + "/" + name if rel else name):
                return False
        return True

    def size(self, src: str, block: int, rel: str = "") -> int:
        st = os.lstat(src)
        if not stat.S_ISDIR(st.st_mode):
            file = src if stat.S_ISREG(st.st_mode) else self.resolve(src)
            return (os.path.getsize(file) + block - 1) // block * block if file else 0
        total = block
        for name, file, problem in self.entries(src, rel):
            if not problem:
                total += self.size(file or os.path.join(src, name), block, rel + "/" + name if rel else name)
        return total


def remove(path: str) -> None:
    if is_dir(path):
        shutil.rmtree(path)
    elif os.path.lexists(path):
        os.unlink(path)


def own_name(path: str) -> str:
    """path, or the first of "path 2", "path 3" that is free."""
    n, free = 1, path
    while os.path.lexists(free):
        n += 1
        free = "%s %d" % (path, n)
    return free


# ---- A port's home folder ----

# What is in these is looked at one by one; anything else in HOME is one thing.
FOLDERS = ("", ".config", ".local", ".local/share", ".local/state")
WAIT_S = 4.0                # for the rest of a port that is being closed: the stage kills it soon after


class Home:
    def __init__(self, home: str, saves: str, start: bool):
        self.home, self.saves, self.start = home, saves, start
        self.part = os.path.join(saves, OURS + "part")
        self.open = open_files()

    def run(self) -> None:
        remove(self.part)
        for name in os.listdir(self.home):
            if name.startswith(OURS + "moved"):     # its copy was whole before it got this name
                remove(os.path.join(self.home, name))
        self.walk("")

    def walk(self, rel: str) -> None:
        for name in sorted(os.listdir(os.path.join(self.home, rel))):
            here = rel + "/" + name if rel else name
            path = os.path.join(self.home, here)
            st = os.lstat(path)
            if name.startswith(OURS) or here == ".cache" or not (stat.S_ISDIR(st.st_mode) or stat.S_ISREG(st.st_mode)):
                continue
            if stat.S_ISDIR(st.st_mode):
                files, links = contents(path)
                if here in FOLDERS or (links and files):
                    self.walk(here)     # a link in it is the port's own: it stays, and what is beside it moves
                    continue
                if not files:
                    continue
            else:
                files = {(st.st_dev, st.st_ino)}
            if files & self.open:
                log("%s is in use: it moves to the card later" % here)
                continue
            try:
                self.move(here)
            except OSError as e:
                log("%s stays on the device: %s" % (here, e.strerror or e))
                try:
                    remove(self.part)
                except OSError:
                    pass

    def move(self, rel: str) -> None:
        src, dst = os.path.join(self.home, rel), os.path.join(self.saves, rel)
        tree = Tree(lambda path: None)
        if not (os.path.lexists(dst) and tree.same(src, dst)):
            problems = []
            tree.copy(src, self.part, problems, rel)
            if problems:
                log("%s stays on the device: %s" % (rel, problems[0]))
                remove(self.part)
                return
            os.sync()
            target = dst
            if os.path.lexists(dst):
                if not self.start:
                    older = os.path.join(self.saves, ".previous", rel)
                    remove(older)
                else:
                    older = own_name(os.path.join(self.saves, "older-saves", time.strftime("%Y-%m-%d"), rel))
                os.makedirs(os.path.dirname(older), exist_ok=True)
                if self.start and newest(src) < newest(dst):
                    target = older
                else:
                    os.rename(dst, older)
            os.makedirs(os.path.dirname(target), exist_ok=True)
            os.rename(self.part, target)
            os.sync()
        # In one step out of the way: one that is half removed must not be taken for the port's folder.
        gone = own_name(os.path.join(self.home, OURS + "moved"))
        os.rename(src, gone)
        os.symlink(dst, src)
        remove(gone)
        log("%s is on the card" % rel)


def contents(path: str):
    """The files of a folder, each by its number, and whether there is a link or anything else in it."""
    files, links = set(), False
    for top, folders, names in os.walk(path):
        for name in names + folders:
            st = os.lstat(os.path.join(top, name))
            if stat.S_ISREG(st.st_mode):
                files.add((st.st_dev, st.st_ino))
            elif not stat.S_ISDIR(st.st_mode):
                links = True
    return files, links


def newest(path: str) -> int:
    if not is_dir(path):
        return os.lstat(path).st_mtime_ns
    return max((os.lstat(os.path.join(top, name)).st_mtime_ns
                for top, _, names in os.walk(path) for name in names), default=0)


def open_files() -> set:
    """The files other processes of this user have open: a port kept behind the home goes on with them."""
    found = set()
    for pid in filter(str.isdigit, os.listdir("/proc")):
        if int(pid) == os.getpid():
            continue
        try:
            for fd in os.listdir("/proc/%s/fd" % pid):
                st = os.stat("/proc/%s/fd/%s" % (pid, fd))
                found.add((st.st_dev, st.st_ino))
        except OSError:
            continue
    return found


def port_runs() -> bool:
    """Whether a process of this group is left beside the ones that wait for this program."""
    table = {}
    for pid in filter(str.isdigit, os.listdir("/proc")):
        try:
            with open("/proc/%s/stat" % pid, encoding="utf-8", errors="replace") as f:
                state, parent, group = f.read().rpartition(")")[2].split()[:3]
        except (OSError, ValueError):
            continue
        table[int(pid)] = (state, int(parent), int(group))
    waiting, pid = set(), os.getpid()
    while pid in table and pid not in waiting:
        waiting.add(pid)
        pid = table[pid][1]
    return any(group == os.getpgrp() and state != "Z" and pid not in waiting
               for pid, (state, _, group) in table.items())


def home(when: str, folder: str, saves: str) -> int:
    lock = os.open(folder, os.O_RDONLY | os.O_DIRECTORY)
    try:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            return DONE     # another port's start or end does it
        if when == "end":
            until = time.monotonic() + WAIT_S
            while port_runs():
                if time.monotonic() > until:
                    log("the port still runs: its files move to the card at the next start")
                    return DONE
                time.sleep(0.05)
        Home(folder, saves, when == "start").run()
        return DONE
    finally:
        os.close(lock)


# ---- Ports from another place ----

FROM = {"image": "from-PortMaster.img", "device": "from-the-device"}
# In the ports' folder, not a port's: unfinished copies, and what fsck may have made.
LEAVE = (OURS + "game.part", OURS + "move", "lost+found")
CONTROL = "PortMaster"
# Of the control folder: another release's program, or made again at each start.
PROGRAM = ("pylibs", "exlibs", "pylibs.zip", "pylibs.zip.md5", "gptokeyb", "gptokeyb2", "libinterpose.aarch64.so",
           "7zzs.aarch64", "mod_Thimsy.txt", "log.txt", "pugwash.txt", "harbourmaster.txt")
PORTS_PATHS = ("/roms/ports/", "/storage/ports/")


class Move:
    def __init__(self, source: str, ports: str, release: str, name: str, key: str):
        self.source, self.ports, self.release, self.key = os.path.realpath(source), ports, release, key
        self.name = name
        self.work = os.path.join(ports, OURS + "move", name)
        self.note = os.path.join(self.work, "not-moved.txt")
        self.list = os.path.join(self.work, "done")
        self.part = os.path.join(self.work, "part")
        self.problems = []

    def resolver(self, item: str):
        """A link in a port to a file of the same port: that file."""
        top = os.path.join(self.source, item)

        def resolve(path: str):
            for _ in range(8):
                if not os.path.islink(path):
                    break
                to = os.readlink(path)
                for known in PORTS_PATHS:
                    if to.startswith(known):
                        to = os.path.join(self.source, to[len(known):])
                path = os.path.normpath(os.path.join(os.path.dirname(path), to))
                if path != top and not path.startswith(top + "/"):
                    return None
            # No other link on the way: normpath and the kernel would not agree about it.
            real = os.path.realpath(path)
            return path if real == path and os.path.isfile(path) else None
        return resolve

    def lines(self, path: str) -> list:
        try:
            with open(path, encoding="utf-8", errors="surrogateescape") as f:
                lines = f.read().splitlines()
        except FileNotFoundError:
            return []
        return lines[1:] if self.key and lines[:1] == [self.key] else []

    def write(self, path: str, lines: list) -> None:
        with open(path + ".new", "w", encoding="utf-8", errors="surrogateescape") as f:
            f.write("\n".join([self.key, *lines]) + "\n")
            f.flush()
            os.fsync(f.fileno())
        os.replace(path + ".new", path)

    def tree(self, item: str) -> Tree:
        if item == CONTROL:
            return Tree(lambda path: None, self.not_control)
        if item == ".home":
            return Tree(lambda path: None, lambda rel, st: stat.S_ISLNK(st.st_mode) or rel.split("/")[0] == ".cache" or
                        rel.split("/")[0].startswith(OURS + "part"))
        return Tree(self.resolver(item))

    def not_control(self, rel: str, st: os.stat_result) -> bool:
        first = rel.split("/")[0]
        return stat.S_ISLNK(st.st_mode) or first in PROGRAM or first.startswith(OURS) or "__pycache__" in rel or (
            not stat.S_ISDIR(st.st_mode) and os.path.lexists(os.path.join(self.release, rel)))

    def items(self) -> list:
        """The game's mark first, so that a removed one does not come back; then what ports saved in their home; folders
        before the scripts that list them; a mark of Syncthing's last."""
        def order(name: str):
            first = (name != OURS + "game", name != ".home", name != CONTROL)
            return first, name.startswith(".st"), not is_dir(os.path.join(self.source, name)), name
        return sorted((n for n in os.listdir(self.source) if n not in LEAVE), key=order)

    def run(self) -> int:
        if self.key and os.path.exists(self.note) and self.lines(self.note):
            return KEPT
        os.makedirs(self.work, exist_ok=True)
        done = self.lines(self.list)
        left = [n for n in self.items() if n not in done]
        fs = os.statvfs(self.ports)
        need = sum(self.tree(n).size(os.path.join(self.source, n), fs.f_frsize) for n in left
                   if not self.there(n, os.path.join(self.ports, n)))
        if need and fs.f_bavail * fs.f_frsize < need + LEAVE_FREE:
            log("%d MB of ports need more room than the card has" % (need >> 20))
            return NO_ROOM
        for name in left:
            if name.startswith(".st") and self.problems:
                continue    # Syncthing would take a folder with files missing for the whole one
            before = len(self.problems)
            if name in (CONTROL, ".home") and is_dir(os.path.join(self.source, name)):
                self.merge(name, name)
            else:
                self.port(name)
            if len(self.problems) == before:
                done.append(name)
                self.write(self.list, done)
                os.sync()
        remove(self.part)
        if self.problems:
            for line in self.problems:
                log("not moved: " + line)
            self.write(self.note, self.problems)
            os.sync()
            return KEPT
        return DONE         # `done` stays: a cut before SOURCE is gone must not begin again

    def there(self, name: str, dst: str) -> bool:
        return os.path.lexists(dst) and self.tree(name).same(os.path.join(self.source, name), dst)

    def put(self, tree: Tree, src: str, dst: str, rel: str) -> None:
        remove(self.part)
        before = len(self.problems)
        tree.copy(src, self.part, self.problems, rel)
        if len(self.problems) != before:
            remove(self.part)
            return
        os.sync()
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        os.rename(self.part, dst)
        os.sync()

    def port(self, name: str) -> None:
        dst = os.path.join(self.ports, name)
        if self.there(name, dst):
            return
        if os.path.lexists(dst):
            dst = os.path.join(self.ports, FROM[self.name], name)
            if self.there(name, dst):
                return
            dst = own_name(dst)
            log("%s is on the card already: the other one goes to %s" % (name, dst))
        self.put(self.tree(name), os.path.join(self.source, name), dst, name)

    def merge(self, item: str, rel: str) -> None:
        """PortMaster's own folder and the ports' home: what is there on both sides are different things."""
        src, dst = os.path.join(self.source, rel), os.path.join(self.ports, rel)
        inside = rel[len(item) + 1:]
        tree = self.tree(item)
        os.makedirs(dst, exist_ok=True)
        for name, file, problem in tree.entries(src, inside):
            here = rel + "/" + name
            to = os.path.join(self.ports, here)
            if problem:
                self.problems.append(problem)
            elif file is None and (is_dir(to) or not os.path.lexists(to)):
                try:
                    self.merge(item, here)
                except OSError as e:
                    if e.errno not in (errno.EINVAL, errno.ENAMETOOLONG):
                        raise
                    self.problems.append("%s: the card's format does not take the name" % here)
            elif not os.path.lexists(to):
                self.put(Tree(lambda path: None), file, to, here)
            elif not Tree(lambda path: None).same(file or os.path.join(src, name), to):
                if item == CONTROL:
                    continue    # PortMaster's settings and downloads: the ones in use stay
                other = os.path.join(self.ports, item, "older-saves", FROM[self.name], inside, name)
                if not (os.path.lexists(other) and tree.same(file or os.path.join(src, name), other)):
                    self.put(tree, file or os.path.join(src, name), own_name(other), here)


def main(argv: list) -> int:
    if len(argv) == 4 and argv[0] == "home" and argv[1] in ("start", "end"):
        return home(argv[1], argv[2], argv[3])
    if len(argv) in (5, 6) and argv[0] == "move" and argv[4] in FROM:
        return Move(argv[1], argv[2], argv[3], argv[4], argv[5] if len(argv) == 6 else "").run()
    sys.exit("usage: ports-files.py home start|end HOME SAVES | move SOURCE PORTS RELEASE image|device [KEY]")


if __name__ == "__main__":
    os.umask(0o022)
    try:
        sys.exit(main(sys.argv[1:]))
    except OSError as e:
        log(str(e))
        sys.exit(NO_ROOM if e.errno in (errno.ENOSPC, errno.EDQUOT) else FAILED)
