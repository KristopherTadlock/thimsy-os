#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""port-search.py PYLIBS: search by name in PortMaster's lists of ports (CU-PM-SEARCH).

PYLIBS is the release's pylibs.zip, or a folder it was unpacked in. pugsearch.py, beside this file, goes in
as it is; pugscene.py (MIT) loses its own keyboard, which only a debug option opened and whose text went
nowhere, and calls ours in the lists and in what the filters count; the default theme places the text above
the keys. Run before anything of it is compiled.

Any other text there stops the build and changes nothing, so a new release is looked at again.
"""
import hashlib
import os
import sys
import zipfile
from pathlib import Path

SCENES = "pylibs/pugscene.py"
THEME = "pylibs/default_theme/theme.json"
SEARCH = "pylibs/pugsearch.py"

# The release's keyboard class, from its first line up to the next class.
KEYBOARD = ("class OnScreenKeyboard(BaseScene):\n", "class FeaturedPortsNavigationScene(BaseScene):\n")
KEYBOARD_SHA256 = "b2855e9fe71c8af08e8a60bb0a766a74fe6798112e946b97567ae615241948f2"
IMPORT = "from pugsearch import OnScreenKeyboard, PortSearch     # Thimsy OS (port-search.py)\n\n\n"

CHANGES = {     # member: (the release's text, how often it is there, ours)
    SCENES: (
        ("class PortListBaseScene():\n", 1, "class PortListBaseScene(PortSearch):\n"),
        ("            reverse=reverse)\n        self.port_list = list(self.all_ports.keys())\n", 1,
         "            reverse=reverse)\n        self.all_ports = self.search_ports(self.all_ports)\n"
         "        self.port_list = list(self.all_ports.keys())\n"),
        ("        self.gui.set_data('ports_list.filters', ', '.join(sorted(self.options['filters'])))\n", 1,
         "        self.gui.set_data('ports_list.filters', self.search_filters())\n        self.search_help()\n"),
        ("            if len(self.options['filters']) == 0:\n                self.gui.set_data(", 1,
         "            if self.search_text:\n"
         "                self.gui.set_data(\"port_info.description\", self.search_none())\n"
         "            elif len(self.options['filters']) == 0:\n                self.gui.set_data("),
        ("            return True\n\n        if events.was_pressed('B'):\n            self.button_back()\n"
         "            self.gui.pop_scene()\n            return True\n\n"
         "        if events.was_pressed('A') and len(self.port_list) > 0:\n", 1,
         "            return True\n\n        if self.search_events(events):\n            return True\n\n"
         "        if events.was_pressed('B'):\n            self.button_back()\n"
         "            self.gui.pop_scene()\n            return True\n\n"
         "        if events.was_pressed('A') and len(self.port_list) > 0:\n"),
        ("len(self.gui.hm.list_ports_names_new(genres", 6, "len(self.list_scene.search_names(genres"),
    ),
    THEME: (
        ("""        "keyboard": {
            "font-size": 30,
            "font-color": "list_text",
            "select-color": "list_selected",
            "inactive-select-color": "list_text",
            "area": [ 0.1, 0.4, 0.9, 1.0 ],
            "barwidth": 40,
""", 1, """        "keyboard_title": {
            "text": "{scene.title}",
            "area": [ 0.05, 0.03, 0.95, 0.12 ],
            "font-size": 22,
            "font-color": "list_selected",
            "align": "center"
        },
        "keyboard_text": {
            "text": "{keyboard.text}",
            "area": [ 0.05, 0.13, 0.95, 0.25 ],
            "fill": "panels",
            "font-size": 28,
            "font-color": "general_font",
            "align": "center"
        },
        "keyboard_hint": {
            "text": "{keyboard.hint}",
            "area": [ 0.05, 0.26, 0.95, 0.34 ],
            "font-size": 18,
            "font-color": "general_font",
            "align": "center"
        },
        "keyboard": {
            "font-size": 30,
            "font-color": "list_text",
            "select-color": "list_selected",
            "inactive-select-color": "list_text",
            "area": [ 0.05, 0.36, 0.95, 0.92 ],
            "item-spacer": 6,
            "barwidth": 40,
"""),
    ),
}


class Refused(Exception):
    pass


def changed(member: str, text: str) -> str:
    """The member's text with our changes; the same text when it has them already."""
    def refuse(what: str) -> None:
        raise Refused("%s is not the one this was written for (%s)" % (member, what))

    if member == SCENES and text.count(IMPORT + KEYBOARD[1]) != 1:
        if any(text.count(line) != 1 for line in KEYBOARD):
            refuse("its keyboard")
        start, end = (text.index(line) for line in KEYBOARD)
        if hashlib.sha256(text[start:end].encode()).hexdigest() != KEYBOARD_SHA256:
            refuse("its keyboard")
        text = text[:start] + IMPORT + text[end:]
    for was, times, ours in CHANGES[member]:
        if text.count(ours) == times:
            continue
        if text.count(ours) or text.count(was) != times:
            refuse(was.strip().splitlines()[0])
        text = text.replace(was, ours)
    return text


def main(path: str) -> int:
    root = Path(path)
    search = Path(__file__).resolve().with_name("pugsearch.py").read_bytes()
    try:
        if root.is_dir():
            new = {m: changed(m, (root / m).read_bytes().decode()).encode() for m in CHANGES}
            for member, data in {**new, SEARCH: search}.items():
                (root / member).write_bytes(data)
            return 0
        with zipfile.ZipFile(root) as old:
            new = {m: changed(m, old.read(m).decode()).encode() for m in CHANGES}
            new[SEARCH] = search
            if all(m in old.namelist() and old.read(m) == data for m, data in new.items()):
                return 0    # a build that runs again
            with zipfile.ZipFile(path + ".new", "w") as out:
                for info in old.infolist():
                    if info.filename != SEARCH:
                        out.writestr(info, new[info.filename] if info.filename in new else old.read(info))
                info = zipfile.ZipInfo(SEARCH, old.getinfo(SCENES).date_time)      # the same zip every time
                info.external_attr = old.getinfo(SCENES).external_attr
                info.compress_type = zipfile.ZIP_DEFLATED
                out.writestr(info, search)
        os.replace(path + ".new", path)
    except (Refused, KeyError, OSError, UnicodeDecodeError) as err:
        print("port-search.py: %s: %s" % (path, err), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
