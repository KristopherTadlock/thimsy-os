#!/usr/bin/env python3
"""Packs an emulator's first settings (mods/emulator-settings/APP) as the archive first-boot setup unpacks
onto / (mods/26-emulator-settings.sh). The same files always give the same archive.

  emulator_settings.py FOLDER APP OUT.tar

The owners in the archive are only placeholders: setup.sh gives an app's folders to the app after unpacking.
Shared storage keeps no owner of its own.
"""
import io
import os
import sys
import tarfile

MEDIA_RW, EXT_DATA_RW = 1023, 1078
FLYCAST = "sdcard/Android/data/com.flycast.emulator"
PSP = "sdcard/PSP"

# APP: [(folder, mode, group)], [(path, file in FOLDER or None for an empty one, mode, group)]
# The last file of each is the one 26-emulator-settings.sh's hooks look for: it is there once all of it is.
LAYOUT = {
    "flycast": (
        [("data/data/com.flycast.emulator/shared_prefs", 0o771, 0), (FLYCAST, 0o2770, EXT_DATA_RW),
         (f"{FLYCAST}/files", 0o2770, EXT_DATA_RW)],
        [(f"{FLYCAST}/files/emu.cfg", "emu.cfg", 0o660, EXT_DATA_RW),
         ("data/data/com.flycast.emulator/shared_prefs/com.flycast.emulator_preferences.xml",
          "com.flycast.emulator_preferences.xml", 0o660, 0)]),
    "ppsspp": (
        [(PSP, 0o2770, MEDIA_RW)] + [(f"{PSP}/{d}", 0o2770, MEDIA_RW) for d in
                                     ("Cheats", "GAME", "PLUGINS", "PPSSPP_STATE", "SAVEDATA", "SYSTEM", "TEXTURES")],
        # .nomedia: the pictures of saves and texture packs stay out of the gallery.
        [(f"{PSP}/{d}/.nomedia", None, 0o660, MEDIA_RW) for d in
         ("Cheats", "GAME", "PLUGINS", "PPSSPP_STATE", "SAVEDATA", "SYSTEM", "TEXTURES")] +
        [(f"{PSP}/SYSTEM/controls.ini", "controls.ini", 0o660, MEDIA_RW),
         (f"{PSP}/SYSTEM/ppsspp.ini", "ppsspp.ini", 0o660, MEDIA_RW)]),
}


def main():
    if len(sys.argv) != 4 or sys.argv[2] not in LAYOUT:
        sys.exit(__doc__)
    folder, app, out = sys.argv[1:]
    folders, files = LAYOUT[app]
    with tarfile.open(out, "w", format=tarfile.GNU_FORMAT) as tar:
        def add(name, mode, group, data=None):
            info = tarfile.TarInfo(name)
            info.mode, info.gid, info.mtime = mode, group, 1700000000
            if data is None:
                info.type = tarfile.DIRTYPE
                tar.addfile(info)
            else:
                info.size = len(data)
                tar.addfile(info, io.BytesIO(data))
        for name, mode, group in folders:
            add(name, mode, group)
        for name, source, mode, group in files:
            data = b""
            if source:
                with open(os.path.join(folder, source), "rb") as f:
                    data = f.read().replace(b"\r\n", b"\n")
            add(name, mode, group, data)


if __name__ == "__main__":
    main()
