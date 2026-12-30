# Game manuals on Linux

The manual viewer shows a game's manual from ES-DE's downloaded media: Up on the ES-DE game
information page (FEATURE-GAPS E-7; DECISIONS.md CU-PDF). Manuals are PDF files and, as Nano's own
addition, comic book archives with the same name (OA-42): `.cbz` (zip), `.cb7` (7z) and `.cbr` (RAR).
A PDF wins when both exist. Written, uncompiled (OA-36).

The viewer is the same file on both builds, `nano/NanoMenuPdf.cpp`: its worker thread, its page
requests, the four pages it keeps as textures, zoom, panning, touch and buttons. What differs is
who draws a PDF page.

## The parts

| Part | Where | Does |
|---|---|---|
| The viewer | `nano/NanoMenuPdf.cpp` (shared) | Opens a manual on a worker thread, asks for the current page and its neighbours, uploads them. |
| Manual rules | `nano/NanoManual.h` (shared); the code is `rust/crates/nano-core/src/manual.rs` | Which file is a manual, a comic's pages in natural order, page sizes and memory limits. |
| The Pdf seam | `nano/platform/seams/Pdf.h` | Open, page count, draw one page at a size. `pdfPageFit` gives that size on every platform. |
| Android's renderer | `nano/platform/firmware/Pdf.cpp` | PDFium in Nano's process, the calls the viewer made before, moved unchanged. |
| Linux's renderer | `nano/platform/linux/Pdf.cpp` | Starts `thimsy-pdf-render` per open manual and speaks its protocol. |
| `thimsy-pdf-render` (MIT source, GPL binary) | `linux/src/thimsy-pdf-render/`, `/usr/libexec/thimsy/thimsy-pdf-render` | Poppler: opens the PDF once, draws pages on request. |
| Comic pages | `nano/NanoArchive.cpp` (nanoarc), shared; its rules are `rust/crates/nano-core/src/archive.rs` | `.cbz` and `.cb7` through libziparchive and the LZMA SDK on both builds (CU-ARCHIVE). |
| Linux's RAR reader | `nano/platform/linux/ArchiveRar.cpp` | `.cbr` through libarchive (RAR 4 and 5), behind nanoarc's RAR library (`RarLibrary`). |
| The host's fake | `nano/platform/host/Pdf.cpp` | Numbered white pages, for headless scenarios and tests. |

## What the user sees

The same on both builds (PARITY PA-65, PA-188):

- A PDF manual opens at the first page, fit to the screen. Left and Right (or L1 and R1) turn pages,
  L2 and R2 go to the first and last page, A cycles fit page, fit width and twice the width, Up and
  Down scroll a zoomed page, B or Start closes. Touch: a tap on the left or right third turns, the
  middle zooms, a drag pans.
- A page is drawn at the size the zoom asks for, at most 4096 pixels on a side. Both renderers draw
  at the size `pdfPageFit` gives, so a page is the same size on both. On another screen (a monitor
  plugged in or out) or after a rotation it is drawn again for that screen; the old picture is shown
  scaled until then.
- A page that could not be drawn is tried again when the player turns to it or zooms. When only the new
  zoom failed, the picture of the old one stays, scaled.
- "THIS MANUAL IS PASSWORD PROTECTED", "THIS MANUAL CAN'T BE OPENED", "THIS MANUAL HAS NO PAGES" and
  "THIS PAGE CAN'T BE SHOWN" mean the same on both.
- A comic manual's pages are its images (`.png`, `.jpg`, `.jpeg`, `.webp`, `.gif`) in natural order.
  A `.cbr` opens on Linux; Android has no RAR reader and says "UNSUPPORTED MANUAL FORMAT" (OA-42).
  The game information page offers a `.cbr` there only when the game has no other manual.
- Linux built with `NANO_WITH_PDF` but without `thimsy-pdf-render` in the image says "UNSUPPORTED
  MANUAL FORMAT" for a PDF, and logs once that the helper is missing. A configuration without
  `features/pdf.fragment` builds Nano without the viewer, as before.

What can differ: Poppler and PDFium are different renderers, so text antialiasing, a font a manual
does not embed (Linux falls back on fontconfig's choice from `/usr/share/fonts`, which holds
thimsy-fonts) and the odd damaged file may look or behave a little differently. PARITY PA-188 records
it.

## The helper's protocol

Nano starts `/usr/libexec/thimsy/thimsy-pdf-render <file>` with `posix_spawn` (the platform's own
process start, OA-5), as its own user, with standard input and output on one end of a Unix socket
pair and standard error on Nano's (the helper's complaints land in Nano's log, at most 20 lines of
Poppler's per document). Lines are ASCII and end with `\n`; pages count from 0.

| From | Line | Then |
|---|---|---|
| helper, at start | `ok <pages>` | The document is open. |
| | `error password` | The PDF needs a password; the helper exits. |
| | `error open` | Missing, unreadable, damaged or not a PDF; the helper exits. |
| Nano | `size <page>` | `ok <width> <height>`: the page's crop box in points, three decimals, sides swapped for a `/Rotate` of 90 or 270. `error page` for no such page. |
| Nano | `render <page> <w> <h>` | `ok <w> <h>`, then exactly `w * h * 4` bytes: RGBA rows, top first, opaque, the page on white, filling `w x h`. `error page` or `error render` when it can't. |
| Nano | `quit` | No reply; the helper exits. It also exits at the end of its input. |
| Nano | anything else | `error request`. |

