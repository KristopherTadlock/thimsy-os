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

// See PrimeImport.h. Written, not compiled yet (decision OA-36).

#define LOG_TAG "ThimsyHwDecode"

#include "PrimeImport.h"

#include <stdint.h>
#include <string.h>

#include <vector>

#include <log/log.h>

namespace nanolinux {
namespace media {

// PrimeFrame.h writes these tokens without the EGL headers; they must be the headers' values.
static_assert(sizeof(EGLint) == sizeof(int32_t), "EGLint is 32-bit");
static_assert(egltok::kNone == EGL_NONE && egltok::kWidth == EGL_WIDTH && egltok::kHeight == EGL_HEIGHT,
              "EGL core tokens");
static_assert(egltok::kLinuxDrmFourcc == EGL_LINUX_DRM_FOURCC_EXT, "EGL_LINUX_DRM_FOURCC_EXT");
static_assert(egltok::kPlaneFd[0] == EGL_DMA_BUF_PLANE0_FD_EXT && egltok::kPlaneFd[1] == EGL_DMA_BUF_PLANE1_FD_EXT &&
                  egltok::kPlaneFd[2] == EGL_DMA_BUF_PLANE2_FD_EXT,
              "plane fds");
static_assert(egltok::kPlaneOffset[0] == EGL_DMA_BUF_PLANE0_OFFSET_EXT &&
                  egltok::kPlaneOffset[1] == EGL_DMA_BUF_PLANE1_OFFSET_EXT &&
                  egltok::kPlaneOffset[2] == EGL_DMA_BUF_PLANE2_OFFSET_EXT,
              "plane offsets");
static_assert(egltok::kPlanePitch[0] == EGL_DMA_BUF_PLANE0_PITCH_EXT &&
                  egltok::kPlanePitch[1] == EGL_DMA_BUF_PLANE1_PITCH_EXT &&
                  egltok::kPlanePitch[2] == EGL_DMA_BUF_PLANE2_PITCH_EXT,
              "plane pitches");
static_assert(egltok::kYuvColorSpaceHint == EGL_YUV_COLOR_SPACE_HINT_EXT &&
                  egltok::kSampleRangeHint == EGL_SAMPLE_RANGE_HINT_EXT &&
                  egltok::kChromaHorizontalSitingHint == EGL_YUV_CHROMA_HORIZONTAL_SITING_HINT_EXT &&
                  egltok::kChromaVerticalSitingHint == EGL_YUV_CHROMA_VERTICAL_SITING_HINT_EXT,
              "YUV hints");
static_assert(egltok::kItuRec601 == EGL_ITU_REC601_EXT && egltok::kItuRec709 == EGL_ITU_REC709_EXT &&
                  egltok::kItuRec2020 == EGL_ITU_REC2020_EXT && egltok::kYuvFullRange == EGL_YUV_FULL_RANGE_EXT &&
                  egltok::kYuvNarrowRange == EGL_YUV_NARROW_RANGE_EXT &&
                  egltok::kChromaSiting0 == EGL_YUV_CHROMA_SITING_0_EXT &&
                  egltok::kChromaSiting0_5 == EGL_YUV_CHROMA_SITING_0_5_EXT,
              "YUV hint values");
#ifdef EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT
static_assert(egltok::kPlaneModifierLo[0] == EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT &&
                  egltok::kPlaneModifierHi[0] == EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT &&
                  egltok::kPlaneModifierLo[1] == EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT &&
                  egltok::kPlaneModifierHi[1] == EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT &&
                  egltok::kPlaneModifierLo[2] == EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT &&
                  egltok::kPlaneModifierHi[2] == EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT,
              "plane modifiers");
#endif

namespace {

bool hasExtension(const char* list, const char* name) {
    if (!list) return false;
    const size_t n = strlen(name);
    for (const char* p = list; (p = strstr(p, name)) != nullptr; p += n)
        if ((p == list || p[-1] == ' ') && (p[n] == '\0' || p[n] == ' ')) return true;
    return false;
}

}  // namespace

PrimeImporter::PrimeImporter(EGLDisplay dpy) : dpy_(dpy) {
    const char* egl = eglQueryString(dpy, EGL_EXTENSIONS);
    const char* gl = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    createImage_ = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(eglGetProcAddress("eglCreateImageKHR"));
    destroyImage_ = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(eglGetProcAddress("eglDestroyImageKHR"));
    targetTexture_ = reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(
        eglGetProcAddress("glEGLImageTargetTexture2DOES"));
    modifiers_ = hasExtension(egl, "EGL_EXT_image_dma_buf_import_modifiers");
    usable_ = hasExtension(egl, "EGL_EXT_image_dma_buf_import") && hasExtension(gl, "GL_OES_EGL_image_external") &&
              createImage_ && destroyImage_ && targetTexture_;
    if (!usable_) {
        ALOGW("hardware decode: no dma-buf import into GL (EGL dma_buf_import %d, GL image_external %d, "
              "functions %d); frames will be copied",
              hasExtension(egl, "EGL_EXT_image_dma_buf_import") ? 1 : 0,
              hasExtension(gl, "GL_OES_EGL_image_external") ? 1 : 0,
              (createImage_ && destroyImage_ && targetTexture_) ? 1 : 0);
    }
}

PrimeImporter::~PrimeImporter() {
    release();
}

bool PrimeImporter::bind(const PrimeFrame& f, GLuint tex) {
    if (!usable_) return false;
    std::vector<int32_t> attrs = primeAttribs(f, modifiers_);
    if (attrs.empty()) {
        ALOGW("hardware decode: frame %dx%d fourcc 0x%08x with %d planes cannot be imported", f.width, f.height,
              f.fourcc, f.planeCount);
        return false;
    }
    EGLImageKHR image = createImage_(dpy_, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, (EGLClientBuffer) nullptr,
                                     reinterpret_cast<const EGLint*>(attrs.data()));
    if (image == EGL_NO_IMAGE_KHR) {
        ALOGW("hardware decode: eglCreateImageKHR(dma-buf, %dx%d, fourcc 0x%08x) failed: 0x%x", f.width, f.height,
              f.fourcc, eglGetError());
        return false;
    }
    while (glGetError() != GL_NO_ERROR) {
        // an earlier call's error is not this import's
    }
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, tex);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    targetTexture_(GL_TEXTURE_EXTERNAL_OES, (GLeglImageOES)image);
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        ALOGW("hardware decode: glEGLImageTargetTexture2DOES failed: 0x%x", err);
        destroyImage_(dpy_, image);
        return false;
    }
    release();
    image_ = image;
    return true;
}

void PrimeImporter::release() {
    if (image_ != EGL_NO_IMAGE_KHR && destroyImage_) destroyImage_(dpy_, image_);
    image_ = EGL_NO_IMAGE_KHR;
}

}  // namespace media
}  // namespace nanolinux
