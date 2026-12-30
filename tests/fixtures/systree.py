"""Fake /system trees for the mods: the 1.2 base (setup.sh lists every step) and the 1.4.4 Nano base
(apps.list and post-install hooks). Only what the offline mods touch is there."""
import io
import json
import os
import re
import subprocess
import tarfile
import zipfile

from tests import util

# The stock PPSSPP and RetroArch binds, set for the buttons' print (Android key codes), and
# PPSSPP's hotkeys on the trigger keys (10-104/10-105) beside the trigger axes.
CONTROLS_INI = """[ControlMapping]
Up = 10-19
Down = 10-20
Circle = 10-96
Cross = 10-97
Square = 10-100
Triangle = 10-99
Start = 10-108
Fast-forward = 10-4036,10-105,1-62
Pause = 10-4034,10-104
"""

SETUP_12 = """#!/system/bin/sh
echo "Installing RetroArch."
pm install /system/etc/RetroArch_aarch64.apk

echo "Installing Aurora Store." && \\
pm install /system/etc/AuroraStore_4.6.2.apk

echo "Installing added apps."
pm install /system/etc/dolphin-master-2609-197.apk
pm install /system/etc/ARMSX2-2.9.2.apk
pm install /system/etc/scummvm-2026.3.0.apk

echo "Granting read/write permissions to RetroArch."
pm grant com.retroarch.aarch64 android.permission.WRITE_EXTERNAL_STORAGE

echo "Granting permissions to applications."
pm grant org.ppsspp.ppsspp android.permission.WRITE_EXTERNAL_STORAGE
echo "Done."
"""

# The 1.4.4 base's setup.sh: a script that runs (setup_sandbox).
SETUP_NANO = util.slurp(os.path.join(util.TESTS, "fixtures", "setup_nano.sh"), text=True)

APPS_LIST = """# display name | package | source | condition | post-install hook
RetroArch|com.retroarch.aarch64|/system/etc/RetroArch_aarch64.apk||post_retroarch
PPSSPP|org.ppsspp.ppsspp|/system/etc/ppsspp_1.20.3.apk||post_ppsspp
Flycast|com.flycast.emulator|/system/etc/flycast-release.apk||post_flycast
Dolphin GameCube and Wii emulator|org.dolphinemu.dolphinemu|/system/etc/dolphin-master-2609-197.apk||
ARMSX2 PS2 emulator|com.armsx2|/system/etc/ARMSX2-2.9.2.apk||
"""


def write(path, data, mode=0o644):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data.encode() if isinstance(data, str) else data)
    os.chmod(path, mode)


def tar_bytes(files):
    """A tar of FILES {name: data or None for a folder}, owned like an app's payload."""
    out = io.BytesIO()
    with tarfile.open(fileobj=out, mode="w", format=tarfile.GNU_FORMAT) as t:
        for name, data in files.items():
            info = tarfile.TarInfo(name)
            info.uid = info.gid = 10059
            info.uname = info.gname = "u0_a59"
            info.mtime = 1700000000
            if data is None:
                info.type, info.mode = tarfile.DIRTYPE, 0o2770
                t.addfile(info)
            else:
                info.size, info.mode = len(data), 0o660
                t.addfile(info, io.BytesIO(data))
    return out.getvalue()


def payload(path, files):
    """Writes FILES as a payload compressed the way PATH's name says."""
    raw = tar_bytes(files)
    tool = {".zst": ["zstd", "-q", "-c"], ".xz": ["xz", "-c"], ".gz": ["gzip", "-n", "-c"]}[os.path.splitext(path)[1]]
    write(path, subprocess.run(tool, input=raw, capture_output=True, check=True).stdout)


def read_payload(path):
    """{name: data or None} of a payload."""
    tool = {".zst": ["zstd", "-q", "-dc"], ".xz": ["xz", "-dc"], ".gz": ["gzip", "-dc"]}[os.path.splitext(path)[1]]
    raw = subprocess.run(tool + [path], capture_output=True, check=True).stdout
    with tarfile.open(fileobj=io.BytesIO(raw)) as t:
        return {m.name: (t.extractfile(m).read() if m.isfile() else None) for m in t}


