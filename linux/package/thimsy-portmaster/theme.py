#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""PortMaster in Thimsy's colours (the owner, 2027-01-01): the default theme's layout, with the
Background Colour and Colour chosen in Theme Settings, remade at every PortMaster start so a
change there is followed here.

theme.py CONTROL SHARE   (start, after seed_config, before the GUI) writes CONTROL/themes/thimsy/
from the default theme the image or PortMaster's own update left (SHARE/code/pylibs/default_theme,
CONTROL/pylibs/default_theme, or pylibs.zip in either): its theme.json with only #info and the
colour schemes' pallets (and the button tint) changed, and its other files copied beside it, as
PortMaster looks for a theme's files in the theme's folder first. Nothing of upstream's is kept
in this repository, and a newer PortMaster's layout is followed as it comes.

The settings are Nano's, read as Nano reads them (nano/NanoMenuMinima.cpp minimaSolidBg,
nano/NanoMenuPS3Menu.cpp minimaAccent): persist.gammaos.nano.minima.bg is a hex colour, or
none/black/0/unset for the black canvas; persist.gammaos.nano.ps3xmb.color is a preset index
(0 or anything unreadable is Thimsy Red), the count itself is Custom, whose hex is
persist.gammaos.nano.ps3xmb.color_custom. Text is white on a dark background and near-black on
a light one, as in the platform list.

A theme the user chose in PortMaster is theirs: config/config.json's theme is pointed at thimsy
only while it is unset, default_theme or thimsy already. The folder is remade either way, so
choosing Thimsy in PortMaster's Options shows the current colours. Any failure leaves
PortMaster to start as it would have: a config left pointing at a thimsy theme that could not
be made is put back to default_theme, and the exit is not zero for start to log.
"""
import json
import os
import shutil
import sys
import zipfile
from pathlib import Path

THEME = "thimsy"
# The Colour presets' saturated colours (kPs3ColorOpts in nano/NanoMenuPS3Menu.cpp, its
# sr/sg/sb), index 0 being Thimsy Red (menuaccent::kOriginal in nano/NanoMenuAccent.h).
ACCENTS = (
    (202, 27, 34), (255, 244, 0), (113, 255, 53), (255, 60, 141), (0, 153, 0),
    (170, 74, 255), (0, 194, 176), (0, 38, 217), (255, 0, 255), (255, 138, 42),
    (139, 60, 0), (255, 46, 46), (10, 10, 12), (242, 242, 245), (140, 143, 158),
    (0, 59, 255), (0, 188, 212), (140, 255, 0), (255, 193, 7), (138, 43, 226),
    (220, 20, 60),
)
CUSTOM = len(ACCENTS)   # the Colour index that means the custom hex
PROPS = Path(os.environ.get("THIMSY_PERSIST_PROPS", "/storage/.config/thimsy/persist.props"))


def prop(name: str) -> str:
    """NAME from persist.props, the last line winning, as thimsy_persist reads it; "" for none."""
    try:
        lines = PROPS.read_text(encoding="utf-8", errors="replace").splitlines()
    except OSError:
        return ""
    value = ""
    for line in lines:
        key, eq, rest = line.partition("=")
        if eq and key == name:
            value = rest
    return value


def hex_rgb(text: str):
    """(r, g, b) of a hex colour as Nano parses one (# optional, six digits), else None."""
    text = text[1:] if text.startswith("#") else text
    if len(text) < 6:
        return None
    try:
        value = int(text[:6], 16)
    except ValueError:
        return None
    if any(c not in "0123456789abcdefABCDEF" for c in text[:6]):
        return None
    return value >> 16 & 255, value >> 8 & 255, value & 255


def background() -> tuple:
    """Theme Settings > Background Colour: the hex chosen, black for none/black/0/unset."""
    value = prop("persist.gammaos.nano.minima.bg")
    if value in ("", "none", "black", "0"):
        return 0, 0, 0
    return hex_rgb(value) or (0, 0, 0)


def accent() -> tuple:
    """Theme Settings > Colour: a preset, the custom hex, or Thimsy Red."""
    try:
        index = int(prop("persist.gammaos.nano.ps3xmb.color") or 0)
    except ValueError:
        index = 0
    if index == CUSTOM:
        return hex_rgb(prop("persist.gammaos.nano.ps3xmb.color_custom")) or ACCENTS[0]
    return ACCENTS[index] if 0 < index < CUSTOM else ACCENTS[0]


def dark_text(rgb: tuple) -> bool:
    """Near-black text reads better than white on this colour (menuaccent::darkTextOn)."""
    r, g, b = (c / 255 for c in rgb)
    return 0.2126 * r * r + 0.7152 * g * g + 0.0722 * b * b > 0.2


def mix(a: tuple, b: tuple, toward_b: float) -> list:
    return [round(x + (y - x) * toward_b) for x, y in zip(a, b)]


def pallet(bg: tuple, acc: tuple) -> dict:
    """The default theme's pallet names in the chosen colours: the background and its panels,
    the accent for what is selected and for titles, text that reads on the background."""
    ink = (0, 0, 0) if dark_text(bg) else (255, 255, 255)
    return {
        "background": [*bg, 255],
        "background_fade": [*ink, 85] if ink == (0, 0, 0) else [0, 0, 0, 85],
        "list_text": [*ink, 255],
        "list_selected": [*acc, 255],
        "list_unselectable": [*mix(ink, bg, 0.55), 255],
        "button": mix(bg, ink, 0.14),
        "general_font": list(ink),
        "download_font": list(ink),
        "panels": mix(bg, ink, 0.14),
        "selection-fill": mix(bg, acc, 0.45),
        "secondary-selection-fill": mix(bg, ink, 0.08),
    }


def themed(default: dict, bg: tuple, acc: tuple) -> dict:
    """The default theme with Thimsy's colours: layout, regions and resources untouched."""
    theme = json.loads(json.dumps(default))
    info = theme.setdefault("#info", {})
    info.update(name="Thimsy", creator="Thimsy OS",
                description="PortMaster's default layout in the Background Colour and Colour "
                            "chosen in Thimsy's Theme Settings, remade at every start.")
    ink = [0, 0, 0] if dark_text(bg) else [255, 255, 255]
    schemes = theme.get("#schemes")
    if isinstance(schemes, dict) and schemes:
        for scheme in schemes.values():
            if not isinstance(scheme, dict):
                continue
            if "#pallet" in scheme:
                scheme["#pallet"] = pallet(bg, acc)
            for resource in (scheme.get("#resources") or {}).values():
                if isinstance(resource, dict) and "image-mod" in resource:
                    resource["image-mod"] = ink
    else:
        theme["#pallet"] = pallet(bg, acc)
    return theme


def write(path: Path, text: str) -> None:
    """Whole or not at all, also after a power cut (seed.py's write)."""
    tmp = path.with_name(".%s.thimsy" % path.name)
    try:
        with open(tmp, "w", encoding="utf-8") as f:
            f.write(text)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, path)
    finally:
        tmp.unlink(missing_ok=True)


