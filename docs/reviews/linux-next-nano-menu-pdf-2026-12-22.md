# Adversarial review: `nano/NanoMenuPdf.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (473 lines). The file is
byte-identical at current linux-next tip `3f3bc53d` (empty diff), so
the findings stand at tip.

Deduped against the `imagedecoder.cpp` / `imagedecoder_test.cpp`
reviews (decoder dialect, animated `setTargetSize`, orientation and
premultiply behaviour inside the compat decoder), the `NanoArchive`
reviews (archive identity and entry bounds), and the `NanoMenu.h`
review. Cited, not re-raised; what follows is this viewer's own
false confidence. The seam contracts in `platform/seams/Pdf.h` and
`NanoManual.h` were read with the file; no test links this TU
(`NanoManual_test.cpp`, `pdf_test.cpp` and `fake_pdf_test.cpp` cover
the helpers and the seam, not the viewer).

## Verdict

The shape is right: one shared viewer for PDF and comic manuals,
rendering on a detached worker that holds its own reference to the
shared state so closing never waits, current page and neighbours
requested best-first, four textures kept LRU, another zoom of the
page shown scaled while the new one renders, touch thirds plus drag
pan. The weaknesses are identity and failure honesty at the joins:
a page is identified by (page, zoom) alone, a failure is latched
as a texture, closing cancels nothing that is already running, and
the stated memory budget counts only the textures that survive
eviction.

## Medium-high

1. **Closing cancels nothing in flight, and workers accumulate
   without bound.** `pdfClose` (`:215-230`) sets `quit`, clears the
   queues and drops the menu's reference; the detached worker
   (`:143`, `:178`) checks `quit` only between pages. An open or a
   render already running runs to completion — a hung PDFium call,
   a wedged `thimsy-pdf-render` helper, or a 128 MiB 7z solid-block
   decode holds its document/archive (and, on Linux, its helper
   process) for as long as it takes, with no timeout anywhere in
   the viewer. `pdfOpen` starts a fresh worker every time without
   joining or counting the old ones, so open/close/open — Up, B,
   Up on the information page — stacks detached workers, each with
   its own document or archive and block buffer; on Android they
   queue behind PDFium's global lock in arrival order, so stale
   work from a closed manual delays the manual now on screen.
   There is also no exception boundary: `std::thread` creation in
   `pdfOpen` and the allocations in `comicPage`/the renderers
   (`bad_alloc` on a 64 MiB page buffer is the realistic one on a
   1 GB device) terminate the process instead of showing "this
   page can't be shown".

2. **A page's identity is (page, zoom); the box it was rendered
   for is not part of it.** `Req`/`Res`/`PdfTex` (`:105-106`) carry
   page and zoom but not `w`/`h` of the request box, `have` is
   page+zoom (`:300`), and the busy exclusion is page+zoom
   (`:306`). If the view box changes while the manual is open —
   docking, a monitor mode change, rotation: `pdfViewBox` reads
   `mWidth`/`mHeight` fresh every frame (`:233-236`) — textures
   rendered for the old box are accepted as current and never
   re-requested: at the same zoom the page is drawn at its old
   pixel size (`:328`, `dw = t->w`), so it no longer fits the
   screen it is on, and pan limits and prompts follow the stale
   size. The same omission means a result rendered for a box the
   view has since left is indistinguishable from a fresh one.

3. **Failure is latched as a texture, and an exact-zoom failure
   hides a good page.** An empty result becomes a `tex == 0` entry
   that counts as `have` and is "not asked again" (`:270`), so a
   transient failure — card briefly unmounted, archive read error,
   decode OOM, `glGenTextures` failing on a non-empty result
   (`:271`, same entry shape) — makes that page at that zoom
   permanently unshowable until the manual is reopened, even after
   the cause clears. Worse, `pdfCurrentTex` (`:238-246`) returns
   an exact-zoom entry immediately whether or not it has a
   texture, so zooming to a size that failed shows "THIS PAGE
   CAN'T BE SHOWN" while a good texture of the same page at
   another zoom — the very fallback the function exists to
   provide — sits in the cache unused. Failed neighbour entries
   also consume slots in the four-texture cache and can evict
   good pages.

