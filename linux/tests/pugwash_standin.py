# SPDX-License-Identifier: MIT
"""PortMaster's own program with a stand-in for the screen and the controller, for test_portmaster_search.py.

The release's pugscene.py, pySDL2gui.py, pugtheme.py and harbourmaster run as they are (after port-search.py);
of pugwash, a script that starts at once, the methods named in METHODS are taken. Only sdl2 is made up: a text
is as wide as its letters, nothing is drawn, and buttons and keys are given by the test.
"""
from __future__ import annotations

import ast
import gettext
import itertools
import json
import os
import sys
import types
from pathlib import Path

METHODS = ("set_port_info", "get_port_image", "set_data", "get_data", "format_data", "scene_list", "all_scenes",
           "push_scene", "pop_scene")


class Sdl(types.ModuleType):
    """sdl2 and its parts: every constant is a number of its own, every function does nothing and gives 0."""
    __path__: list = []
    numbers = itertools.count(1000)

    def __getattr__(self, name: str):
        if name.startswith("__"):
            raise AttributeError(name)
        kind, _, rest = name.partition("_")
        value = next(self.numbers) if kind == "SDLK" or rest.isupper() else lambda *a, **k: 0
        setattr(self, name, value)
        return value


class Rect:
    def __init__(self, x=0, y=0, w=0, h=0):
        self.x, self.y, self.w, self.h = x, y, w, h


class Event(types.SimpleNamespace):
    pass


class Texture:
    tx = None

    def __init__(self, _renderer, size):
        self.size = tuple(size)

    def destroy(self) -> None:
        pass


class Font:
    """Letters 0.6 of the size wide and lines 1.2 of it high, about what DejaVu Sans is."""
    def __init__(self, name, *_a):
        self.family_name = name
        self._styles: dict = {}

    def add_style(self, key, size, _color):
        self._styles[key] = size

    def _get_line_size(self, _text, key):
        return 0, int(self._styles[key] * 1.2)

    def render_text(self, text, key, width=None, align="left", line_h=None):
        size = self._styles[key]
        lines = text.split("\n")
        return (width or max(1, int(max(map(len, lines)) * size * 0.6))), int(len(lines) * (line_h or size * 1.2))


class Renderer:
    blendmode = 0

    def __init__(self, size):
        self.logical_size = size
        self.drawn: list = []

    def fill(self, rect, _color=None):
        self.drawn.append(rect)

    draw_rect = fill

    def copy(self, _texture, _src=None, dstrect=None, **_k):
        self.drawn.append(dstrect)


def fake_sdl() -> dict:
    """{module name: stand-in}. sdl2.queue is SDL's queue of events."""
    sdl2, ext, mixer = Sdl("sdl2"), Sdl("sdl2.ext"), Sdl("sdl2.sdlmixer")
    image, renderer = Sdl("sdl2.ext.image"), Sdl("sdl2.ext.renderer")
    sdl2.ext, sdl2.sdlmixer, ext.image, ext.renderer = ext, mixer, image, renderer
    sdl2.sdlgfx = None
    sdl2.SDL_Rect, sdl2.SDL_Event = Rect, Event
    ext.FontTTF, ext.Texture, renderer.Texture = Font, Texture, Texture
    image.load_img = lambda _name: (180, 180)
    sdl2.queue = []
    sdl2.SDL_KEYDOWN, sdl2.SDL_KEYUP, sdl2.SDL_TEXTINPUT = 0x300, 0x301, 0x303

    def peep(event, _number, _action, first, last):
        for waiting in sdl2.queue:
            if first <= waiting.type <= last:
                sdl2.queue.remove(waiting)
                event.__dict__.update(waiting.__dict__)
                return 1
        return 0

    def get_events():
        events, sdl2.queue[:] = list(sdl2.queue), []
        return events
    sdl2.SDL_PeepEvents = peep
    sdl2.SDL_PushEvent = sdl2.queue.append
    ext.get_events = get_events
    return {"sdl2": sdl2, "sdl2.ext": ext, "sdl2.sdlmixer": mixer, "sdl2.ext.image": image,
            "sdl2.ext.renderer": renderer, "sdl2.sdlgfx": None}


