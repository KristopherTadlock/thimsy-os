#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The ScreenScraper developer credentials of a Linux image build (decision OA-59).

Usage:
  ss_creds.py prepare --repo REPO --out FILE [--creds FILE] [--not-under DIR ...]

linux/build.sh runs "prepare" before Buildroot. It finds the credentials file,
the gitignored keys/screenscraper_dev.local.txt (devid=, devpassword= and an
optional softname= line):

  --creds FILE           this file; else
  $THIMSY_SS_CREDS       this file (a build from an ext4 clone, which has no
                         keys/, names the Windows checkout's file here); else
  REPO/keys/screenscraper_dev.local.txt

When the file exists, REPO/nano/gen_ss_creds.py, the generator the Android
build runs, turns it into the XOR-obfuscated, split NanoScraperDevCreds.gen.h,
written to FILE (mode 0600, in a directory of mode 0700) and nowhere else: the
generator's own paths are pointed at the credentials file and at a private
temporary directory, so it neither writes into nano/ nor touches a file there.
thimsy-nano.mk copies FILE into the extracted Nano source before CMake runs; the
raw file is only read, never copied, and FILE never goes into the repository,
the source tarballs, legal-info or the image. FILE is kept while FILE.inputs
(a hash of the credentials file, the generator and this tool) still matches, so
its random key, and with it Nano, stays the same from one build to the next.
The software name is the file's softname=, or "thimsy-os" (OA-59) when it
has none.

Without the file FILE is removed, so Nano builds without built-in credentials,
as before OA-59; a file named by --creds or $THIMSY_SS_CREDS that does not exist
is an error. Nothing printed holds a credential.

Exit status: 0 the header was written or kept ("ss-creds: present") or there are
no credentials ("ss-creds: absent"); 1 the generator failed; 2 usage, a missing
named file, or FILE in a place it must not be.
"""
from __future__ import annotations

import argparse
import contextlib
import hashlib
import importlib.util
import io
import os
import shutil
import subprocess
import sys
import tempfile

ENV = "THIMSY_SS_CREDS"
DEFAULT_CREDS = os.path.join("keys", "screenscraper_dev.local.txt")
GENERATOR = os.path.join("nano", "gen_ss_creds.py")
HEADER = "NanoScraperDevCreds.gen.h"
SOFTNAME = "thimsy-os"
# Values shorter than this are not looked for in the header: "0x" or a digit
# would match its hex text by chance.
MIN_CHECK = 4


class CredsError(Exception):
    def __init__(self, code, text):
        super().__init__(text)
        self.code = code


def say(text):
    sys.stderr.write("ss-creds: %s\n" % text)


def _inside(path, top):
    path, top = os.path.realpath(path), os.path.realpath(top)
    try:
        return os.path.commonpath([path, top]) == top
    except ValueError:  # another drive on Windows
        return False


def creds_path(repo, given=None, environ=None):
    """(path, named): the credentials file and whether it was named explicitly."""
    environ = os.environ if environ is None else environ
    if given:
        return given, True
    if environ.get(ENV):
        return environ[ENV], True
    return os.path.join(repo, DEFAULT_CREDS), False


def check_out(repo, out, not_under=()):
    """FILE must not be in a tracked or unignored place of the repository, nor
    under a directory build.sh packs from (--not-under)."""
    if os.path.basename(out) != HEADER:
        raise CredsError(2, "--out must name a file called %s" % HEADER)
    for d in not_under:
        if _inside(out, d):
            raise CredsError(2, "--out is under %s, which the build packs or publishes" % d)
    if _inside(out, repo):
        rel = os.path.relpath(os.path.realpath(out), os.path.realpath(repo))
        if rel.split(os.sep)[0] in ("nano", "libthimsy", "linux", "keys"):
            raise CredsError(2, "--out is inside the repository's %s/" % rel.split(os.sep)[0])
        r = subprocess.run(["git", "-C", repo, "check-ignore", "-q", "--no-index", rel.replace(os.sep, "/")],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if r.returncode != 0:
            raise CredsError(2, "--out is inside the repository and not ignored by git")


def load_generator(path):
    spec = importlib.util.spec_from_file_location("thimsy_gen_ss_creds", path)
    if spec is None or spec.loader is None:
        raise CredsError(1, "cannot load %s" % path)
    mod = importlib.util.module_from_spec(spec)
    # No __pycache__ in nano/: nothing of this tool is written there.
    old = sys.dont_write_bytecode
    sys.dont_write_bytecode = True
    try:
        spec.loader.exec_module(mod)
    finally:
        sys.dont_write_bytecode = old
    for name in ("SRC", "OUT", "HERE", "read_creds", "main"):
        if not hasattr(mod, name):
            raise CredsError(1, "%s has no %s: its interface changed, update linux/tools/ss_creds.py"
                             % (path, name))
    return mod


def generate(generator, creds, out):
    """Run the generator with its paths pointed at CREDS and a private
    directory, then move the header to OUT. Returns the values read, for the
    plaintext check."""
    mod = load_generator(generator)
    read = mod.read_creds
    seen = {}

    def read_creds(path):
        vals = read(path)
        if not vals.get("softname"):
            vals["softname"] = SOFTNAME
        seen.update(vals)
        return vals

    out_dir = os.path.dirname(os.path.abspath(out))
    tmp = tempfile.mkdtemp(prefix=".ss-creds-", dir=out_dir)
    try:
        os.chmod(tmp, 0o700)
        mod.SRC = creds
        mod.OUT = os.path.join(tmp, HEADER)
        mod.HERE = tmp  # it touches the sources here that use the header: none
        mod.read_creds = read_creds
        argv = sys.argv
        sys.argv = [generator]
        try:
            with contextlib.redirect_stdout(io.StringIO()):
                mod.main()
        except SystemExit as e:
            if e.code not in (None, 0):
                # The generator's messages name the file, never a value.
                raise CredsError(1, "nano/gen_ss_creds.py failed: %s" % e.code)
        finally:
            sys.argv = argv
        if not os.path.isfile(mod.OUT):
            raise CredsError(1, "nano/gen_ss_creds.py wrote no header")
        with open(mod.OUT, "r", encoding="utf-8") as f:
            text = f.read()
        if "NANO_SS_HAVE_DEV_CREDS" not in text:
            raise CredsError(1, "nano/gen_ss_creds.py wrote a header without NANO_SS_HAVE_DEV_CREDS")
        for key in ("devid", "devpassword"):
            v = seen.get(key, "")
            if len(v) >= MIN_CHECK and v in text:
                raise CredsError(1, "the generated header holds %s in plain text" % key)
        os.chmod(mod.OUT, 0o600)
        os.replace(mod.OUT, out)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def prepare(repo, out, creds=None, not_under=(), environ=None):
    """Returns "present" or "absent"."""
    repo = os.path.abspath(repo)
    out = os.path.abspath(out)
    check_out(repo, out, not_under)
    path, named = creds_path(repo, creds, environ)
    if not os.path.isfile(path):
        if named:
            raise CredsError(2, "the credentials file %s does not exist" % path)
        for p in (out, out + ".inputs"):
            if os.path.lexists(p):
                os.remove(p)
        return "absent"
    generator = os.path.join(repo, GENERATOR)
    if not os.path.isfile(generator):
        raise CredsError(1, "%s is missing" % generator)
    out_dir = os.path.dirname(out)
    os.makedirs(out_dir, exist_ok=True)
    os.chmod(out_dir, 0o700)
    stamp = inputs_stamp(path, generator)
    side = out + ".inputs"
    if os.path.isfile(out) and os.path.isfile(side):
        with open(side, encoding="ascii") as f:
            if f.read().split() == [stamp, header_hash(out)]:
                return "present"
    generate(generator, path, out)
    with open(side, "w", encoding="ascii") as f:
        f.write("%s\n%s\n" % (stamp, header_hash(out)))
    os.chmod(side, 0o600)
    return "present"


def header_hash(out):
    """The kept header's own hash: one that was cut short or edited is made again."""
    with open(out, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def inputs_stamp(creds, generator):
    """A hash of what the header is made from: the credentials file's path and
    contents, the generator and this tool. The header is kept while it matches,
    so its random key (and Nano) stays the same; any other file, or a changed
    one, makes it again. Only the hash is stored, never a value."""
    h = hashlib.sha256()
    h.update(os.path.abspath(creds).encode("utf-8") + b"\0")
    for p in (creds, generator, os.path.abspath(__file__)):
        with open(p, "rb") as f:
            h.update(f.read())
        h.update(b"\0")
    return h.hexdigest()


def main(argv=None):
    ap = argparse.ArgumentParser(prog="ss_creds.py", description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("prepare")
    p.add_argument("--repo", required=True)
    p.add_argument("--out", required=True)
    p.add_argument("--creds")
    p.add_argument("--not-under", action="append", default=[])
    args = ap.parse_args(argv)
    try:
        state = prepare(args.repo, args.out, args.creds, args.not_under)
    except CredsError as e:
        say(str(e))
        return e.code
    if state == "absent":
        say("absent: no %s (or $%s); Nano builds without built-in ScreenScraper developer credentials"
            % (DEFAULT_CREDS.replace(os.sep, "/"), ENV))
    else:
        say("present: the obfuscated %s is ready for thimsy-nano" % HEADER)
    print("ss-creds: %s" % state)
    return 0


if __name__ == "__main__":
    sys.exit(main())
