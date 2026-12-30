#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""read-timeout.py PYLIBS.ZIP: a few lines of the release's pylibs.zip are changed at build time.

util.py (CU-ARCD-APPS-PM-6): PortMaster stays open when a server is slow. Its fetch() takes a
connection that cannot be made as "no answer", but not one that is made and then says nothing for 20
seconds: that error ends the program.
harbour.py (CU-PM-READY-5): Options > Update Ports calls load_info(force_load=True), which does not look
at force_load, so the date seed.py sets would keep Featured Ports and the statistics from ever loading.
harbour.py (CU-W40-D10-10): PortMaster's own update writes through the links portmaster-prepare makes to the
image's tools, which cannot be written, and ends there with half of its files. The link goes first.
source.py (CU-W40-D10-8): one line in the log with the number of ports that have no picture, not one for each.
The image has none of the pictures, so that was about 1600 lines, 2 seconds on the RG ARC-D at every start.

Any other text there stops the build, so a new release is looked at again.
"""
import os
import sys
import zipfile

CHANGES = {   # member: [(its text, ours, how many times)]
    "pylibs/harbourmaster/util.py": [
        (b"    except requests.exceptions.ConnectionError as err:\n",
         b"    except requests.exceptions.RequestException as err:\n", 1)],
    "pylibs/harbourmaster/harbour.py": [
        (b"        if TIME_SINCE_CHECK < self.INFO_CHECK_INTERVAL:\n",
         b"        if TIME_SINCE_CHECK < self.INFO_CHECK_INTERVAL and not force_load:\n", 1),
        (b"                    zf.extract(file_info, path=self.tools_dir)\n",
         b"                    dest_file.is_symlink() and dest_file.unlink()\n"
         b"                    zf.extract(file_info, path=self.tools_dir)  # not through Thimsy's links\n", 1)],
    "pylibs/harbourmaster/source.py": [   # the same loop for each of the two kinds of list
        (b"        for port_name in (all_ports - seen_ports):\n"
         b"            logger.warning(f\"Port image {port_name}: missing.\")\n",
         b"        if all_ports - seen_ports:\n"
         b"            logger.warning(f\"Port images: {len(all_ports - seen_ports)} missing.\")\n", 2)],
}


def main(path: str) -> int:
    tmp = path + ".new"
    with zipfile.ZipFile(path) as old:
        changed = {}
        for member, changes in CHANGES.items():
            text = before = old.read(member)
            for was, ours, times in changes:
                if text.count(was) + text.count(ours) != times:
                    print("read-timeout.py: %s in %s is not the one this was written for" % (member, path),
                          file=sys.stderr)
                    return 1
                text = text.replace(was, ours)
            if text != before:
                changed[member] = text
        if not changed:
            return 0   # an install that runs again
        with zipfile.ZipFile(tmp, "w") as new:
            for info in old.infolist():
                new.writestr(info, changed.get(info.filename) or old.read(info))
    os.replace(tmp, path)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
