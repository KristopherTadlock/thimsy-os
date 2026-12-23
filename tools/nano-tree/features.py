#!/usr/bin/env python3
"""Nano's feature table (docs/android-launcher/03-feature-switches.md): nano/features.json says which
platforms have each feature.

  features.py write     write the files made from the table:
                          nano/NanoFeatures.gen.h             the switches shared code reads
                          nano/cmake/features.gen.cmake       the files the Android app leaves out
                          docs/android-launcher/features.md   the table to read
  features.py check     fail if the table has a mistake or one of those files is not current
  features.py settings  print the setting keys of the features one platform lacks (--platform)

The written files are committed: the firmware's build does not run this tool. Fork-only; Python 3.8 or
later, standard library only.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import sys
from typing import Dict, List, Sequence, Tuple

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PLATFORMS = ("firmware", "linux", "android")
TABLE = "nano/features.json"
HEADER = "nano/NanoFeatures.gen.h"
CMAKE = "nano/cmake/features.gen.cmake"
DOC = "docs/android-launcher/features.md"
LISTS = ("caps", "seams", "settings", "sources", "assets", "parity")
PLANNED = "planned: "
_ID = re.compile(r"^[a-z][a-z0-9]*(-[a-z0-9]+)*$")
_KEY = re.compile(r"^[a-z][a-z0-9_.\-]*\*?$")

LICENSE = """Copyright (C) 2026 The Thimsy OS Project

Licensed under the Apache License, Version 2.0 (the "License");
you may not use this file except in compliance with the License.
You may obtain a copy of the License at

     http://www.apache.org/licenses/LICENSE-2.0

Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License."""


def _read(root: str, rel: str) -> str:
    with open(os.path.join(root, *rel.split("/")), encoding="utf-8") as f:
        return f.read()


def load(root: str = ROOT) -> List[Dict]:
    return json.loads(_read(root, TABLE))["features"]


def cap_names(root: str = ROOT) -> List[str]:
    """nanoplat::Cap's values in their order, without Count."""
    body = re.search(r"enum class Cap \{(.*?)\n\};", _read(root, "nano/NanoPlatform.h"), re.S).group(1)
    names = re.findall(r"^\s*([A-Z]\w*)\s*,?\s*$", re.sub(r"//[^\n]*", "", body), re.M)
    return [n for n in names if n != "Count"]


def seam_names(root: str = ROOT) -> List[str]:
    return sorted(n[:-2] for n in os.listdir(os.path.join(root, "nano", "platform", "seams")) if n.endswith(".h"))


def is_on(feature: Dict, platform: str) -> bool:
    return feature["platforms"][platform] == "on"


def off_settings(features: Sequence[Dict], platform: str) -> List[str]:
    return [k for f in features if not is_on(f, platform) for k in f.get("settings", [])]


def off_sources(features: Sequence[Dict], platform: str) -> List[str]:
    return sorted(s for f in features if not is_on(f, platform) for s in f.get("sources", []))


def matches(pattern: str, key: str) -> bool:
    return key.startswith(pattern[:-1]) if pattern.endswith("*") else key == pattern


def problems(features: Sequence[Dict], caps: Sequence[str], seams: Sequence[str]) -> List[str]:
    """What is wrong with the table itself, each in a line."""
    out = []
    seen = set()
    owner: Dict[Tuple[str, str], str] = {}
    for f in features:
        fid = f.get("id", "?")
        if not _ID.match(fid):
            out.append("%s: not a feature name" % fid)
        if fid in seen:
            out.append("%s: listed twice" % fid)
        seen.add(fid)
        if len(f.get("title", "")) < 3:
            out.append("%s: no title" % fid)
        for k in f:
            if k not in ("id", "title", "platforms") + LISTS:
                out.append("%s: unknown field %s" % (fid, k))
        answers = f.get("platforms", {})
        for p in PLATFORMS:
            if p not in answers:
                out.append("%s: no answer for %s" % (fid, p))
            elif answers[p] != "on":
                why = answers[p].get("off", "") if isinstance(answers[p], dict) else ""
                if len(why) < 12:
                    out.append("%s: off for %s without a reason" % (fid, p))
        out += ["%s: unknown platform %s" % (fid, p) for p in answers if p not in PLATFORMS]
        for kind in ("caps", "seams", "settings", "sources"):
            for name in f.get(kind, []):
                if (kind, name) in owner:
                    out.append("%s: %s already belongs to %s" % (fid, name, owner[kind, name]))
                owner[kind, name] = fid
        out += ["%s: not a setting key: %s" % (fid, k) for k in f.get("settings", []) if not _KEY.match(k)]
    for kind, real in (("caps", caps), ("seams", seams)):
        listed = [n for k, n in owner if k == kind]
        out += ["%s belongs to no feature (%s)" % (n, kind) for n in real if n not in listed]
        out += ["%s: there is no such name in %s" % (n, kind) for n in listed if n not in real]
    return out


def constant(fid: str) -> str:
    return "k" + "".join(w.capitalize() for w in fid.split("-"))


def macro(fid: str) -> str:
    return "NANO_HAS_" + fid.replace("-", "_").upper()


