// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// One PDF opened with Poppler's C++ frontend (poppler-cpp, GPL: the binary that links this is a GPL
// combined work, NOTICE; OA-43). The only file of thimsy-pdf-render that names Poppler.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace thimsy {
namespace pdfrender {

class PopplerDoc {
  public:
    enum class OpenError { None, Open, Password };

    // Opens path; nullptr with *err when it is missing, damaged, not a PDF or locked by a password.
    static std::unique_ptr<PopplerDoc> open(const std::string& path, OpenError* err);
    ~PopplerDoc();

    int pages() const;
    // The page's size in points as it is shown (crop box, after its /Rotate); false for no such page.
    bool shownSize(int page, double* w, double* h) const;
    // Draws the page into exactly w x h RGBA pixels (Protocol.h's argb32ToRgba), on white, with
    // antialiasing; false when the page can't be drawn.
    bool render(int page, int w, int h, std::vector<uint8_t>* rgba) const;

  private:
    struct Impl;
    explicit PopplerDoc(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> mImpl;
};

}  // namespace pdfrender
}  // namespace thimsy
