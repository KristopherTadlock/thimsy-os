#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""read-timeout.py PYLIBS.ZIP: PortMaster stays open when a server is slow (CU-ARCD-APPS-PM-6).

Its fetch() takes a connection that cannot be made as "no answer", but not one that is made and then
says nothing for 20 seconds: that error ends the program. This changes the one line in the release's
pylibs.zip, at build time; any other text there stops the build, so a new release is looked at again.
"""
import os
import sys
import zipfile

MEMBER = "pylibs/harbourmaster/util.py"
OLD = b"    except requests.exceptions.ConnectionError as err:\n"
NEW = b"    except requests.exceptions.RequestException as err:\n"


def main(path: str) -> int:
    tmp = path + ".new"
    with zipfile.ZipFile(path) as old:
        text = old.read(MEMBER)
        if text.count(NEW) == 1 and OLD not in text:
            return 0   # an install that runs again
        if text.count(OLD) != 1 or NEW in text:
            print("read-timeout.py: %s in %s is not the one this was written for" % (MEMBER, path), file=sys.stderr)
            return 1
        with zipfile.ZipFile(tmp, "w") as new:
            for info in old.infolist():
                data = old.read(info)
                new.writestr(info, data.replace(OLD, NEW) if info.filename == MEMBER else data)
    os.replace(tmp, path)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
