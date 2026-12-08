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

// Android's PDF renderer (platform/seams/Pdf.h; CU-PDF): PDFium in Nano's process. The PDFium calls
// NanoMenuPdf.cpp's worker made before, moved here unchanged: the same calls in the same order under
// the same global lock, the same render flags, the same white fill and the same opaque copy. The
// page's size comes from pdfPageFit, which holds the arithmetic the worker did inline.

#include "platform/seams/Pdf.h"

#include <string.h>

#include <mutex>

#include <fpdfview.h>

namespace nanoseam {

namespace {
std::mutex gPdfiumMutex;   // PDFium is not thread safe; a closing reader's worker may still run
bool gPdfiumInit = false;
}  // namespace

struct PdfDoc {
    FPDF_DOCUMENT doc = nullptr;
};

PdfDoc* pdfDocOpen(const std::string& path, int* pageCount, PdfErr* err) {
    FPDF_DOCUMENT doc = nullptr;
    int count = 0;
    unsigned long e = 0;
    {
        std::lock_guard<std::mutex> lk(gPdfiumMutex);
        if (!gPdfiumInit) { FPDF_InitLibrary(); gPdfiumInit = true; }
        doc = FPDF_LoadDocument(path.c_str(), nullptr);
        if (doc) count = FPDF_GetPageCount(doc);
        else e = FPDF_GetLastError();
    }
    if (!doc) {
        *pageCount = 0;
        *err = e == FPDF_ERR_PASSWORD ? PdfErr::Password : PdfErr::Open;
        return nullptr;
    }
    *pageCount = count;
    *err = PdfErr::None;
    PdfDoc* d = new PdfDoc();
    d->doc = doc;
    return d;
}

bool pdfDocRender(PdfDoc* d, int pageIndex, int zoom, int boxW, int boxH, int* outW, int* outH,
                  std::vector<uint8_t>* px) {
    px->clear();
    *outW = *outH = 0;
    if (!d) return false;
    std::lock_guard<std::mutex> lk(gPdfiumMutex);
    if (FPDF_PAGE page = FPDF_LoadPage(d->doc, pageIndex)) {
        const float pw = std::max(1.0f, FPDF_GetPageWidthF(page));
        const float ph = std::max(1.0f, FPDF_GetPageHeightF(page));
        int w = 0, h = 0;
        pdfPageFit(pw, ph, zoom, boxW, boxH, &w, &h);
        if (FPDF_BITMAP bmp = FPDFBitmap_Create(w, h, 0)) {
            FPDFBitmap_FillRect(bmp, 0, 0, w, h, 0xFFFFFFFF);
            FPDF_RenderPageBitmap(bmp, page, 0, 0, w, h, 0, FPDF_ANNOT | FPDF_REVERSE_BYTE_ORDER);
            const uint8_t* src = (const uint8_t*)FPDFBitmap_GetBuffer(bmp);
            const int stride = FPDFBitmap_GetStride(bmp);
            px->resize((size_t)w * h * 4);
            for (int y = 0; y < h; y++) memcpy(&(*px)[(size_t)y * w * 4], src + (size_t)y * stride, (size_t)w * 4);
            for (size_t i = 3; i < px->size(); i += 4) (*px)[i] = 0xFF;   // opaque (no alpha bitmap)
            *outW = w; *outH = h;
            FPDFBitmap_Destroy(bmp);
        }
        FPDF_ClosePage(page);
    }
    return !px->empty();
}

void pdfDocClose(PdfDoc* d) {
    if (!d) return;
    {
        std::lock_guard<std::mutex> lk(gPdfiumMutex);
        FPDF_CloseDocument(d->doc);
    }
    delete d;
}

}  // namespace nanoseam
