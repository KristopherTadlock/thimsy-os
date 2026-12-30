# SPDX-License-Identifier: MIT
"""Programs from the games drive on a real kernel (docs/programs.md; DECISIONS.md CU-PROGRAMS).

The unit tests have a fake for the kernel. This one runs the session's own code (io/program_mounts.rs,
io/drive_covers.rs, the program tool) as the first process of a small machine: packed programs on an exFAT drive,
through loop, dm-verity, EROFS and overlay; a session that dies; Safely Remove beside a running launch; files
with a wrong block. The machine is user-mode Linux, an ordinary process without any rights, and takes a few
seconds.

    python3 programs_guest.py --kernel linux --guest programs-guest --tool thimsy-program --work DIR

--kernel is "make ARCH=um linux" with loop, dm-verity, EROFS (LZ4), overlayfs, exFAT, tmpfs, devtmpfs, hostfs
and the ubd disk built in. --guest and --tool are examples/programs-guest and thimsy-program of
rust/crates/thimsy-session, linked statically for this computer:

    cd rust && export CARGO_TARGET_DIR=... RUSTFLAGS="-C target-feature=+crt-static"
    export PATH="$(bash toolchain.sh):$PATH"
    cargo build --profile session --target x86_64-unknown-linux-gnu -p thimsy-session --bin thimsy-program \\
        --example programs-guest

They are then in $CARGO_TARGET_DIR/x86_64-unknown-linux-gnu/session, the first in examples/. mkfs.erofs and
mkfs.exfat have to be on PATH. Nothing outside --work is changed. Exit 0 when every check passed.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path
from typing import List

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent.parent / "tools"))
import program_pack  # noqa: E402

DISK_MIB = 256


def entry(work: Path, files: Path, ident: str, kind: str, folder: str, provides: List[str]) -> dict:
    packed = program_pack.pack(ident, str(work / "trees" / ident), str(work / "cache"))
    data = Path(packed.path).read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    name = "%s-%s.img" % (ident, digest[:12])
    (files / name).write_bytes(data)
    return {"id": ident, "kind": kind, "group": ident, "name": ident, "version": "1", "folder": folder, "file": name,
            "size": len(data), "sha256": digest, "data_blocks": packed.data_blocks, "root": packed.root,
            "provides": provides, "with": []}


def put(path: Path, data: bytes, mode: int = 0o644) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    os.chmod(str(path), mode)


def main(argv: List[str]) -> int:
    p = argparse.ArgumentParser(description=(__doc__ or "").splitlines()[0])
    for name in ("kernel", "guest", "tool", "work"):
        p.add_argument("--" + name, type=Path, required=True)
    p.add_argument("--timeout", type=int, default=300, help="seconds (300)")
    a = p.parse_args(argv)
    work = a.work.resolve()
    for d in ("root", "trees", "cache"):
        shutil.rmtree(str(work / d), ignore_errors=True)
    root = work / "root"
    for d in ("proc", "sys", "dev", "run", "tmp", "storage", "opt", "files", "usr/share/retroarch/shaders"):
        (root / d).mkdir(parents=True)
    (work / "cache").mkdir()
    guest = a.guest.read_bytes()
    put(root / "init", guest, 0o755)
    put(root / "usr/libexec/thimsy/program", a.tool.read_bytes(), 0o755)
    put(root / "usr/share/system/there", b"system\n")
    trees = work / "trees"
    put(trees / "prog/usr/bin/prog", guest, 0o755)
    # Nothing that compresses to nothing: a wrong block has to be one that is read.
    noise = b"".join(hashlib.sha256(b"%d" % i).digest() for i in range(3000000 // 32 + 1))[:3000000]
    put(trees / "prog/usr/share/prog/data", noise)
    put(trees / "more/usr/lib/libretro/more.so", b"a core")
    put(trees / "more/usr/share/more/data", b"m" * 5000)
    put(trees / "shaders/usr/share/retroarch/shaders/a.glslp", b"shader\n")
    for ident in ("more", "shaders"):
        put(trees / ident / "usr/share" / ident / "noise", noise[:50000])
    listed = [entry(work, root / "files", "prog", "program", "prog", ["/usr/bin/prog"]),
              entry(work, root / "files", "more", "core", "prog/cores", ["/usr/lib/libretro/more.so"]),
              entry(work, root / "files", "shaders", "data", "prog", [])]
    # Where the guest spoils a byte: in the data it reads, which is stored as it is, and not in the guest itself.
    spoil = (root / "files" / listed[0]["file"]).read_bytes().find(noise[1500000:1500032])
    if spoil < 0:
        raise SystemExit("programs_guest: the data is not to be found in the packed file")
    put(root / "usr/share/system/spoil", b"%d\n" % spoil)
    put(root / "usr/share/thimsy/programs.json", json.dumps({"format": 1, "programs": listed}).encode())
    disk = work / "disk.img"
    with disk.open("wb") as f:
        f.truncate(DISK_MIB * 1024 * 1024)
    subprocess.run(["mkfs.exfat", str(disk)], check=True, stdout=subprocess.DEVNULL)
    r = subprocess.run([str(a.kernel.resolve()), "mem=256M", "ubd0=" + str(disk), "rootfstype=hostfs",
                        "rootflags=" + str(root), "ro", "init=/init", "con=null", "con0=fd:0,fd:1", "quiet"],
                       stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=a.timeout,
                       cwd=str(work))
    text = r.stdout.decode("utf-8", "replace").replace("\r", "")
    (work / "guest.log").write_text(text)
    print("\n".join(l for l in text.splitlines() if re.match(r"PASS|FAIL|     |GUEST|.*(BUG|WARNING|panic|Oops)", l)))
    return 0 if "GUEST-DONE 0 failed" in text else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
