#!/usr/bin/env python3
"""Keep a family's U-Boot bootcmd equal to its boot script.

board/<family>/uboot/boot.cmd is the boot script, one whole command per line
(an "if" closed on its line) with "#" comment lines. U-Boot gets it as its
default bootcmd: board/<family>/uboot/uboot.fragment carries
CONFIG_BOOTCOMMAND, the script's lines without the comments joined with "; "
(the same join tests/test_post_image.py checks), as a Kconfig string ('"' and
'\\' escaped). This tool writes that line, or checks it.

  uboot_bootcmd.py write rk3566    rewrite the CONFIG_BOOTCOMMAND line
  uboot_bootcmd.py check rk3566    exit 1 when the line differs from boot.cmd

Exit codes: 0 ok; 1 the line is stale or missing; 2 usage or input error.
Python 3.8+, standard library only.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

LINUX = Path(__file__).resolve().parents[1]
KEY = "CONFIG_BOOTCOMMAND="


def script_lines(text: str) -> list:
    """The script's commands: every non-blank line that is not a comment."""
    return [x.strip() for x in text.split("\n") if x.strip() and not x.strip().startswith("#")]


def bootcmd(text: str) -> str:
    return "; ".join(script_lines(text))


def kconfig_line(cmd: str) -> str:
    return KEY + '"' + cmd.replace("\\", "\\\\").replace('"', '\\"') + '"'


def paths(linux: Path, family: str):
    d = linux / "board" / family / "uboot"
    return d / "boot.cmd", d / "uboot.fragment"


def expected(linux: Path, family: str) -> str:
    cmd_path, _frag = paths(linux, family)
    text = cmd_path.read_text(encoding="utf-8")
    if "\r" in text:
        raise ValueError("%s has CR line ends" % cmd_path)
    return kconfig_line(bootcmd(text))


def current(frag_text: str) -> "list":
    return [x for x in frag_text.split("\n") if x.startswith(KEY)]


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(prog="uboot_bootcmd.py", description=__doc__.split("\n\n")[0])
    ap.add_argument("action", choices=("write", "check"))
    ap.add_argument("family", help="the board family, e.g. rk3566")
    ap.add_argument("--linux", default=str(LINUX), help="the linux/ tree (default: this tool's)")
    args = ap.parse_args(argv)
    linux = Path(args.linux)
    cmd_path, frag_path = paths(linux, args.family)
    try:
        want = expected(linux, args.family)
        frag = frag_path.read_text(encoding="utf-8")
    except (OSError, ValueError) as e:
        print("uboot_bootcmd.py: %s" % e, file=sys.stderr)
        return 2
    have = current(frag)
    if args.action == "check":
        if have == [want]:
            return 0
        print("uboot_bootcmd.py: %s's CONFIG_BOOTCOMMAND is not %s joined; run: "
              "python3 linux/tools/uboot_bootcmd.py write %s" % (frag_path, cmd_path.name, args.family),
              file=sys.stderr)
        return 1
    if len(have) > 1:
        print("uboot_bootcmd.py: %s has %d CONFIG_BOOTCOMMAND lines" % (frag_path, len(have)),
              file=sys.stderr)
        return 2
    if have:
        new = frag.replace(have[0], want)
    else:
        new = frag + ("" if frag.endswith("\n") or not frag else "\n") + want + "\n"
    if new != frag:
        frag_path.write_bytes(new.encode("utf-8"))
        print("wrote %s" % frag_path)
    return 0


if __name__ == "__main__":
    sys.exit(main())
