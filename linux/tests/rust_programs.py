# SPDX-License-Identifier: MIT
"""The init scripts' programs in Rust (rust/crates/thimsy-init and thimsy-net), built once for the tests that run them.

They are built for the PC, as tests/rust.sh builds them and into its folder, one for each checkout:
~/.cache/thimsy/rust-<cksum of the checkout's path>. rust/toolchain.sh gives the compiler, and downloads it the first
time. A build that fails fails the tests. Only Linux runs the programs: elsewhere the tests are skipped (NEEDED).

sync_log() is a library for LD_PRELOAD (sync_log.c): the fake tools note who calls them, and it notes the syncs that a
program makes itself.
"""
from __future__ import annotations

import os
import shutil
import subprocess
import sys
import unittest
from functools import lru_cache
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]

LINUX = sys.platform.startswith("linux")
needed = unittest.skipUnless(LINUX, "the image's programs in Rust run on Linux only")

# Where the image has each (linux/package/thimsy-rust/thimsy-rust.mk).
PLACES = {
    "first-boot": "usr/libexec/thimsy/first-boot",
    "ssh-gate": "usr/libexec/thimsy/ssh-gate",
    "thimsy-net": "usr/libexec/thimsy/thimsy-net",
    "thimsy-ssh-passwd": "usr/sbin/thimsy-ssh-passwd",
}
# What thimsy-net is by the name it is started under: links to it.
NET = {name: "usr/share/thimsy/net/" + name for name in ("wpa-action", "wired-action", "udhcpc.script")}


def _run(*args: object, **kw: object) -> str:
    r = subprocess.run([str(a) for a in args], stdout=subprocess.PIPE, universal_newlines=True, **kw)  # type: ignore
    if r.returncode != 0:
        raise AssertionError("%s failed (%d)" % (" ".join(str(a) for a in args), r.returncode))
    return r.stdout.strip()


@lru_cache(maxsize=None)
def _out() -> Path:
    key = _run("cksum", input=str(REPO)).split()[0]
    return Path.home() / ".cache/thimsy" / ("rust-" + key)


@lru_cache(maxsize=None)
def folder() -> Path:
    """The folder with the programs. Cargo itself waits while another run builds."""
    rust = Path(_run("bash", REPO / "rust/toolchain.sh"))
    env = dict(os.environ, PATH="%s:%s" % (rust, os.environ["PATH"]), CARGO_TARGET_DIR=str(_out() / "target"),
               CARGO_HOME=str(_out() / "cargo-home"), CARGO_TERM_COLOR="never")
    _run(rust / "cargo", "build", "--offline", "--locked", "--quiet", "--package", "thimsy-init", "--package",
         "thimsy-net", cwd=str(REPO / "rust"), env=env)
    return _out() / "target/debug"


def install(root: Path) -> None:
    """Links the programs into a fake root, each at its place."""
    if not LINUX:
        return
    links = {place: str(folder() / name) for name, place in PLACES.items()}
    links.update((place, "../../../libexec/thimsy/thimsy-net") for place in NET.values())
    for place, target in links.items():
        at = root / place
        at.parent.mkdir(parents=True, exist_ok=True)
        os.symlink(target, str(at))


@lru_cache(maxsize=None)
def sync_log() -> Path:
    """sync_log.c compiled, by the C compiler that Cargo links with."""
    folder()
    source = HERE / "sync_log.c"
    lib = _out() / "sync_log.so"
    if not lib.exists() or lib.stat().st_mtime < source.stat().st_mtime:
        new = lib.with_name("sync_log.%d.so" % os.getpid())
        _run(shutil.which("cc") or "gcc", "-O1", "-Wall", "-Werror", "-shared", "-fPIC", "-o", new, source)
        os.replace(str(new), str(lib))
    return lib