# An adrenotools driver pack's meta.json, in the form Dolphin reads (schema 1).
MALISX2_META = {"schemaVersion": 1, "name": "malisx2", "author": "bmdhacks", "packageVersion": "0.7.1",
                "vendor": "ARM", "driverVersion": "0.7.1", "minApi": 29, "description": "Vulkan for Mali GPUs",
                "libraryName": "libvulkan_malisx2.so"}


def malisx2_zip(path, meta=None):
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("meta.json", json.dumps(MALISX2_META if meta is None else meta))
        z.writestr("libvulkan_malisx2.so", b"\x7fELF fake driver")
        z.writestr("README.md", "not extracted")


def added_apps():
    """[{"kind": "apk" or "file", "file": ..., "name": ..., ...}] of mods/added-apps.txt, in its order."""
    out = []
    for line in util.slurp(os.path.join(util.MODS, "added-apps.txt"), text=True).splitlines():
        if line.startswith(("apk ", "file ")):
            kind, file, *fields = re.split(r" {2,}", line.strip())
            out.append({"kind": kind, "file": file, **dict(f.split("=", 1) for f in fields)})
    return out


def build(system, nano, setup=None):
    """Writes a fake /system at SYSTEM: the 1.4.4 (Nano) base when NANO, with SETUP as its setup.sh if
    given, else the 1.2 base."""
    version = "GammaOS_Next_v1.4.4" if nano else "GammaOS_Next_Full_v1.2"
    write(f"{system}/build.prop", f"""# begin build properties
ro.build.user=someone
ro.build.host=their-machine
ro.lineage.version={version}
ro.lineage.display.version={version}
ro.product.system.model=RG Cube
""")
    write(f"{system}/product/etc/build.prop", "ro.product.product.name=cube\n")
    for overlay in ("IconPackCircularAndroid", "IconShapeSquircle", "FontNotoSerifSource",
                    "DisplayCutoutEmulationTall", "NavigationBarModeGestural", "ThemedIconsOverlay"):
        write(f"{system}/product/overlay/{overlay}/{overlay}.apk", overlay)
    media = f"{system}/product/media" if nano else f"{system}/media"
    write(f"{media}/bootanimation.zip", b"PK stock animation")
    os.symlink("bootanimation.zip", f"{media}/bootanimation-dark.zip")
    write(f"{system}/etc/RetroArch_aarch64.apk", "ra")
    write(f"{system}/etc/ARMSX2-2.9.2.apk", "armsx2")
    write(f"{system}/etc/dolphin-master-2609-197.apk", "dolphin")
    malisx2_zip(f"{system}/etc/malisx2-0.7.1.zip")
    ppsspp = {"sdcard/PSP": None, "sdcard/PSP/SYSTEM": None,
              "sdcard/PSP/SYSTEM/controls.ini": CONTROLS_INI.encode(),
              "sdcard/PSP/SYSTEM/ppsspp.ini": b"[General]\n",
              "data/data/org.ppsspp.ppsspp": None}
    payload(f"{system}/etc/ppsspp.tar.zst" if nano else f"{system}/etc/ppsspp.tar.xz", ppsspp)
    if nano:
        flycast = "sdcard/Android/data/com.flycast.emulator"
        payload(f"{system}/etc/flycast.tar.zst", {
            flycast: None, f"{flycast}/files": None, f"{flycast}/files/emu.cfg": b"[config]\nSh4Clock = 100\n",
            f"{flycast}/files/data/vulkan_pipeline.cache": b"someone's cache"})
        write(f"{system}/bin/setup.sh", setup or SETUP_NANO, 0o755)
        write(f"{system}/etc/gammaos/apps.list", APPS_LIST)
        os.makedirs(f"{system}/etc/nano_xmb/audio")
        os.makedirs(f"{system}/etc/nano_xmb/buttonmap")
        write(f"{system}/etc/nano_esde_themes/slate-es-de.zip", b"PK stock theme")
    else:
        write(f"{system}/bin/setup.sh", SETUP_12, 0o755)
    return system
