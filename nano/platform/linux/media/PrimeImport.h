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

// A hardware-decoded frame into GL without a copy (PrimeFrame.h; decision OA-64, A59).
//
// One importer per video on the render thread, with Nano's context current. bind() makes an
// EGLImage of the frame's dma-bufs and binds it to the video's GL_TEXTURE_EXTERNAL_OES texture,
// then drops the image of the frame before (the texture keeps what it needs until rebound). The
// caller keeps the decoded AVFrame referenced until the next bind() or release(): the decoder must
// not reuse a buffer GL may still read.
//
// When bind() fails, the media back end reports Failure::kImport (HwDecode.h) and takes the copy
// path for this and every later video: the YUV planes into Nano's existing YUV textures.
//
// Written, not compiled yet (decision OA-36); needs the EGL and GLES headers, like
// display/DrmBuffersGbm.cpp, so the host tests do not build it.
#pragma once

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#include "PrimeFrame.h"

namespace nanolinux {
namespace media {

class PrimeImporter {
 public:
    explicit PrimeImporter(EGLDisplay dpy);
    ~PrimeImporter();
    PrimeImporter(const PrimeImporter&) = delete;
    PrimeImporter& operator=(const PrimeImporter&) = delete;

    // EGL_EXT_image_dma_buf_import, EGL_KHR_image_base's functions and GL_OES_EGL_image_external
    // are all there; without them every bind() fails.
    bool usable() const { return usable_; }

    // f as tex's image (tex is bound to GL_TEXTURE_EXTERNAL_OES); false when EGL or GL refuse it.
    bool bind(const PrimeFrame& f, GLuint tex);

    // Drops the current image (end of the video).
    void release();

 private:
    EGLDisplay dpy_;
    bool usable_ = false;
    bool modifiers_ = false;   // EGL_EXT_image_dma_buf_import_modifiers
    PFNEGLCREATEIMAGEKHRPROC createImage_ = nullptr;
    PFNEGLDESTROYIMAGEKHRPROC destroyImage_ = nullptr;
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC targetTexture_ = nullptr;
    EGLImageKHR image_ = EGL_NO_IMAGE_KHR;
};

}  // namespace media
}  // namespace nanolinux