`w` and `h` are 1 to 4096. Nano picks them with `pdfPageFit` from the page's size, the zoom and the
view, so both halves agree on the size without sharing code (I5: the helper is MIT and copies
nothing of Nano). The helper renders at `72 * w / width` by `72 * h / height` dots per inch into a
`w x h` slice, so the reply is exactly the size asked.

Timeouts on Nano's side (`PdfLinux.h`): 30 s for the first line, 10 s for a size, 30 s for a page.
A reply that is late, malformed or of the wrong size ends the helper (`quit`, half a second, then
SIGKILL, always reaped) and fails that page; the next page asked for starts another helper. One that
ended between two pages (the system ends it first when memory runs out) is replaced without a failed
page. An `error page` or `error render` fails that page only.

## Memory and cost

- **Nothing runs while no manual is open.** No key or file is read per frame; the helper exists only
  while a PDF is open, and is ended when the viewer closes.
- **The helper is cheap to lose.** It caps its own address space at 768 MiB, sets its OOM score to
  1000 and ignores SIGPIPE; Nano writes to it with `MSG_NOSIGNAL`. A hostile PDF costs the helper.
- **A page** is at most 4096 x 4096 x 4 bytes (64 MiB), the limit `NanoManual.h` sets a comic page
  (`kMaxPageDim`; `NanoMenuPdf.cpp` checks the two agree). Fit to a 640 x 480 screen a page is about
  1 MB. The viewer keeps four pages. Over the socket a page is copied once; the helper frees it after
  each reply.
- **A `.cbr`** is read by libarchive inside Nano, as a stream: the listing is one pass, a page turn
  forward reads on, a turn back reopens the archive (a solid RAR is then decoded from its start).
  Entries are read only up to their listed size; at most 65,536 entries. libarchive's RAR 5 reader
  refused dictionaries over 64 MiB when the research read it, so a read costs about twice the
  dictionary at most (a Phase 0 check). RAR is read into memory only: `extract()`
  refuses it, so the File Explorer's RAR refusal is the same on both builds.

## Image and build

- `linux/configs/fragments/features/pdf.fragment` (every tier) selects `thimsy-pdf-render`, Poppler
  with libjpeg and OpenJPEG (scanned manuals are mostly JPEG and JPEG 2000 pages; without them
  Buildroot's `poppler.mk` turns those decoders off), and libarchive. Poppler brings fontconfig. The helper selects `poppler-data`
  (`linux/package/poppler-data`, 13 MB in `/usr/share/poppler`): without it a manual whose Japanese,
  Chinese or Korean text uses a predefined encoding shows none of that text (CU-IMAGE-APPS-5).
- `linux/package/thimsy-nano/deps.d/pdf.mk` builds Nano with `NANO_WITH_PDF=ON` when the helper and
  libarchive are both selected. `nano/cmake/features.d/pdf.cmake` then defines `NANO_FEATURE_PDF`
  (`Cap::ManualViewer`) and `NANO_FEATURE_ARCHIVE_RAR`, and links libarchive. With the switch off
  the viewer is left out, as before (its entry points link as inert stubs).
- `linux/package/thimsy-pdf-render` builds the helper with CMake. Its licence line names both
  licences, `LICENSE` and `NOTICE` go into legal-info, and Poppler's source is saved there as a
  Buildroot package's (OA-43).

## Tests

- `linux/src/thimsy-pdf-render`: `protocol_test` (no Poppler) and `render_test` (Poppler, on
  `tests/data/two-pages.pdf`: a Letter page and a turned page). `make check`; in `tests/run.sh cxx`.
- `nano/platform/linux/tests/pdf_test.cpp`: Linux's renderer against a stand-in helper script (the
  protocol, failures of one page and of the helper, the refusals) and `pdfPageFit`.
- `nano/platform/linux/tests/archiverar_test.cpp`: the RAR reader alone (`nanoarc::rar`, called
  directly) on `nano/test/fixtures/archive/comic.cbr`, where the host has libarchive's development
  files.
- `nano/test/archive/NanoArchive_test.cpp`: `comic.cbz` and `comic.cbr` (made by
  `nano/test/archive/make_comic_fixtures.py`). It is built twice. Android's
  `gammaos_nano_archive_tests` and the host's `check-archive` build it without a RAR reader: the
  `.cbr` is refused as unsupported, and `comic.cbz` is read through nanoarc and
  `nanomanual::comicPages`. The host's `check-archive-rar` (`nano/test/host/archive/archive.mk`)
  builds it with `NANO_FEATURE_ARCHIVE_RAR` and `ArchiveRar.cpp` on libarchive, as the image's Nano
  is: `comic.cbr`'s pages are read through nanoarc's RAR library and `nanomanual::comicPages`, RAR
  stubs are read (never refused as unsupported), and `extract()` still refuses RAR.
- `nano/test/host/headless/tests/fake_pdf_test.cpp`: the host's fake on the helper's fixture.

## Phase 0 checks

On a 1 GB RK3566 (an RG ARC-S, or the ARC-D at `mem=1G`), CU-PDF-7: page-turn time and the helper's
peak RSS on a large scanned manual (then set the helper's 768 MiB cap and Nano's timeouts from it);
Nano's RSS on a solid RAR 5 `.cbr` turned back and forth; the image-size cost of Poppler, OpenJPEG,
fontconfig and libarchive; a manual whose fonts are not embedded, against Android's rendering.
