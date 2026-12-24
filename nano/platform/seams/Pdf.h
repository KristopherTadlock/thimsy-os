/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// Pdf: the platform's PDF renderer for the game manual viewer (NanoMenuPdf.cpp; CU-PDF,
// docs/linux/DECISIONS.md, linux/docs/manuals.md). The viewer's worker thread, its page requests,
// the textures, zoom and input are shared; opening a PDF, counting its pages and drawing one page
// into RGBA pixels are the platform's. Comic book manuals (.cbz, .cb7, .cbr) do not come here: the
// viewer reads them through nanoarc and decodes their images itself (NanoManual.h).
//
//   Android (platform/firmware/Pdf.cpp): PDFium in Nano's process, the calls NanoMenuPdf.cpp made
//     before, moved unchanged, under the same global lock ("PDFium is not thread safe").
//   Linux (platform/linux/Pdf.cpp): thimsy-pdf-render (linux/src/thimsy-pdf-render, Poppler, a
//     separate MIT program whose binary is a GPL combined work: OA-43), one process per open
//     manual, spoken to over a socket. Without the helper in the image every open fails with
//     Unsupported and the viewer says so (logged once).
//   The host (platform/host/Pdf.cpp): a fake that counts a file's "/Type /Page" objects and draws
//     each page as a white sheet with its number, for the headless scenarios and the unit tests.
//
// Threads: a document is used by one thread at a time (the viewer's worker, which opens, renders and
// closes it). Every call blocks for as long as the work takes; none is ever made on the render
// thread.
#pragma once

#include <stdint.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace nanoseam {

// The largest side of a rendered page, in pixels, on every platform: a page is at most
// kPdfMaxDim x kPdfMaxDim x 4 bytes (64 MiB), the same limit as a comic book page
// (nanomanual::kMaxPageDim; NanoMenuPdf.cpp checks they agree).
constexpr int kPdfMaxDim = 4096;

// The size a page of pw x ph points is rendered at for the viewer's zoom (0 fits the page in the
// boxW x boxH box, 1 fits its width, 2 is twice the width), never over kPdfMaxDim on either side,
// at least 1. pw and ph are at least 1 (the platform clamps them). Every platform renders at the
// size this gives, so a page is the same size on both builds.
inline void pdfPageFit(float pw, float ph, int zoom, int boxW, int boxH, int* w, int* h) {
    float sc = zoom == 0 ? std::min(boxW / pw, boxH / ph) : (zoom == 1 ? 1.0f : 2.0f) * boxW / pw;
    sc = std::min(sc, std::min(kPdfMaxDim / pw, kPdfMaxDim / ph));
    *w = std::max(1, (int)lroundf(pw * sc));
    *h = std::max(1, (int)lroundf(ph * sc));
}

enum class PdfErr {
    None,
    Open,          // missing, unreadable, damaged or not a PDF
    Password,      // the document needs a password
    Unsupported,   // this build has no PDF renderer (Linux without thimsy-pdf-render)
};

// An open document. Opaque; closed with pdfDocClose.
struct PdfDoc;

// Opens the PDF at path. Returns the document and sets *pageCount (which may be 0: the viewer then
// says the manual has no pages), or returns nullptr with *err set and *pageCount 0.
PdfDoc* pdfDocOpen(const std::string& path, int* pageCount, PdfErr* err);

// Draws page (0-based) of doc at the size pdfPageFit gives for zoom and the box: opaque RGBA rows
// of *w x 4 bytes, no padding, the page on white. False, with *out empty, when the page can't be
// drawn (the viewer shows it as a page that can't be shown, and asks again when the player turns to it).
bool pdfDocRender(PdfDoc* doc, int page, int zoom, int boxW, int boxH, int* w, int* h,
                  std::vector<uint8_t>* out);

// Closes doc and frees what it holds (Linux: ends its helper process). A null doc is fine.
void pdfDocClose(PdfDoc* doc);

}  // namespace nanoseam
