#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""read-timeout.py PYLIBS.ZIP: two lines of the release's pylibs.zip are changed at build time.

util.py (CU-ARCD-APPS-PM-6): PortMaster stays open when a server is slow. Its fetch() takes a
connection that cannot be made as "no answer", but not one that is made and then says nothing for 20
seconds: that error ends the program.
harbour.py (CU-PM-READY-5): Options > Update Ports calls load_info(force_load=True), which does not look
at force_load, so the date seed.py sets would keep Featured Ports and the statistics from ever loading.

Any other text there stops the build, so a new release is looked at again.
"""
import os
import sys
import zipfile

CHANGES = {   # member: (its line, ours)
    "pylibs/harbourmaster/util.py": (b"    except requests.exceptions.ConnectionError as err:\n",
                                     b"    except requests.exceptions.RequestException as err:\n"),
    "pylibs/harbourmaster/harbour.py": (b"        if TIME_SINCE_CHECK < self.INFO_CHECK_INTERVAL:\n",
                                        b"        if TIME_SINCE_CHECK < self.INFO_CHECK_INTERVAL and not force_load:\n"),
}


def main(path: str) -> int:
    tmp = path + ".new"
    with zipfile.ZipFile(path) as old:
        changed = {}
        for member, (was, ours) in CHANGES.items():
            text = old.read(member)
            if text.count(was) + text.count(ours) != 1:
                print("read-timeout.py: %s in %s is not the one this was written for" % (member, path), file=sys.stderr)
                return 1
            if was in text:
                changed[member] = text.replace(was, ours)
        if not changed:
            return 0   # an install that runs again
        with zipfile.ZipFile(tmp, "w") as new:
            for info in old.infolist():
                new.writestr(info, changed.get(info.filename) or old.read(info))
    os.replace(tmp, path)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
