/*
 * Copyright (C) 2026 GammaOS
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
 */

// NanoMenuPdf - full-screen PDF reader for game manuals (Up on the ES-DE game information page).
// The platform's PDF renderer (platform/seams/Pdf.h: PDFium on Android, thimsy-pdf-render on Linux)
// draws pages on a worker thread; the render thread uploads them as textures and keeps the current
// page and its neighbours. The worker holds its own reference to the shared state, so closing never
// waits for a page that is still rendering.
// A comic book manual (.cbz, .cb7, .cbr; OA-42) is shown the same way: its worker keeps the archive
// open through nanoarc, reads each page's image from it and decodes it with AImageDecoder instead
// (NanoManual.h).

#define LOG_TAG "GammaOSNano"

#include "NanoMenu.h"
#include "NanoI18n.h"          // trDyn
#include "NanoMenuShaders.h"   // FONT_CHAR_H
#include "NanoArchive.h"       // nanoarc: a comic book manual's pages
#include "NanoManual.h"        // nanomanual: manual kinds, page order and sizes
#include "platform/seams/Pdf.h"  // nanoseam: the platform's PDF renderer

#include <GLES2/gl2.h>
#include <android/bitmap.h>         // ANDROID_BITMAP_FORMAT_RGBA_8888
#include <android/imagedecoder.h>   // a comic book page's image
#include <linux/input.h>
#include <log/log.h>
#include <utils/SystemClock.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>

namespace android {

namespace {
constexpr size_t kPdfMaxTextures = 4;
// A PDF page and a comic book page cost the same at most (platform/seams/Pdf.h): kPdfMaxTextures
// of them is the viewer's whole budget, 256 MiB at the very worst, a few MB at screen size.
static_assert(nanoseam::kPdfMaxDim == nanomanual::kMaxPageDim, "a PDF page and a comic page share one limit");

// One page of a comic book manual: its image read from the open archive and decoded, opaque on white
// like a PDF page, at the size the view's zoom asks for (nanomanual::pageSize). False when the page
// can't be read or decoded; the viewer then shows it as a page that can't be shown, or with *lowMemory
// as one that more free memory would show.
bool comicPage(nanoarc::Archive* arc, const std::string& entry, const nanomanual::PageView& v, int* outW,
               int* outH, std::vector<uint8_t>* out, bool* lowMemory) {
    const nanoarc::EntryData bytes =
        nanoarc::readEntry(arc, entry, nanomanual::kMaxPageBytes, nanomanual::kMaxBlockBytes);
    *lowMemory = bytes.lowMemory;
    if (bytes.err != nanoarc::Err::None || bytes.data.empty()) return false;
    AImageDecoder* dec = nullptr;   // reads from bytes, which outlives it
    if (AImageDecoder_createFromBuffer(bytes.data.data(), bytes.data.size(), &dec) != ANDROID_IMAGE_DECODER_SUCCESS
        || !dec)
        return false;
    bool ok = false;
    const AImageDecoderHeaderInfo* hi = AImageDecoder_getHeaderInfo(dec);
    const int iw = AImageDecoderHeaderInfo_getWidth(hi), ih = AImageDecoderHeaderInfo_getHeight(hi);
    if (nanomanual::pageDecodable(iw, ih)) {
        int w = 0, h = 0;
        nanomanual::pageSize(iw, ih, v.zoom, v.boxW, v.boxH, &w, &h);
        AImageDecoder_setAndroidBitmapFormat(dec, ANDROID_BITMAP_FORMAT_RGBA_8888);
        // An animated image may refuse another size (on Linux every GIF does): it is decoded at its own,
        // when that is not too large, and drawn at the zoom's.
        if ((w != iw || h != ih) && AImageDecoder_setTargetSize(dec, w, h) != ANDROID_IMAGE_DECODER_SUCCESS) {
            w = iw;
            h = ih;
        }
        if (w <= nanomanual::kMaxPageDim && h <= nanomanual::kMaxPageDim) {
            const size_t stride = AImageDecoder_getMinimumStride(dec);
            std::vector<uint8_t> buf(stride * (size_t)h);
            if (AImageDecoder_decodeImage(dec, buf.data(), stride, buf.size()) == ANDROID_IMAGE_DECODER_SUCCESS) {
                if (stride == (size_t)w * 4) {
                    out->swap(buf);
                } else {
                    out->resize((size_t)w * h * 4);
                    for (int y = 0; y < h; y++)
                        memcpy(&(*out)[(size_t)y * w * 4], &buf[(size_t)y * stride], (size_t)w * 4);
                }
                // Premultiplied (AImageDecoder's default), so adding what alpha leaves out puts the
                // image on white.
                for (size_t i = 0; i + 3 < out->size(); i += 4) {
                    const uint8_t gap = (uint8_t)(255 - (*out)[i + 3]);
                    (*out)[i] = (uint8_t)((*out)[i] + gap);
                    (*out)[i + 1] = (uint8_t)((*out)[i + 1] + gap);
                    (*out)[i + 2] = (uint8_t)((*out)[i + 2] + gap);
                    (*out)[i + 3] = 0xFF;
                }
                *outW = w;
                *outH = h;
                ok = true;
            }
        }
    }
    AImageDecoder_delete(dec);
    return ok;
}
}  // namespace

struct NanoMenu::PdfShared {
    struct Res { nanomanual::PageView view; int w = 0, h = 0; std::vector<uint8_t> px; bool lowMemory = false; };
    std::atomic<bool> stop{false};    // the reader is closed: a long read of a comic's archive ends early
    std::mutex mu;
    std::condition_variable cv;
    bool quit = false;
    bool opened = false;
    std::string error;
    int pageCount = 0;
    std::vector<nanomanual::PageView> reqs;       // wanted pages, best first
    nanomanual::PageView busy{-1, 0, 0, 0};       // the page being rendered
    std::vector<Res> results;

