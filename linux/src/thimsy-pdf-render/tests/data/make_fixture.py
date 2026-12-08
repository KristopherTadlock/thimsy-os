#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""Writes tests/data/two-pages.pdf, render_test.cpp's fixture (CU-PDF): a two-page PDF 1.4 with no
fonts and no images, so Poppler draws it the same way everywhere.

  page 1  US Letter (612 x 792 points); its left half filled red (1 0 0 rg).
  page 2  a 200 x 100 point MediaBox with /Rotate 90, so it is shown 100 wide and 200 high; the left
          half of the unrotated page filled blue (0 0 1 rg), which the rotation puts at one end.

Deterministic; standard library only, Python 3.8 or later:

    py -3.12 linux/src/thimsy-pdf-render/tests/data/make_fixture.py
"""
import os

HERE = os.path.dirname(os.path.abspath(__file__))


def build():
    page1 = b"1 0 0 rg\n0 0 306 792 re f\n"
    page2 = b"0 0 1 rg\n0 0 100 100 re f\n"
    objs = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 5 0 R /Resources << >> >>",
        b"<< /Type /Page /Rotate 90 /Parent 2 0 R /MediaBox [0 0 200 100] /Contents 6 0 R /Resources << >> >>",
        b"<< /Length %d >>\nstream\n" % len(page1) + page1 + b"endstream",
        b"<< /Length %d >>\nstream\n" % len(page2) + page2 + b"endstream",
    ]
    out = bytearray(b"%PDF-1.4\n")
    offsets = []
    for i, body in enumerate(objs, start=1):
        offsets.append(len(out))
        out += b"%d 0 obj\n" % i + body + b"\nendobj\n"
    xref = len(out)
    out += b"xref\n0 %d\n" % (len(objs) + 1)
    out += b"0000000000 65535 f \n"
    for off in offsets:
        out += b"%010d 00000 n \n" % off
    out += b"trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n" % (len(objs) + 1, xref)
    return bytes(out)


def main():
    with open(os.path.join(HERE, "two-pages.pdf"), "wb") as f:
        f.write(build())


if __name__ == "__main__":
    main()
