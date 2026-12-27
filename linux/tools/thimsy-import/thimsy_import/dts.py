"""Device-tree facts: model strings and rocknix-joypad settings.

Read from ROCKNIX's out-of-tree device trees (devices/<FAMILY>/linux/dts/<vendor>/), from
device trees that ROCKNIX's patches add as new files, and optionally from a kernel tree
(--kernel-src). Text is scanned, not compiled: `#include "x.dts"` is followed inside the
same directory only, and the last value seen wins (a board file overrides what it
includes). That is enough for `joypad-name` and the joypad's invert-abs* flags; `model` is
read from the root node alone, since a sound card's node has a `model` of its own.
"""

from __future__ import annotations

import re
from collections import OrderedDict

_INCLUDE = re.compile(r'^\s*#include\s+"([^"]+)"', re.M)
# Comments, a root node's opening, other braces, a `model` property (not `rockchip,model`), strings.
_TOKEN = re.compile(r'/\*.*?\*/|//[^\n]*|(?P<root>/\s*\{)|(?P<brace>[{}])'
                    r'|(?<![\w,.+?#-])model\s*=\s*"(?P<model>[^"]+)"\s*;|"[^"]*"', re.S)
_JOYNAME = re.compile(r'^\s*joypad-name\s*=\s*"([^"]+)"\s*;', re.M)
_INVERT = re.compile(r"^\s*invert-abs(x|y|rx|ry)\s*;", re.M)
_AMUX = re.compile(r"^\s*amux-count\s*=\s*<(\d+)>\s*;", re.M)
_COMPAT = re.compile(r'^\s*compatible\s*=\s*"(rocknix-[a-z0-9-]*joypad)"', re.M)
_REF = re.compile(r"^\s*&joypad\s*\{", re.M)


class DtsSource:
    """Device-tree text by file name, from one directory or from patches."""

    def __init__(self):
        self.files: "OrderedDict[str, tuple]" = OrderedDict()   # name -> (text, origin)

    def add(self, name: str, text: str, origin: str):
        self.files.setdefault(name, (text, origin))

    def expanded(self, name: str, depth: int = 0) -> str | None:
        if name not in self.files or depth > 8:
            return None
        text = self.files[name][0]
        parts = []
        for inc in _INCLUDE.findall(text):
            sub = self.expanded(inc.rsplit("/", 1)[-1], depth + 1)
            if sub:
                parts.append(sub)
        parts.append(text)
        return "\n".join(parts)


def root_model(text: str) -> str | None:
    """The last `model` set directly in a root node, `/ { ... };`."""
    depth, in_root, model = 0, False, None
    for m in _TOKEN.finditer(text):
        if m.group("root") or m.group("brace") == "{":
            if depth == 0:
                in_root = bool(m.group("root"))
            depth += 1
        elif m.group("brace"):
            depth = max(0, depth - 1)
        elif m.group("model") and depth == 1 and in_root:
            model = m.group("model")
    return model


def facts(text: str) -> "OrderedDict[str, object]":
    out: "OrderedDict[str, object]" = OrderedDict()
    model = root_model(text)
    if model:
        out["model"] = model
    joy = _COMPAT.findall(text)
    names = _JOYNAME.findall(text)
    if joy or names or _REF.search(text):
        jp = OrderedDict()
        if joy:
            jp["driver"] = joy[-1]
        if names:
            jp["name"] = names[-1]
        inv = sorted(set(_INVERT.findall(text)), key=["x", "y", "rx", "ry"].index)
        jp["invert"] = inv
        amux = _AMUX.findall(text)
        if amux:
            jp["amux_count"] = int(amux[-1])
        out["joypad"] = jp
    return out


def joypad_names_in_patch(data: bytes) -> list:
    """joypad-name values a patch adds (on its + lines), new file or not."""
    return re.findall(r'^\+\s*joypad-name\s*=\s*"([^"]+)"\s*;', data.decode("utf-8", errors="replace"), re.M)


def from_patch(data: bytes) -> list:
    """[(dts file name, text)] for device trees a patch creates: `--- /dev/null`, or `diff -N`'s
    `--- linux.orig/<path>` with a hunk of `@@ -0,0`."""
    out = []
    text = data.decode("utf-8", errors="replace").splitlines()
    i = 0
    while i < len(text):
        if text[i].startswith("--- ") and i + 2 < len(text) and text[i + 1].startswith("+++ ") \
                and text[i + 2].startswith("@@ -0,0 "):
            path = text[i + 1][4:].split("\t")[0].strip()
            i += 2
            body = []
            while i < len(text) and not text[i].startswith("diff ") and not text[i].startswith("--- "):
                line = text[i]
                if line.startswith("+"):
                    body.append(line[1:])
                i += 1
            if re.search(r"/boot/dts/.+\.dtsi?$", path):
                out.append((path.rsplit("/", 1)[-1], "\n".join(body) + "\n"))
            continue
        i += 1
    return out