    // The worker's loop: draws the wanted pages of an open manual one at a time until it is closed.
    template <class Draw>
    void serve(int count, const Draw& draw) {
        while (count > 0) {
            Res out;
            {
                std::unique_lock<std::mutex> lk(mu);
                cv.wait(lk, [&] { return quit || !reqs.empty(); });
                if (quit) break;
                out.view = busy = reqs.front();
                reqs.erase(reqs.begin());
            }
            if (out.view.page >= 0 && out.view.page < count) draw(&out);
            std::lock_guard<std::mutex> lk(mu);
            busy.page = -1;
            if (!quit) results.push_back(std::move(out));
        }
    }
};

void NanoMenu::pdfOpen(const std::string& path) {
    pdfClose();
    const nanomanual::Kind kind = nanomanual::kindOf(path);
    if (kind == nanomanual::Kind::None) {
        photoShowBanner(trDyn("This manual is not a PDF and can't be opened"));
        return;
    }
    auto s = std::make_shared<PdfShared>();
    mPdf = s;
    mPdfActive = true;
    mPdfPage = 0; mPdfZoom = 0; mPdfPanX = mPdfPanY = 0.0f;
    mPdfTouchDrag = false;
    ps3Sfx(PS3_SFX_OK);
    mDisplayDirty = true;
    if (kind == nanomanual::Kind::Comic) {
        // The pages are the archive's images in natural order, read and decoded one at a time as
        // the view asks for them. The format is the one the file's content announces, else its
        // extension's; one nanoarc can't open (RAR where it has no RAR reader) says so. The archive
        // stays open until the worker ends, so a page turn does not open it again and a 7z decodes
        // a solid block once for all the pages in it (its block stays held, within kMaxBlockBytes).
        std::thread([s, path] {
            const nanoarc::Format fmt = nanomanual::comicFormat(path, nanoarc::formatFromContent(path));
            nanoarc::Err err = nanoarc::Err::None;
            std::vector<std::string> pages;
            nanoarc::ArchivePtr arc;
            {
                nanoarc::Index idx;
                arc.reset(nanoarc::openArchive(path, fmt, &idx, &s->stop));
                err = idx.err;
                if (arc) pages = nanomanual::comicPages(idx.entries);
            }
            const int count = (int)pages.size();
            {
                std::lock_guard<std::mutex> lk(s->mu);
                s->opened = true;
                s->pageCount = count;
                if (nanomanual::unsupportedFormat(err)) s->error = trDyn("UNSUPPORTED MANUAL FORMAT");
                else if (err != nanoarc::Err::None) s->error = trDyn("THIS MANUAL CAN'T BE OPENED");
                else if (count <= 0) s->error = trDyn("THIS MANUAL HAS NO PAGES");
            }
            s->serve(count, [&](PdfShared::Res* r) {
                comicPage(arc.get(), pages[(size_t)r->view.page], r->view, &r->w, &r->h, &r->px, &r->lowMemory);
            });
        }).detach();
        return;
    }
    std::thread([s, path] {
        int count = 0;
        nanoseam::PdfErr err = nanoseam::PdfErr::None;
        nanoseam::PdfDoc* doc = nanoseam::pdfDocOpen(path, &count, &err);
        {
            std::lock_guard<std::mutex> lk(s->mu);
            s->opened = true;
            s->pageCount = count;
            if (!doc) {
                if (err == nanoseam::PdfErr::Password) s->error = trDyn("THIS MANUAL IS PASSWORD PROTECTED");
                else if (err == nanoseam::PdfErr::Unsupported) s->error = trDyn("UNSUPPORTED MANUAL FORMAT");
                else s->error = trDyn("THIS MANUAL CAN'T BE OPENED");
            } else if (count <= 0) {
                s->error = trDyn("THIS MANUAL HAS NO PAGES");
            }
        }
        s->serve(doc ? count : 0, [&](PdfShared::Res* r) {
            const nanomanual::PageView& v = r->view;
            nanoseam::pdfDocRender(doc, v.page, v.zoom, v.boxW, v.boxH, &r->w, &r->h, &r->px);
        });
        nanoseam::pdfDocClose(doc);
    }).detach();
}

void NanoMenu::pdfClose() {
    if (mPdf) {
        mPdf->stop.store(true, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lk(mPdf->mu);
            mPdf->quit = true;
            mPdf->reqs.clear();
            mPdf->results.clear();
        }
        mPdf->cv.notify_all();
        mPdf.reset();
    }
    for (auto& t : mPdfTex) if (t.tex) glDeleteTextures(1, &t.tex);
    mPdfTex.clear();
    if (mPdfActive) mDisplayDirty = true;
    mPdfActive = false;
}

// The box pages are laid out in: the whole screen above the help bar.
void NanoMenu::pdfViewBox(float* w, float* h) const {
    *w = (float)mWidth;
    *h = (float)mHeight - std::min((float)mWidth, (float)mHeight) * 0.07f;
}

nanomanual::PageView NanoMenu::pdfView() const {
    float w, h;
    pdfViewBox(&w, &h);
    return {mPdfPage, mPdfZoom, (int)w, (int)h};
}

void NanoMenu::renderPdf() {
    if (!mPdfActive || !mPdf) return;
    const float W = (float)mWidth, H = (float)mHeight, unit = std::min(W, H);
    float boxW, boxH;
    pdfViewBox(&boxW, &boxH);
    mPdfClock++;

    // Take finished pages, ask for the current page and its neighbours.
    std::vector<PdfShared::Res> done;
    int count = 0;
    bool opened = false;
    std::string error;
    {
        std::lock_guard<std::mutex> lk(mPdf->mu);
        done.swap(mPdf->results);
        count = mPdf->pageCount;
        opened = mPdf->opened;
        error = mPdf->error;
    }
    if (count > 0) mPdfPage = std::max(0, std::min(mPdfPage, count - 1));
    const nanomanual::PageView view = pdfView();
    int shown = nanomanual::pageToShow(mPdfTex, view);
    if (shown >= 0) mPdfTex[(size_t)shown].used = mPdfClock;
    for (auto& r : done) {
        // Room first, so that the textures are never more than kPdfMaxTextures.
        while (mPdfTex.size() >= kPdfMaxTextures) {
            const int victim = nanomanual::pageToDrop(mPdfTex, view);
            if (victim < 0) break;
            if (mPdfTex[(size_t)victim].tex) glDeleteTextures(1, &mPdfTex[(size_t)victim].tex);
            mPdfTex.erase(mPdfTex.begin() + victim);
        }
        PdfTex t;   // stays at tex 0 for a page that can't be drawn: not asked again until the player turns to it
        t.view = r.view; t.w = r.w; t.h = r.h; t.used = mPdfClock; t.lowMemory = r.lowMemory;
        if (!r.px.empty()) {
            glGenTextures(1, &t.tex);
            glBindTexture(GL_TEXTURE_2D, t.tex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            // Without the memory for it the page would be drawn black.
            for (int i = 0; i < 16 && glGetError() != GL_NO_ERROR; i++) {}
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, r.w, r.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, r.px.data());
            const GLenum err = glGetError();
            if (err != GL_NO_ERROR) {
                ALOGE("manual: a page of %dx%d was not uploaded (0x%x)", r.w, r.h, err);
                glDeleteTextures(1, &t.tex);
                t.tex = 0;
                t.lowMemory = err == GL_OUT_OF_MEMORY;
            }
            std::vector<uint8_t>().swap(r.px);
        }
        mPdfTex.push_back(t);
    }
    shown = nanomanual::pageToShow(mPdfTex, view);
    bool waiting = !opened;
    if (count > 0) {
        std::vector<nanomanual::PageView> want;
        for (int p : {mPdfPage, mPdfPage + 1, mPdfPage - 1}) {
            if (p < 0 || p >= count) continue;
            nanomanual::PageView v = view;
            v.page = p;
            if (nanomanual::findPage(mPdfTex, v) < 0) want.push_back(v);
        }
        std::lock_guard<std::mutex> lk(mPdf->mu);
        mPdf->reqs.clear();
        for (const auto& v : want)   // but the one being drawn, and those that came since `done` was taken
            if (!nanomanual::sameView(v, mPdf->busy) && nanomanual::findPage(mPdf->results, v) < 0)
                mPdf->reqs.push_back(v);
        if (!want.empty()) waiting = true;
        if (!mPdf->reqs.empty()) mPdf->cv.notify_one();
    }
    if (waiting) { mDisplayDirty = true; mEsdeWantsFastFrame = true; }   // keep polling the worker at full rate

    drawQuad(0.0f, 0.0f, W, H, 0.12f, 0.12f, 0.13f, 1.0f);
    // Touch: nothing under the reader is reached. A tap on the left or right third of the page turns
    // it, in the middle zooms (as A does); pdfTouchPan pans on a drag.
    mTouch.block({0.0f, 0.0f, W, H});
    if (count > 0) {
        mTouch.tap({0.0f, 0.0f, boxW / 3.0f, boxH}, [this]() { if (mPdfActive) pdfTurn(-1, false); });
        mTouch.tap({boxW / 3.0f, 0.0f, boxW / 3.0f, boxH}, [this]() { if (mPdfActive) pdfKey(BTN_SOUTH); });
        mTouch.tap({boxW * 2.0f / 3.0f, 0.0f, boxW / 3.0f, boxH}, [this]() { if (mPdfActive) pdfTurn(1, false); });
    }
    if (shown < 0) {
        const int failed = nanomanual::findPage(mPdfTex, view);
        if (failed >= 0)
            error = mPdfTex[(size_t)failed].lowMemory
                    ? trDyn("THIS PAGE NEEDS MORE FREE MEMORY. CLOSE GAMES AND APPS, THEN OPEN THE MANUAL AGAIN.")
                    : trDyn("THIS PAGE CAN'T BE SHOWN");
    }
    if (shown >= 0) {
        // At the zoom's size: the picture made for it as it is, another (an older zoom's, another
        // screen's, an animated image) scaled.
        const PdfTex& t = mPdfTex[(size_t)shown];
        int pw = 0, ph = 0;
        nanomanual::pageSize(t.w, t.h, view.zoom, view.boxW, view.boxH, &pw, &ph);
        const float dw = (float)pw, dh = (float)ph;
        mPdfPanX = std::max(0.0f, std::min(mPdfPanX, dw - boxW));
        mPdfPanY = std::max(0.0f, std::min(mPdfPanY, dh - boxH));
        const float x = dw <= boxW ? (boxW - dw) * 0.5f : -mPdfPanX;
        const float y = dh <= boxH ? (boxH - dh) * 0.5f : -mPdfPanY;
        drawIconTex(t.tex, x, y, dw, dh, 1.0f, 1.0f, 1.0f, 1.0f);
        mPdfShownW = dw; mPdfShownH = dh;
    } else {
        mPdfShownW = mPdfShownH = 0.0f;
        if (!error.empty()) {
            const float px = unit * 0.033f, msc = px / (float)FONT_CHAR_H;
            const std::vector<std::string> lines = wrapTextToWidth(error, msc, W * 0.92f);
            float y = (boxH - px * (1.0f + 1.4f * (float)(lines.size() - 1))) * 0.5f;
            for (const std::string& l : lines) {
                drawText(l.c_str(), (W - measureText(l.c_str(), msc)) * 0.5f, y, msc, 0.6f, 0.6f, 0.6f, 1.0f);
                y += px * 1.4f;
            }
        } else {
            drawLoadingSpinner(W * 0.5f, boxH * 0.5f, unit * 0.08f, 1.0f);
        }
    }
    drawQuad(0.0f, boxH, W, H - boxH, 0.0f, 0.0f, 0.0f, 1.0f);

    std::vector<std::pair<std::string, std::string>> prompts;
    if (count > 1) prompts.push_back({"left/right", "page"});
    if (mPdfShownH > boxH + 0.5f) prompts.push_back({"up/down", "scroll"});
    if (count > 0) prompts.push_back({"a", "zoom"});
    prompts.push_back({"b", "back"});
    float pageX = 0.0f;   // where the page number starts, at the right of the help bar
    if (count > 0) {
        char pos[48];
        snprintf(pos, sizeof(pos), trDyn("PAGE %d/%d"), mPdfPage + 1, count);
        const float fsc = (unit * 0.026f) / (float)FONT_CHAR_H;
        pageX = W - unit * 0.02f - measureText(pos, fsc);
        drawText(pos, pageX, H - (H - boxH) * 0.5f - unit * 0.013f, fsc, 0.6f, 0.6f, 0.6f, 1.0f);
    }
    esdeDrawPlainHelp(prompts, 1.0f, pageX);
}

int NanoMenu::pdfPageCount() const {
    if (!mPdf) return 0;
    std::lock_guard<std::mutex> lk(mPdf->mu);
    return mPdf->pageCount;
}

void NanoMenu::pdfTurn(int dir, bool toBottom) {
    const int count = pdfPageCount();
    const int p = std::max(0, std::min(mPdfPage + dir, count - 1));
    if (p == mPdfPage) return;
    mPdfPage = p;
    nanomanual::forgetFailed(&mPdfTex, p);
    mPdfPanY = toBottom ? 1e9f : 0.0f;   // clamped to the page on the next frame
    esdeSfx(4);
    mDisplayDirty = true;
}

bool NanoMenu::pdfNav(NavDir dir) {
    if (!mPdfActive) return false;
    float boxW, boxH;
    pdfViewBox(&boxW, &boxH);
    const float step = std::min(boxW, boxH) * 0.15f;
    switch (dir) {
    case NavDir::Left:
        if (mPdfShownW > boxW + 0.5f && mPdfPanX > 0.5f) mPdfPanX = std::max(0.0f, mPdfPanX - step);
        else pdfTurn(-1, false);
        break;
    case NavDir::Right:
        if (mPdfShownW > boxW + 0.5f && mPdfPanX < mPdfShownW - boxW - 0.5f) mPdfPanX += step;
        else pdfTurn(1, false);
        break;
    case NavDir::Up:   // past the top of a page, the previous page from its bottom
        if (mPdfShownH > boxH + 0.5f && mPdfPanY > 0.5f) mPdfPanY = std::max(0.0f, mPdfPanY - step);
        else pdfTurn(-1, true);
        break;
    case NavDir::Down:
        if (mPdfShownH > boxH + 0.5f && mPdfPanY < mPdfShownH - boxH - 0.5f) mPdfPanY += step;
        else pdfTurn(1, false);
        break;
    default:
        break;
    }
    mDisplayDirty = true;
    return true;
}

bool NanoMenu::pdfKey(int code) {
    if (!mPdfActive) return false;
    switch (code) {
    case KEY_UP: case KEY_DOWN: case KEY_LEFT: case KEY_RIGHT:
        return false;                                   // navPress -> pdfNav
    case BTN_TL: pdfTurn(-1, false); break;
    case BTN_TR: pdfTurn(1, false); break;
    case BTN_TL2: pdfTurn(-mPdfPage, false); break;
    case BTN_TR2: pdfTurn(pdfPageCount(), false); break;
    case BTN_SOUTH: case KEY_ENTER:                     // fit page -> fit width -> twice the width
        if (pdfPageCount() > 0) {
            float boxW, boxH;
            pdfViewBox(&boxW, &boxH);
            const float cy = mPdfShownH > 0.0f ? (mPdfPanY + boxH * 0.5f) / mPdfShownH : 0.0f;
            const float cx = mPdfShownW > 0.0f ? (mPdfPanX + boxW * 0.5f) / mPdfShownW : 0.5f;
            const float k = mPdfZoom == 0 ? 0.0f : (mPdfZoom == 1 ? 2.0f : 0.5f);
            mPdfZoom = (mPdfZoom + 1) % 3;
            nanomanual::forgetFailed(&mPdfTex, mPdfPage);
            // Keep the middle of the view where it was (fit page starts at the top).
            mPdfPanX = std::max(0.0f, cx * mPdfShownW * k - boxW * 0.5f);
            mPdfPanY = std::max(0.0f, cy * mPdfShownH * k - boxH * 0.5f);
            ps3Sfx(PS3_SFX_OK);
        }
        break;
    case BTN_EAST: case KEY_BACK: case KEY_ESC: case BTN_START: case BTN_SELECT:
        pdfClose();
        if (code == BTN_SELECT) mSelectSearchArmed = false;
        ps3Sfx(PS3_SFX_BACK);
        break;
    case KEY_F10: case BTN_MODE: case KEY_HOMEPAGE:     // leave, and let the key do its own job
        esdeOverlayCloseAll();
        return false;
    default:
        break;
    }
    mDisplayDirty = true;
    return true;
}

// Touch: a drag pans the page, freely in both directions, which zones can't express; the taps
// (turn a page, zoom, the help bar) are the zones renderPdf registers. Runs before touchZonesFrame.
void NanoMenu::pdfTouchPan() {
    float px, py;
    const bool down = mTouchDown, downEdge = down && !mTouchWasDown;
    if (!down) { mPdfTouchDrag = false; return; }
    if (!touchLogicalPx(px, py)) return;
    if (downEdge) {
        mPdfTouchX0 = mPdfTouchX = px; mPdfTouchY0 = mPdfTouchY = py;
        mPdfTouchDrag = false;
        return;
    }
    // Past touchZonesFrame's slop, so a press that is a tap there does not pan here.
    const float slop = touchSlopPx();
    if (!mPdfTouchDrag && std::hypot(px - mPdfTouchX0, py - mPdfTouchY0) >= slop) mPdfTouchDrag = true;
    if (mPdfTouchDrag) {
        mPdfPanX -= px - mPdfTouchX;
        mPdfPanY -= py - mPdfTouchY;
        mDisplayDirty = true;
    }
    mPdfTouchX = px; mPdfTouchY = py;
}

}  // namespace android
