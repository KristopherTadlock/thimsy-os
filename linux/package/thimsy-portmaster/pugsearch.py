# SPDX-License-Identifier: MIT
"""Search by name in PortMaster's lists of ports, and the on-screen keyboard it is typed on.

Not PortMaster's own: Thimsy OS adds this file to the release's pylibs when its image is built
(port-search.py; docs/linux/DECISIONS.md CU-PM-SEARCH). pugscene.py imports it where its own keyboard
class was, so BaseScene is there and the lists, which are PortSearch too, come after it.
"""
import copy
import functools
import gettext
import unicodedata

import sdl2

from pugscene import BaseScene


_ = gettext.gettext

# Letters that Unicode does not take apart into a plain one and its accent.
LETTERS = str.maketrans({"ø": "o", "ł": "l", "đ": "d", "ð": "d", "þ": "th", "æ": "ae", "œ": "oe", "ı": "i"})

# What plain() makes of each ASCII letter: a table is ten times as fast as looking at each, and nearly every
# title is ASCII.
ASCII = {i: chr(i).lower() if chr(i).isalnum() else " " if chr(i).isspace() else None for i in range(128)}


def plain(text):
    """text in small letters, without accents and punctuation: "Pokémon: Half-Life" is "pokemon halflife"."""
    if text.isascii():
        return text.translate(ASCII)

    text = unicodedata.normalize("NFKD", text).casefold().translate(LETTERS)
    return "".join(c if c.isalnum() else " " if c.isspace() else "" for c in text)


def searched(name, info):
    """Where the words of a search are looked for: the port's title and its file name. The line end keeps a
    word from being found half in one and half in the other."""
    title = info["attr"].get("title") or "" if info else ""
    return plain(title) + "\n" + plain(name[:-4] if name.lower().endswith(".zip") else name)


def matching(places, text):
    """The names in places, {name: searched()}, that have every word of text."""
    names = list(places)
    for word in plain(text).split():
        names = [name for name in names if word in places[name]]
    return names


def help_fits(scene):
    """Is the whole button help in its place? The release draws what is too long over the edge."""
    region = scene.tags.get("button_bar")
    if region is None or not region.bar:
        return True
    return region.bar[0][0].x >= region.area.x and region.bar[-1][0].right <= region.area.right


def drop_help(scene, set_buttons, buttons, drop):
    """Takes these buttons out of the help, one after the other, until the rest fits."""
    for button in drop:
        if help_fits(scene):
            break
        if buttons.pop(button, None):
            set_buttons(buttons)


