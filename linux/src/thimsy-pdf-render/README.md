# thimsy-pdf-render

Draws PDF game manuals for Nano's manual viewer on Linux (CU-PDF; `linux/docs/manuals.md`). Android
draws them with PDFium inside Nano; Linux has no PDFium package, and Poppler, which Buildroot has, is
GPL, so it runs in this separate program (decisions A63, OA-43).

- **One process per open manual.** Nano (`nano/platform/linux/Pdf.cpp`) starts
  `/usr/libexec/thimsy/thimsy-pdf-render <file>` when the viewer opens a PDF, with standard input and
  output on a socket, and ends it when the viewer closes. The document stays open in between, so a
  page turn draws one page and does not parse the file again.
- **The protocol** is plain lines, then raw pixels for a page (`src/core/Protocol.h`;
  `linux/docs/manuals.md`, "The helper's protocol"). Nano picks every page's size; the helper never
  draws larger than 4096 x 4096.
- **Cheap to lose.** At start it caps its own address space (768 MiB), asks the OOM killer to take it
  first and ignores SIGPIPE. A damaged or hostile PDF can cost this process, never Nano; Nano then
  shows the page as one that can't be shown.

Layout: `src/core/` is pure (the protocol, the shown size of a rotated page, the argb32 to RGBA copy)
and tested without Poppler (`tests/protocol_test.cpp`); `src/io/PopplerDoc.cpp` is the only file that
names Poppler (`tests/render_test.cpp`, on `tests/data/two-pages.pdf`, which
`tests/data/make_fixture.py` writes); `src/main.cpp` is the request loop.

Licence: the files here are MIT. The installed binary links Poppler and is a GPL combined work
(`NOTICE`). Nothing of Nano (`nano/`, Apache-2.0) is copied or linked (I5): the protocol is written
from its description on both sides.

Build on the host with `nice -n 19 make -C linux/src/thimsy-pdf-render -j1 check` (`render_test` only
where `pkg-config` finds `poppler-cpp`); the image builds it with CMake
(`linux/package/thimsy-pdf-render`), selected by `linux/configs/fragments/features/pdf.fragment`.
