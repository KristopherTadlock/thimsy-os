// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

#include "io/PopplerDoc.h"

#include <poppler-document.h>
#include <poppler-global.h>
#include <poppler-image.h>
#include <poppler-page-renderer.h>
#include <poppler-page.h>

#include "core/Protocol.h"

namespace thimsy {
namespace pdfrender {

namespace {

int rotationOf(const poppler::page& p) {
    switch (p.orientation()) {
        case poppler::page::landscape: return 90;
        case poppler::page::upside_down: return 180;
        case poppler::page::seascape: return 270;
        default: return 0;
    }
}

}  // namespace

struct PopplerDoc::Impl {
    std::unique_ptr<poppler::document> doc;
};

PopplerDoc::PopplerDoc(std::unique_ptr<Impl> impl) : mImpl(std::move(impl)) {}
PopplerDoc::~PopplerDoc() = default;

std::unique_ptr<PopplerDoc> PopplerDoc::open(const std::string& path, OpenError* err) {
    std::unique_ptr<poppler::document> doc(poppler::document::load_from_file(path));
    if (!doc) {
        *err = OpenError::Open;
        return nullptr;
    }
    // Poppler hands back a document it could not decrypt, locked.
    if (doc->is_locked()) {
        *err = OpenError::Password;
        return nullptr;
    }
    *err = OpenError::None;
    std::unique_ptr<Impl> impl(new Impl());
    impl->doc = std::move(doc);
    return std::unique_ptr<PopplerDoc>(new PopplerDoc(std::move(impl)));
}

int PopplerDoc::pages() const { return mImpl->doc->pages(); }

bool PopplerDoc::shownSize(int page, double* w, double* h) const {
    if (page < 0 || page >= pages()) return false;
    std::unique_ptr<poppler::page> p(mImpl->doc->create_page(page));
    if (!p) return false;
    const poppler::rectf box = p->page_rect(poppler::crop_box);
    thimsy::pdfrender::shownSize(box.width(), box.height(), rotationOf(*p), w, h);
    return true;
}

bool PopplerDoc::render(int page, int w, int h, std::vector<uint8_t>* rgba) const {
    rgba->clear();
    if (page < 0 || page >= pages() || w < 1 || h < 1 || w > kMaxDim || h > kMaxDim) return false;
    std::unique_ptr<poppler::page> p(mImpl->doc->create_page(page));
    if (!p) return false;
    const poppler::rectf box = p->page_rect(poppler::crop_box);
    double sw = 0.0, sh = 0.0, xres = 72.0, yres = 72.0;
    thimsy::pdfrender::shownSize(box.width(), box.height(), rotationOf(*p), &sw, &sh);
    resolutionFor(sw, sh, w, h, &xres, &yres);
    poppler::page_renderer r;
    r.set_render_hint(poppler::page_renderer::antialiasing, true);
    r.set_render_hint(poppler::page_renderer::text_antialiasing, true);
    r.set_paper_color(0xffffffff);
    r.set_image_format(poppler::image::format_argb32);
    // The page's own /Rotate is applied by Poppler; rotate_0 adds nothing to it. The slice (0, 0,
    // w, h) is exactly the size asked, whatever the rounding of the page at these resolutions.
    const poppler::image img = r.render_page(p.get(), xres, yres, 0, 0, w, h, poppler::rotate_0);
    if (!img.is_valid() || img.format() != poppler::image::format_argb32) return false;
    rgba->resize((size_t)w * (size_t)h * 4);
    argb32ToRgba(reinterpret_cast<const uint8_t*>(img.const_data()), img.width(), img.height(),
                 img.bytes_per_row(), w, h, rgba->data());
    return true;
}

}  // namespace pdfrender
}  // namespace thimsy
