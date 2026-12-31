#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""unpack-code.py RELEASE CODE INSTALLED [XZCAT]: PortMaster's Python code, unpacked and compiled at build time
(CU-W40-D10-9).

The release keeps it in pylibs.zip. Its program unpacks that at the first start, with a font archive in it, and
Python then compiles all of it: 7 seconds on the RG ARC-D and 48 MB on the card. Here it goes to the folder CODE,
which stays in the read-only system (INSTALLED is its path there), with pugwash and harbourmaster, the programs that
use it. RELEASE, the tree portmaster-prepare copies to the card, keeps two small programs with their names that start
those: the card can hold no links (CU-PORTS-FOLDERS-4). They find their code beside themselves, and PortMaster's folder
by HM_TOOLS_DIR.

PortMaster's own update writes the new release's programs over the two, with a pylibs.zip, which they unpack on the
card, as anywhere else.

The .pyc files are of the kind Python never compares with the source (unchecked-hash), so no file time matters and
none is written again. They fit the Python that runs this only: the image's is the same version.

Anything unexpected in the release stops the build, so that a new one is looked at again.
"""
import compileall
import os
import shutil
import subprocess
import sys
import tarfile
import zipfile
from pathlib import Path
from py_compile import PycInvalidationMode

FOLDERS = ("pylibs", "exlibs")
FONTS = "pylibs/resources/NotoSans.tar.xz"
# What pugwash and harbourmaster do with the code; the font it looks for before it unpacks FONTS.
KNOWN = {"pugwash": ("    if PYLIB_ZIP.is_file():\n", "            shutil.rmtree(PYLIB_PATH)\n",
                     "            shutil.rmtree(EXLIB_PATH)\n",
                     "if not (PYLIB_PATH / 'resources' / 'NotoSansTC-Regular.ttf').is_file():\n"),
         "harbourmaster": ("    if PYLIB_ZIP.is_file():\n", "            shutil.rmtree(PYLIB_PATH)\n",
                           "            shutil.rmtree(EXLIB_PATH)\n")}
# The libraries' own tests, which nothing imports.
LEAVE_OUT = ("exlibs/colorama/tests", "exlibs/qrcode/tests", "exlibs/sdl2/test")


def fail(text: str) -> None:
    sys.exit("unpack-code.py: " + text)


def unpack(archive: Path, code: Path) -> None:
    with zipfile.ZipFile(archive) as z:
        for name in z.namelist():
            parts = name.split("/")
            if parts[0] not in FOLDERS or ".." in parts:
                fail("%s has an unexpected %s" % (archive.name, name))
        z.extractall(code)


def unpack_fonts(archive: Path, xzcat: str) -> None:
    """The build's Python has no xz."""
    with subprocess.Popen(xzcat.split() + [str(archive)], stdout=subprocess.PIPE) as xz:
        with tarfile.open(fileobj=xz.stdout, mode="r|") as tar:
            for member in tar:
                if not member.isfile() or "/" in member.name or not member.name.endswith(".ttf"):
                    fail("%s has an unexpected %s" % (archive.name, member.name))
                with open(archive.parent / member.name, "wb") as f:
                    shutil.copyfileobj(tar.extractfile(member), f)
        xz.stdout.read()
    if xz.returncode:
        fail("%s ended with %d" % (xzcat, xz.returncode))
    if not (archive.parent / "NotoSansTC-Regular.ttf").is_file():
        fail("%s has no NotoSansTC-Regular.ttf" % archive.name)
    archive.unlink()


# A shell reads the third line and is Python then; Python reads a string there. Both ways are used: PortMaster.sh
# runs ./pugwash, and a port may run python3 harbourmaster.
STUB = """#!/bin/sh
# SPDX-License-Identifier: MIT
''''exec python3 "%(program)s" "$@" # '''
# Thimsy: PortMaster's %(name)s is in the system, unpacked and compiled (CU-PORTS-FOLDERS-4).
import os
import sys
os.execvp("python3", ["python3", "%(program)s"] + sys.argv[1:])
"""


def move_programs(release: Path, code: Path, installed: str) -> None:
    for name in KNOWN:
        shutil.move(str(release / name), str(code / name))
        (release / name).write_text(STUB % {"name": name, "program": installed + "/" + name}, encoding="utf-8",
                                    newline="\n")
        (release / name).chmod(0o755)
    # What funcs.txt calls PM_RESOURCE_DIR, for ports: with do_init there control.txt would copy the fonts to the card,
    # 37 MB. mod_Thimsy.txt names this folder instead.
    (release / "resources/do_init").unlink()
    shutil.copytree(release / "resources", code / "resources")
    for font in sorted((code / "pylibs/resources").glob("*.ttf")):
        os.symlink("../pylibs/resources/" + font.name, code / "resources" / font.name)


def main(release: Path, code: Path, installed: str, xzcat: str = "xzcat") -> int:
    for name, lines in KNOWN.items():
        text = (release / name).read_text(encoding="utf-8")
        if any(text.count(line) != 1 for line in lines):
            fail("%s does not unpack its code as this was written for" % name)
    unpack(release / "pylibs.zip", code)
    unpack_fonts(code / FONTS, xzcat)
    for name in LEAVE_OUT:
        shutil.rmtree(code / name)
    if not compileall.compile_dir(code, maxlevels=20, quiet=1, force=True, stripdir=str(code), prependdir=installed,
                                  invalidation_mode=PycInvalidationMode.UNCHECKED_HASH):
        fail("some of the code does not compile")
    move_programs(release, code, installed)
    for path in [code, *code.rglob("*")]:
        path.chmod(0o755 if path.is_dir() else 0o644)
    (release / "pylibs.zip").unlink()
    return 0


if __name__ == "__main__":
    if len(sys.argv) not in (4, 5):
        sys.exit("usage: unpack-code.py RELEASE CODE INSTALLED [XZCAT]")
    sys.exit(main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), *sys.argv[3:]))