def make_gui(code: Path, pugwash: str, hm, size=(640, 480), theme: dict | None = None, renderer=None):
    """PortMaster's window with the menu's layer below. code: the folder pylibs and exlibs are in."""
    import harbourmaster
    import pugscene
    import pugtheme
    import pySDL2gui
    from loguru import logger

    source = next(n for n in ast.parse(pugwash).body if isinstance(n, ast.ClassDef) and n.name == "PortMasterGUI")
    source.body = [n for n in source.body if isinstance(n, ast.FunctionDef) and n.name in METHODS]
    assert len(source.body) == len(METHODS)
    source.bases = [ast.Name("GUI", ast.Load())]
    space = {"GUI": pySDL2gui.GUI, "harbourmaster": harbourmaster, "logger": logger, "_": gettext.gettext}
    exec(compile(ast.fix_missing_locations(ast.Module([source], [])), "pugwash", "exec"), space)

    harbourmaster.device_info("default", override_resolution=size)
    gui = space["PortMasterGUI"].__new__(space["PortMasterGUI"])
    gui.text_data, gui.changed_keys = {}, set()
    pySDL2gui.GUI.__init__(gui, renderer or Renderer(size), pugscene.StringFormatter(gui.text_data))
    gui.sounds = types.SimpleNamespace(play=lambda *a, **k: None, easy_music=lambda *a, **k: None,
                                       load=lambda *a, **k: None)
    gui.hm = hm
    gui.updated = True
    gui.resources.add_path(code / "pylibs" / "resources")
    gui.resources.add_path(code / "pylibs" / "default_theme")
    file = code / "pylibs" / "default_theme" / "theme.json"
    if theme is not None:
        file = code / "theme-of-the-test.json"
        file.write_text(json.dumps(theme))
    gui.theme_data = pugtheme.theme_load(gui, file, "Light Mode")
    gui.scenes = [("root", [pugscene.BlankScene(gui)])]
    for key in ("filters", "total_ports", "filter_ports"):
        gui.set_data("ports_list." + key, "")
    gui.set_port_info(None, {})
    return gui


class Ports:
    """What the scenes ask harbourmaster, answered by its own filtering and sorting."""
    def __init__(self, ports: dict, installed=()):
        import harbourmaster
        self.release = harbourmaster.HarbourMaster
        self.infos = ports
        self._port_attrs_updated = False
        self._all_ports_set = set(ports)
        self._source_port_attrs: dict = {}
        for name, info in ports.items():
            for attr in [*info["attr"]["genres"], *info["attr"]["porter"], *(["rtr"] if info["attr"]["rtr"] else [])]:
                self._source_port_attrs.setdefault(attr.casefold(), set()).add(name)
        self._installed_port_attrs = {"installed": set(installed)}
        self.libs_dir = Path(os.devnull)

    def list_ports_names_new(self, *a, **k):
        return self.release.list_ports_names_new(self, *a, **k)

    def list_ports_new(self, *a, **k):
        return self.release.list_ports_new(self, *a, **k)

    def port_info(self, name, installed=False):
        return self.infos.get(name)

    def porters_list(self):
        return sorted({p for i in self.infos.values() for p in i["attr"]["porter"]})

    def port_images(self, _name):
        return None

    def port_download_size(self, _name):
        return 1


def port(title: str, *genres: str, rtr: bool = True, porter: str = "Someone") -> dict:
    return {"name": title,
            "attr": {"title": title, "genres": list(genres) or ["other"], "rtr": rtr, "porter": [porter],
                     "desc": "", "inst": "", "runtime": []}, "files": None, "source": {}}


def frame(gui, *pressed: str) -> None:
    """One turn of pugwash's loop with these buttons newly pressed; then they are let go."""
    events = gui.events
    events.handle_events()
    for button in pressed:
        events.buttons[button], events.last_buttons[button] = True, False
    for scene in reversed(gui.scenes[-1][1]):
        if scene.do_update(events):
            break
    for _name, scenes in gui.scenes:
        for scene in scenes:
            scene.update_data(gui.changed_keys)
    gui.changed_keys.clear()
    for button in pressed:
        events.buttons[button] = False
    for scene in gui.scenes[-1][1]:
        scene.do_draw()
    gui.clean()


def forget(before: set) -> None:
    """Takes the release's modules out of Python again."""
    for name in set(sys.modules) - before:
        del sys.modules[name]