class PortSearch:
    """What a list of ports (PortListBaseScene) gets: Y searches, and START clears while a search is on."""
    LABELS = (12, 6, 0)     # letters of the search in the button help: fewer when they do not fit

    search_from = {}        # the ports before the search
    search_places = {}      # {name: searched()} of every port this list had since its first search
    search_found = frozenset()      # the names in it that match
    search_port = None      # (name, title) of the last port chosen before a search was applied

    list_buttons = {}

    @property
    def search_text(self):
        return self.options.get("search", "")

    def set_buttons(self, key_map):
        self.list_buttons = key_map
        buttons = {**key_map, "Y": _("Search")}
        if not self.port_list:      # A does nothing then, and X only with a filter to take away
            buttons.pop("A", None)
            if not self.options["filters"]:
                buttons.pop("X", None)

        text = self.search_text
        for letters in self.LABELS if text else ():
            short = text if len(text) <= letters else text[:letters].rstrip() + "…"
            buttons["START"] = f"{_('Clear')} “{short}”" if letters else _("Clear")
            super().set_buttons(buttons)
            if help_fits(self):
                return

        super().set_buttons(buttons)
        drop_help(self, super().set_buttons, buttons, "ABX")    # the least needed first

    def search_help(self):
        """The help again, after the list was made anew. The first list is made before there is any help."""
        if self.list_buttons:
            self.set_buttons(self.list_buttons)

    def search_ports(self, ports):
        self.search_from = ports
        if not self.search_text:
            return ports

        self.search_in(ports)
        return {name: info for name, info in ports.items() if name in self.search_found}

    def search_in(self, ports):
        """{name: searched()} of these ports, each made once and none before the first search; and
        search_found brought up to date."""
        if not self.search_places:
            self.search_places = {}     # this list's own
        places = self.search_places
        for name, info in ports.items():
            if name not in places:
                places[name] = searched(name, info)
        self.search_found = frozenset(matching(places, self.search_text))
        return {name: places[name] for name in ports}

    def search_names(self, filters):
        """The names of the ports that have these filters and match the search: what FiltersScene counts."""
        hm = self.gui.hm
        names = hm.list_ports_names_new(filters)
        if not self.search_text:
            return names

        # A search made under a filter has not seen the ports that come back without it.
        new = [name for name in names if name not in self.search_places]
        if new:
            self.search_in({name: hm.port_info(name) or hm.port_info(name, installed=True) for name in new})
        return [name for name in names if name in self.search_found]

    def search_filters(self):
        """For the line that shows the filters: the search is the first of them."""
        text = self.search_text
        return ", ".join(([f"“{text}”"] if text else []) + sorted(self.options["filters"]))

    def search_events(self, events):
        if events.buttons.get("BACK"):
            return False    # with Y a picture of the screen, with START the end of PortMaster

        if events.was_pressed("Y"):
            self.button_activate()
            places = self.search_in(self.options.get("ports", self.search_from))    # a featured list has "ports"
            self.gui.push_scene("search", OnScreenKeyboard(
                self.gui,
                text=self.search_text or getattr(self.gui, "last_search", ""),
                title=_("Search"),
                done=self.search_apply,
                count=lambda text: (len(matching(places, text)), len(places))))
            return True

        if self.search_text and events.was_pressed("START"):
            self.button_back()
            self.search_apply("")
            return True

        return False

    def search_apply(self, text):
        text = " ".join(text.split())
        self.gui.last_search = text
        if not plain(text).strip():
            text = ""       # nothing but punctuation finds everything
        if text == self.search_text:
            return

        port_name = self.selected_port()
        if port_name:       # none in an empty list: then the one before it counts
            self.search_port = port_name, self.all_ports[port_name]["attr"]["title"]

        self.options["search"] = text
        if self.options["mode"] == "featured-ports":
            self.search_featured()
        else:
            self.update_ports()

        self.tags["ports_list"].selected = 0
        if self.search_port and not text:
            self.try_to_select(*self.search_port)       # cleared: the same port among all the others
        self.last_port = self.tags["ports_list"].selected + 1
        self.gui.updated = True

    def search_featured(self):
        """update_ports for a featured list, which is made once and comes without filters and sorting."""
        self.all_ports = self.search_ports(self.options["ports"])
        self.port_list = list(self.all_ports)
        self.tags["ports_list"].list = [
            self.all_ports[name]["attr"]["title"] for name in self.port_list] or [_("NO PORTS")]
        self.gui.set_data("ports_list.filters", self.search_filters())
        self.gui.set_data("ports_list.filter_ports", str(len(self.port_list)))
        if not self.port_list:
            self.gui.set_port_info(None, {})
            self.gui.set_data("port_info.title", _("** NO PORTS FOUND **"))
            self.gui.set_data("port_info.description", self.search_none())
        self.search_help()

    def search_none(self):
        """The description of an empty list."""
        text = _("No port has “{search}” in its name.").format(search=self.search_text)
        if self.options["filters"]:
            text += "\n\n" + _("Try removing some filters.")
        return text