4. **The 256 MiB budget counts only what survives eviction.**
   The header comment (`:44-47`) budgets four textures. In fact
   `renderPdf` uploads every finished result before evicting
   (`:267-293`), so the cache transiently holds the old four plus
   up to three new ones; the swapped-out `done` vector holds the
   same pages again as CPU pixels (up to 3 × 64 MiB) until the
   loop ends; the worker holds another page being rendered; and
   the comic path holds the entry bytes (up to 64 MiB), the 7z
   solid block (up to 128 MiB, held for the archive's life), the
   decode buffer and, when stride ≠ w×4, a second full copy
   (`:75-83`). On the 1 GB devices `NanoManual.h` sizes for, the
   viewer's real peak is several times the stated budget, and it
   peaks exactly when a large page finishes rendering.

5. **A comic page that refuses resizing is shown at native size,
   breaking the zoom contract.** When `AImageDecoder_setTargetSize`
   fails (the animated-image case the comment names, `:68-72`),
   `comicPage` falls back to the image's own `iw`×`ih` whenever
   both sides are ≤ 4096 — a 4096×4096 page is decoded whole for
   a fit-page view of a few hundred pixels. The display side
   assumes a texture at the current zoom was rendered for that
   zoom and draws it at `t->w`×`t->h` (`:328`), so the "fit page"
   zoom shows the page cropped at native resolution with pan,
   zoom 1 and zoom 2 request the same fallback and show the same
   crop: no zoom level ever fits the page to the screen. The
   fallback also silently drops the size the zoom asked for, so
   the texture cache holds a far larger texture than the budget
   in finding 4 assumes for that slot.

6. **Texture upload trusts the result and never checks GL.**
   `renderPdf` passes `r.w`/`r.h`/`r.px.data()` to `glTexImage2D`
   (`:278`) without checking `r.px.size() == w*h*4`, the
   dimensions against `GL_MAX_TEXTURE_SIZE` (a 4096-side page is
   over the limit on parts whose maximum is 2048), or
   `glGetError` afterwards. A short pixel buffer from a seam
   implementation is read out of bounds by the upload; an
   over-limit or otherwise refused upload leaves an incomplete
   texture that is non-zero, counts as `have`, and draws black
   forever with no retry at a smaller size. The seam contract
   promises exact rows, but this is the boundary where a broken
   promise becomes memory unsafety in the menu process.

## Medium

- **Eviction can take the page on screen.** The victim search
  (`:284-293`) protects only the exact (page, zoom); the
  other-zoom texture actually being shown as a fallback is
  protected only by its `used` stamp, which `renderPdf` refreshes
  to the same `mPdfClock` the just-uploaded results carry
  (`:269`, `:282`). On a tie the first minimal entry wins, and
  the shown fallback sits earlier in the vector than the new
  arrivals — so a frame that delivers neighbours can evict the
  page being displayed and drop to the spinner until the
  exact-zoom render lands.
- **Stale shown-size drives input for a new manual.**
  `pdfOpen` resets page, zoom and pan but not
  `mPdfShownW`/`mPdfShownH` (`:126-129`); until the first texture
  of the new manual is drawn, `pdfNav`'s pan-vs-turn decisions
  and `pdfKey`'s zoom centre (`:388-403`, `:425-431`) use the
  previous manual's page size. Pressing A while the first page
  loads centres the zoom on a page that is not on screen.
- **The comic/PDF worker loops are duplicated**, including the
  request wait, busy bookkeeping and result publish
  (`:158-175` vs `:194-211`), with only the open/error mapping
  differing. The two copies have already diverged in shape
  (archive held in a `unique_ptr` beside the loop, document
  closed after it), so a fix to one loop's quit/busy semantics
  has to be remembered twice.
- **Android facts in `[core]`.** The file is `[core]` in
  `nano/build/sources.txt`, yet includes `<android/bitmap.h>`,
  `<android/imagedecoder.h>`, `<linux/input.h>` and
  `<utils/SystemClock.h>` (the last unused) and lives in
  `namespace android`, with raw evdev codes (`BTN_TL2`,
  `KEY_HOMEPAGE`, …) as its input vocabulary. PDF rendering was
  put behind `platform/seams/Pdf.h`; comic decoding was not —
  it calls the Android image-decoder API directly and relies on
  the compat layer to make that true on Linux, so the two manual
  kinds sit on opposite sides of the seam discipline.
- **The not-a-manual banner is untranslated and misnames the
  format.** `pdfOpen`'s `Kind::None` arm (`:121-124`) shows a
  hard-coded English "This manual is not a PDF and can't be
  opened" through `photoShowBanner`, while every other error in
  the file goes through `trDyn`; the text also predates comic
  manuals, for which "not a PDF" is not the refusal reason.
- `pdfKey` returns true for every code it does not recognise
  (`:443-447`), so any key the overlay routing sends it —
  including ones with a job elsewhere that are not in its
  leave-list (`KEY_F10`/`BTN_MODE`/`KEY_HOMEPAGE`) — is
  swallowed for as long as the reader is open. Volume and power
  are intercepted earlier in `NanoMenuInput.cpp`; the swallow is
  by default, not by enumeration.
- Touch thirds are computed from the box, not the page
  (`:317-319`): on a narrow page centred in a wide box, taps on
  the empty margin turn pages or zoom exactly as taps on the
  page do, and there is no touch way to close the reader — the
  help bar promises only "b back", so a touch-only user who
  opened a manual cannot leave it by touch.

## Cleared

- Shared-state synchronisation is sound: `quit`/`reqs`/`results`/
  `busy*`/`opened`/`pageCount`/`error` are only touched under
  `mu`, the wait predicate covers notify-before-wait, and a
  result published after `pdfClose` is dropped by the `quit`
  check under the same lock that clears the queue.
- Request order is current, next, previous, rebuilt every frame,
  so page turns reprioritise queued work; the busy page is
  excluded from re-request.
- `comicPage` bounds are honoured before decode
  (`pageDecodable`, entry/block caps passed to `readEntry`), the
  decoder is deleted on every arm, and the white-composite loop
  is correct for premultiplied input.
- Page count is clamped into range every frame (`:281`), turn
  targets clamp at both ends, and `pdfTurn` to the bottom
  defers to the render clamp rather than computing page height
  in input code.
- Error mapping distinguishes password, unsupported format and
  unreadable for both kinds, and an opened-but-empty manual is
  reported rather than spinning.

## Gaps

Static review only: the file, `Pdf.h`, `NanoManual.h`, the
`NanoMenu.h` declarations and the input/render call sites were
read at base; nothing was built or run, and no manual was opened
on a device. Whether the view box can actually change while the
reader is open (dock/monitor/rotation paths), the GL maximum
texture size on target parts, animated comic pages refusing
`setTargetSize` in the shipped decoder, and PDFium/helper hang
behaviour are assessed from the contracts and call sites, not
observed. Tip assessed by diff (empty).