def header(features: Sequence[Dict], caps: Sequence[str]) -> str:
    owner = {c: f["id"] for f in features for c in f.get("caps", [])}
    out = ["/*"] + [(" * " + ln).rstrip() for ln in LICENSE.split("\n")] + [" */", ""]
    out += ["// Generated by tools/nano-tree/features.py from nano/features.json; do not edit. Which features this",
            "// build has. Shared code asks about a feature, never about the platform it is on:",
            "//",
            "//     if constexpr (feature::kSwap) { ... }",
            "//",
            "// Where the answer is no, nothing inside has to exist when the program is linked. The NANO_HAS_* names",
            "// are for rows of tables, which need #if.",
            "#ifndef NANO_FEATURES_GEN_H",
            "#define NANO_FEATURES_GEN_H",
            "",
            "#include <string.h>",
            "",
            "// The build names its platform: the firmware's needs nothing, CMake and the host tests' Makefile",
            "// define one of the others.",
            "#if defined(NANO_FEATURES_ANDROID)",
            "#define NANO_FEATURE_PICK(firmware, linux_, android_) android_",
            "#elif defined(NANO_FEATURES_LINUX)",
            "#define NANO_FEATURE_PICK(firmware, linux_, android_) linux_",
            "#else",
            "#define NANO_FEATURE_PICK(firmware, linux_, android_) firmware",
            "#endif",
            "",
            "// The firmware, Linux, the Android app."]
    width = max(len(macro(f["id"])) for f in features)
    for f in features:
        out.append("#define %s NANO_FEATURE_PICK(%s)  // %s"
                   % (macro(f["id"]).ljust(width), ", ".join("1" if is_on(f, p) else "0" for p in PLATFORMS), f["title"]))
    out += ["", "namespace feature {", ""]
    out += ["inline constexpr bool %s = %s;" % (constant(f["id"]), macro(f["id"])) for f in features]
    out += ["",
            "// nanoplat::Cap's values in their order: whether the feature each belongs to is in this build.",
            "inline constexpr bool kCapOn[] = {"]
    out += ["    %s,  // %s" % (constant(owner[c]), c) for c in caps]
    out += ["};",
            "",
            "// The setting keys of the features this build lacks. A * at the end stands for every key that starts so.",
            "inline constexpr const char* kSettingsOff[] = {"]
    for f in features:
        if f.get("settings") and not all(is_on(f, p) for p in PLATFORMS):
            out.append("#if !%s" % macro(f["id"]))
            out += ["    \"%s\"," % k for k in f["settings"]]
            out.append("#endif")
    out += ["    nullptr,",
            "};",
            "",
            "// Whether KEY belongs to a feature this build lacks: its row does not exist.",
            "inline bool settingOff(const char* key) {",
            "    for (const char* const* k = kSettingsOff; *k != nullptr; k++) {",
            "        const size_t n = strlen(*k);",
            "        if ((*k)[n - 1] == '*' ? strncmp(*k, key, n - 1) == 0 : strcmp(*k, key) == 0) return true;",
            "    }",
            "    return false;",
            "}",
            "",
            "}  // namespace feature",
            "",
            "#endif  // NANO_FEATURES_GEN_H",
            ""]
    return "\n".join(out)


def cmake(features: Sequence[Dict]) -> str:
    out = [("# " + ln).rstrip() for ln in LICENSE.split("\n")]
    out += ["",
            "# Generated by tools/nano-tree/features.py from nano/features.json; do not edit. The files of the",
            "# features the Android app lacks. They are not built and get no stubs: shared code that still needs one",
            "# of them fails to link (cmake/android.cmake).",
            "set(NANO_OFF_SOURCES_android"]
    out += ["    " + s for s in off_sources(features, "android")]
    return "\n".join(out) + ")\n"


def doc(features: Sequence[Dict]) -> str:
    out = ["# Features and platforms", "",
           "Written by `tools/nano-tree/features.py write` from `nano/features.json`. Do not edit this file.", ""]
    on = {p: sum(is_on(f, p) for f in features) for p in PLATFORMS}
    planned = [f for f in features if not is_on(f, "android") and f["platforms"]["android"]["off"].startswith(PLANNED)]
    out += ["%d features. The firmware has %d, Linux %d and the launcher %d. The launcher gets %d more, marked "
            "*planned* with their pull request."
            % (len(features), on["firmware"], on["linux"], on["android"], len(planned)), "",
            "| Feature | Firmware | Linux | Launcher |", "|---|---|---|---|"]
    for f in features:
        cells = ["yes" if is_on(f, p) else
                 ("*%s*" if f["platforms"][p]["off"].startswith(PLANNED) else "no: %s") % f["platforms"][p]["off"]
                 for p in PLATFORMS]
        out.append("| %s | %s |" % (f["title"], " | ".join(cells)))
    return "\n".join(out) + "\n"


def generated(root: str = ROOT) -> Dict[str, str]:
    features = load(root)
    return {HEADER: header(features, cap_names(root)), CMAKE: cmake(features), DOC: doc(features)}


def main(argv: Sequence[str] = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("command", choices=["write", "check", "settings"])
    ap.add_argument("--platform", choices=PLATFORMS, default="android")
    a = ap.parse_args(argv)
    if a.command == "settings":
        print("\n".join(off_settings(load(), a.platform)))
        return 0
    bad = problems(load(), cap_names(), seam_names())
    if not bad:
        for rel, text in generated().items():
            path = os.path.join(ROOT, *rel.split("/"))
            if a.command == "write":
                with open(path, "w", encoding="utf-8", newline="\n") as f:
                    f.write(text)
            elif not os.path.isfile(path) or _read(ROOT, rel) != text:
                bad.append("%s is not current: run tools/nano-tree/features.py write" % rel)
    for b in bad:
        print("features: " + b, file=sys.stderr)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