class OnScreenKeyboard(BaseScene):
    """A line of text typed with the D-pad and buttons, or on a real keyboard.

    done(text) is called when it is finished and not when it is cancelled; count(text) gives how many
    ports of how many match, for the line below the text. The theme places the keys ("keyboard"), and may
    place the text ("keyboard_text"); without that the text is the first line above the keys.
    """
    KEYS = ("1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm")
    LENGTH = 28

    helped = None       # was there a text when the button help was made?

    def __init__(self, gui, text="", title=None, done=None, count=None):
        super().__init__(gui)
        self.scene_title = title or _("Search")
        self.done = done
        self.count = count
        self.text = text[:self.LENGTH]
        self.typed = []     # what a real keyboard gave since the last update
        self.held = set()   # its Enter and Escape while they are down

        self.rows = [[(key, functools.partial(self.write, key)) for key in row] for row in self.KEYS]
        self.rows.append([(_("Space"), self.space), (_("Delete"), self.delete), (_("Clear"), self.clear)])
        self.rows.append([(_("Cancel"), self.cancel), (_("Done"), self.finish)])

        theme_section(gui.theme_data)
        self.load_regions("on_screen_keyboard", ["keyboard"])
        self.keyboard = self.tags["keyboard"]
        self.text_line = "keyboard_text" not in self.tags
        # Every row has a chosen key of its own: only the one of the row we are in is to be seen.
        self.keyboard.inactive_select_color = self.keyboard.font_color
        self.keyboard.noselect_color = None

        self.keyboard.reset_options()
        if self.text_line:
            self.keyboard.add_option(None, "")
        self.first = len(self.keyboard.list)
        for number, row in enumerate(self.rows):
            self.keyboard.add_option(number, [self.label(label) for label, _action in row], 0)
        # An empty line that a theme puts before a "section" comes before the rows, never between them.
        self.fit()

        self.row = 2
        self.column = 0.5       # where in its row the key is, for the row above or below
        self.keyboard.list_select(self.first + self.row)
        self.keyboard.bar_select(self.key_at(self.row))

        self.show()

    def show_help(self):
        buttons = {
            "A": _("Select"), "B": _("Delete") if self.text else _("Cancel"), "X": _("Clear"), "Y": _("Space"),
            "START": _("Done"), "SELECT": _("Cancel")}
        self.set_buttons(buttons)
        drop_help(self, self.set_buttons, buttons, "AXY")   # A is plain, the others are keys too

    @staticmethod
    def label(label, chosen=False):
        """A letter gets room around it: the release draws a text that is narrower than high too small.
        The chosen key is in brackets: not every theme gives it a colour of its own."""
        room = " " if len(label) == 1 else ""
        return f"[{room}{label}{room}]" if chosen else f" {room}{label}{room} "

    def fit(self):
        """Smaller keys when the theme's own size does not leave room for all of them."""
        keyboard = self.keyboard
        bar = self.tags.get("button_bar")
        if bar is not None and bar.area.y > keyboard.area.centery:
            keyboard.area.height = min(keyboard.area.height, bar.area.y - keyboard.area.y)

        width = keyboard.area.width - keyboard.borderx * 2
        height = keyboard.area.height - keyboard.bordery * 2
        lines = len(keyboard.list)

        for _try in range(10):
            line = keyboard.itemsize or self.gui.text.line_height(keyboard.font, keyboard.fontsize)
            tall = (int(line * keyboard.lineheight) + keyboard.item_spacer) * lines
            wide = max(
                sum(max(self.gui.text.render_text(
                            self.label(label, True), keyboard.font, keyboard.fontsize).size.width, keyboard.barwidth)
                    + keyboard.barspace for label, _action in row)
                for row in self.rows)
            if (tall <= height and wide <= width) or keyboard.fontsize <= 8:
                break

            scale = min(height / tall, width / wide, 0.97)
            keyboard.fontsize = max(8, keyboard.fontsize * scale)
            keyboard.barwidth = int(keyboard.barwidth * scale)
            keyboard.itemsize = None

    def key_at(self, row):
        return min(int(self.column * len(self.rows[row])), len(self.rows[row]) - 1)

    ## The keys' actions.
    def write(self, text):
        self.text = (self.text + text)[:self.LENGTH]

    def space(self):
        if self.text and not self.text.endswith(" "):
            self.write(" ")

    def delete(self):
        self.text = self.text[:-1]

    def back(self):
        """B: deletes, and with nothing left to delete goes back, as everywhere else in PortMaster."""
        if self.text:
            self.delete()
        else:
            self.cancel()

    def clear(self):
        self.text = ""

    def cancel(self):
        self.close()

    def finish(self):
        if self.done is not None:
            self.done(self.text)
        self.close()

    def close(self):
        self.scene_deactivate()
        self.gui.pop_scene()

    ## The picture.
    def show(self):
        text = self.text + "_"
        hint = ""
        if self.count is not None:
            hint = "{} / {}".format(*self.count(self.text))

        self.gui.set_data("keyboard.text", text)
        self.gui.set_data("keyboard.hint", hint)
        if self.text_line:
            self.keyboard.list[self.first - 1] = f"{text}   ({hint})" if hint else text
        if self.helped != bool(self.text):
            self.helped = bool(self.text)
            self.show_help()
        self.show_key()

    def show_key(self):
        chosen = self.keyboard.bar_selected()
        for number, row in enumerate(self.rows):
            self.keyboard.list[self.first + number] = [
                self.label(label, number == self.row and i == chosen)
                for i, (label, _action) in enumerate(row)]
        self.gui.updated = True

    ## A real keyboard. The release takes its letters for buttons (S is Y), so its events are taken out of
    ## SDL's queue before the release's EventManager reads it, for as long as this scene is the active one.
    def scene_activated(self):
        events = self.gui.events
        events.handle_events = lambda: (self.take_keys(), type(events).handle_events(events))
        self.gui.text.MAX_TEXTURES = 120     # every key is one, and 50 would draw each again every time

    def scene_deactivated(self):
        self.gui.events.__dict__.pop("handle_events", None)
        self.gui.text.__dict__.pop("MAX_TEXTURES", None)

    def take_keys(self):
        # These close the keyboard, so they act when they are let go: a key still down would repeat into the
        # list, where Enter clears the search and Escape ends PortMaster.
        closing = {
            sdl2.SDLK_RETURN: self.finish,
            sdl2.SDLK_KP_ENTER: self.finish,
            sdl2.SDLK_ESCAPE: self.cancel,
            }
        arrows = (sdl2.SDLK_UP, sdl2.SDLK_DOWN, sdl2.SDLK_LEFT, sdl2.SDLK_RIGHT)
        keep = []

        sdl2.SDL_PumpEvents()
        while True:
            event = sdl2.SDL_Event()
            if sdl2.SDL_PeepEvents(event, 1, sdl2.SDL_GETEVENT, sdl2.SDL_KEYDOWN, sdl2.SDL_TEXTINPUT) < 1:
                break

            if event.type == sdl2.SDL_TEXTINPUT:
                text = event.text.text.decode("utf-8", "ignore")
                self.typed.append(functools.partial(self.write, text) if text != " " else self.space)

            elif event.type == sdl2.SDL_KEYDOWN:
                key = event.key.keysym.sym
                if key in closing:
                    self.held.add(key)
                elif key == sdl2.SDLK_BACKSPACE:
                    self.typed.append(self.delete)
                elif key in arrows:
                    keep.append(event)

            elif event.type == sdl2.SDL_KEYUP:
                key = event.key.keysym.sym
                if key in self.held:
                    self.held.remove(key)
                    self.typed.append(closing[key])
                keep.append(event)

        for event in keep:
            sdl2.SDL_PushEvent(event)

    def do_update(self, events):
        before = self.keyboard.bar_selected()
        super().do_update(events)

        typed, self.typed = self.typed, []
        for action in typed:
            action()
            if not self.active:
                return True     # closed

        row = self.keyboard.selected_option()
        keys = len(self.rows[row])
        if row != self.row:
            self.row = row
            self.keyboard.bar_select(self.key_at(row))
            self.show_key()

        else:
            step = 0
            if any(events.was_pressed(key) for key in ("LEFT", "L_LEFT", "R_LEFT")):
                step = -1
            elif any(events.was_pressed(key) for key in ("RIGHT", "L_RIGHT", "R_RIGHT")):
                step = 1
            if step:
                chosen = (before + step) % keys
                self.keyboard.bar_select(chosen)
                self.column = (chosen + 0.5) / keys
                self.show_key()

        for button, action in (
                ("A", self.rows[row][self.keyboard.bar_selected()][1]),
                ("B", self.back),
                ("X", self.clear),
                ("Y", self.space),
                ("START", self.finish),
                ("BACK", self.cancel),
                ):
            if events.was_pressed(button):
                self.button_activate()
                action()
                if not self.active:
                    return True
                typed = True
                break

        if typed:
            self.show()

        return True


def theme_section(theme_data):
    """A theme made without PortMaster's keyboard, or with a section for it that has no keys, gets one from
    its menu of options, as pugtheme.py does for the lists that were added to PortMaster after a theme was
    made."""
    if any(name != "#config" and region.get("tag", name) == "keyboard"
           for name, region in theme_data.get("on_screen_keyboard", {}).items()):
        return

    section = {}
    for name, region in theme_data["option_menu"].items():
        tag = region.get("tag", name)
        if name == "#config":
            continue

        if tag == "option_list":
            region = copy.deepcopy(region)
            for key in ("parent", "tag", "text", "list-header", "pointer", "autoscroll", "select-fill"):
                region.pop(key, None)
            region.update({
                "area": [0.05, 0.1, 0.95, 0.9], "align": "center", "list": [], "options": [],
                "list-section-add-blank": False})
            section["keyboard"] = region

        elif tag == "button_bar" or "text" not in region:
            section[name] = copy.deepcopy(region)

    theme_data["on_screen_keyboard"] = section