def default_theme(control: Path, share: Path):
    """(theme.json as a dict, its folder or None, its zip or None): the installed default
    theme, the control folder's own (PortMaster's update) before the image's."""
    for folder in (control / "pylibs" / "default_theme", share / "code" / "pylibs" / "default_theme",
                   share / "PortMaster" / "pylibs" / "default_theme"):
        try:
            return json.loads((folder / "theme.json").read_text(encoding="utf-8")), folder, None
        except (OSError, ValueError):
            continue
    for archive in (control / "pylibs.zip", share / "PortMaster" / "pylibs.zip"):
        try:
            with zipfile.ZipFile(archive) as z:
                return json.loads(z.read("pylibs/default_theme/theme.json")), None, archive
        except (OSError, ValueError, KeyError, zipfile.BadZipFile):
            continue
    raise FileNotFoundError("no default_theme/theme.json in %s or %s" % (control, share))


def copy_resources(folder, archive, into: Path) -> None:
    """The default theme's files beside its theme.json (buttons, sounds, the no-image
    picture), which PortMaster looks for in the theme's folder first."""
    if folder is not None:
        for source in sorted(folder.iterdir()):
            if source.is_file() and source.name not in ("theme.json", "screenshot.png"):
                target = into / source.name
                if not target.exists() or target.stat().st_size != source.stat().st_size:
                    shutil.copyfile(source, target)
    elif archive is not None:
        with zipfile.ZipFile(archive) as z:
            for name in z.namelist():
                leaf = name.rsplit("/", 1)[-1]
                if name.startswith("pylibs/default_theme/") and leaf and leaf not in ("theme.json", "screenshot.png"):
                    target = into / leaf
                    data = z.read(name)
                    if not target.exists() or target.stat().st_size != len(data):
                        target.write_bytes(data)


def config_theme(control: Path):
    """(the config as a dict or None, its theme or None)."""
    try:
        config = json.loads((control / "config" / "config.json").read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None, None
    return (config, config.get("theme")) if isinstance(config, dict) else (None, None)


def point_config(control: Path, theme: str) -> None:
    config, _ = config_theme(control)
    config = dict(config or {})
    if config.get("theme") != theme:
        config["theme"] = theme
        (control / "config").mkdir(parents=True, exist_ok=True)
        write(control / "config" / "config.json", json.dumps(config, indent=4, sort_keys=True))


def make(control: Path, share: Path) -> None:
    default, folder, archive = default_theme(control, share)
    into = control / "themes" / THEME
    into.mkdir(parents=True, exist_ok=True)
    copy_resources(folder, archive, into)
    write(into / "theme.json", json.dumps(themed(default, background(), accent()), indent=4))
    _, chosen = config_theme(control)
    if chosen in (None, "", "default_theme", THEME):
        point_config(control, THEME)


def main(argv: list) -> int:
    if len(argv) != 2:
        sys.exit("usage: theme.py CONTROL SHARE")
    control, share = Path(argv[0]), Path(argv[1])
    try:
        make(control, share)
    except Exception as e:
        # PortMaster still starts: not on a thimsy theme that is not there whole.
        try:
            if config_theme(control)[1] == THEME and not (control / "themes" / THEME / "theme.json").exists():
                point_config(control, "default_theme")
        except Exception:
            pass
        print("theme.py: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
