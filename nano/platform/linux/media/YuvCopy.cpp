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

// See YuvCopy.h. Empty without NANO_MEDIA_FFMPEG.

#ifdef NANO_MEDIA_FFMPEG

#define LOG_TAG "ThimsyMedia"

#include "YuvCopy.h"

#include <stdint.h>
#include <string.h>

#include <string>

extern "C" {
#include <libavutil/pixdesc.h>
}

#include <log/log.h>

namespace nanolinux {
namespace media {

const enum AVPixelFormat kCopyFormats[] = {AV_PIX_FMT_NV12, AV_PIX_FMT_P010LE, AV_PIX_FMT_YUV420P,
                                           AV_PIX_FMT_YUVJ420P, AV_PIX_FMT_YUV420P10LE};
const int kCopyFormatCount = (int)(sizeof(kCopyFormats) / sizeof(kCopyFormats[0]));

YuvLayout layoutOf(int f) {
    switch (f) {
        case AV_PIX_FMT_NV12: return YuvLayout::kNv12;
        case AV_PIX_FMT_P010LE: return YuvLayout::kP010;
        case AV_PIX_FMT_YUV420P:
        case AV_PIX_FMT_YUVJ420P: return YuvLayout::kI420;
        case AV_PIX_FMT_YUV420P10LE: return YuvLayout::kI420Ten;
        default: return YuvLayout::kNone;
    }
}

namespace {

const char kVertexShader[] =
    "attribute vec2 aPos;\n"
    "varying vec2 vUv;\n"
    "void main() {\n"
    "    vUv = aPos;\n"
    "    gl_Position = vec4(aPos * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

// TWO_PLANE: NV12 or P010; else three planes. DEEP: 16-bit samples as two bytes (low in L or R/B,
// high in A or G/A), put together with highp where the GPU has it.
const char kFragmentShader[] = R"(
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif
varying vec2 vUv;
uniform sampler2D uY;
uniform sampler2D uU;
uniform sampler2D uV;
uniform float uScaleY;
uniform float uScaleU;
uniform float uScaleV;
uniform float uSample;
uniform mat3 uMatrix;
uniform vec3 uOffset;
float word(vec2 lowHigh) {
    return (lowHigh.y * 65280.0 + lowHigh.x * 255.0) / 65535.0;
}
void main() {
    vec3 yuv;
#ifdef DEEP
    yuv.x = word(texture2D(uY, vec2(vUv.x * uScaleY, vUv.y)).ra);
#ifdef TWO_PLANE
    vec4 c = texture2D(uU, vec2(vUv.x * uScaleU, vUv.y));
    yuv.y = word(c.rg);
    yuv.z = word(c.ba);
#else
    yuv.y = word(texture2D(uU, vec2(vUv.x * uScaleU, vUv.y)).ra);
    yuv.z = word(texture2D(uV, vec2(vUv.x * uScaleV, vUv.y)).ra);
#endif
#else
    yuv.x = texture2D(uY, vec2(vUv.x * uScaleY, vUv.y)).r;
#ifdef TWO_PLANE
    vec4 c = texture2D(uU, vec2(vUv.x * uScaleU, vUv.y));
    yuv.y = c.r;
    yuv.z = c.a;
#else
    yuv.y = texture2D(uU, vec2(vUv.x * uScaleU, vUv.y)).r;
    yuv.z = texture2D(uV, vec2(vUv.x * uScaleV, vUv.y)).r;
#endif
#endif
    vec3 rgb = uMatrix * (yuv * uSample - uOffset);
    gl_FragColor = vec4(clamp(rgb, 0.0, 1.0), 1.0);
}
)";

bool hasExtension(const char* list, const char* name) {
    if (!list) return false;
    const size_t n = strlen(name);
    for (const char* p = list; (p = strstr(p, name)) != nullptr; p += n)
        if ((p == list || p[-1] == ' ') && (p[n] == '\0' || p[n] == ' ')) return true;
    return false;
}

GLuint compileShader(GLenum type, const std::string& source) {
    GLuint s = glCreateShader(type);
    if (!s) return 0;
    const char* text = source.c_str();
    glShaderSource(s, 1, &text, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = {};
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        ALOGW("video copy: shader does not compile: %s", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

YuvSpace spaceOf(const AVFrame* f) {
    switch (f->colorspace) {
        case AVCOL_SPC_BT709: return YuvSpace::kBt709;
        case AVCOL_SPC_BT470BG:
        case AVCOL_SPC_SMPTE170M: return YuvSpace::kBt601;
        case AVCOL_SPC_BT2020_NCL:
        case AVCOL_SPC_BT2020_CL: return YuvSpace::kBt2020;
        default: return YuvSpace::kUnknown;
    }
}

YuvRange rangeOf(const AVFrame* f) {
    if (f->color_range == AVCOL_RANGE_JPEG) return YuvRange::kFull;
    if (f->color_range == AVCOL_RANGE_MPEG) return YuvRange::kNarrow;
    return f->format == AV_PIX_FMT_YUVJ420P ? YuvRange::kFull : YuvRange::kUnknown;
}

// The GL state draw() changes, put back afterwards: NanoVideo calls updateTexImage in the middle of
// Nano's own drawing.
struct SavedState {
    GLint fbo = 0, program = 0, activeTexture = GL_TEXTURE0, arrayBuffer = 0, unpackAlignment = 4;
    GLint viewport[4] = {0, 0, 0, 0};
    GLint textures[3] = {0, 0, 0};
    GLboolean blend = GL_FALSE, scissor = GL_FALSE, depth = GL_FALSE, cull = GL_FALSE, stencil = GL_FALSE;
    GLint attribEnabled = 0, attribSize = 4, attribType = GL_FLOAT, attribNormalized = 0, attribStride = 0;
    GLint attribBuffer = 0;
    void* attribPointer = nullptr;

    void save() {
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fbo);
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &arrayBuffer);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &unpackAlignment);
        glGetIntegerv(GL_VIEWPORT, viewport);
        for (int i = 0; i < 3; i++) {
            glActiveTexture(GL_TEXTURE0 + i);
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &textures[i]);
        }
        blend = glIsEnabled(GL_BLEND);
        scissor = glIsEnabled(GL_SCISSOR_TEST);
        depth = glIsEnabled(GL_DEPTH_TEST);
        cull = glIsEnabled(GL_CULL_FACE);
        stencil = glIsEnabled(GL_STENCIL_TEST);
        glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &attribEnabled);
        glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_SIZE, &attribSize);
        glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_TYPE, &attribType);
        glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &attribNormalized);
        glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &attribStride);
        glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &attribBuffer);
        glGetVertexAttribPointerv(0, GL_VERTEX_ATTRIB_ARRAY_POINTER, &attribPointer);
    }

    static void enable(GLenum cap, GLboolean on) {
        if (on) {
            glEnable(cap);
        } else {
            glDisable(cap);
        }
    }

    void restore() const {
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)fbo);
        glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        glUseProgram((GLuint)program);
        for (int i = 0; i < 3; i++) {
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GL_TEXTURE_2D, (GLuint)textures[i]);
        }
        glActiveTexture((GLenum)activeTexture);
        glBindBuffer(GL_ARRAY_BUFFER, (GLuint)attribBuffer);
        glVertexAttribPointer(0, attribSize, (GLenum)attribType, attribNormalized ? GL_TRUE : GL_FALSE, attribStride,
                              attribPointer);
        if (attribEnabled) {
            glEnableVertexAttribArray(0);
        } else {
            glDisableVertexAttribArray(0);
        }
        glBindBuffer(GL_ARRAY_BUFFER, (GLuint)arrayBuffer);
        glPixelStorei(GL_UNPACK_ALIGNMENT, unpackAlignment);
        enable(GL_BLEND, blend);
        enable(GL_SCISSOR_TEST, scissor);
        enable(GL_DEPTH_TEST, depth);
        enable(GL_CULL_FACE, cull);
        enable(GL_STENCIL_TEST, stencil);
    }
};

}  // namespace

YuvCopy::YuvCopy() : dpy_(eglGetCurrentDisplay()) {}

YuvCopy::~YuvCopy() {
    releaseTarget();
    for (Program& p : programs_)
        if (p.id) glDeleteProgram(p.id);
    glDeleteTextures(3, planes_);
    if (vbo_) glDeleteBuffers(1, &vbo_);
}

void YuvCopy::failOnce(const char* what) {
    if (!failed_) ALOGW("video copy: %s; copied frames are not shown", what);
    failed_ = true;
}

bool YuvCopy::ensureFunctions() {
    if (functionsChecked_) return functionsOk_;
    functionsChecked_ = true;
    const char* egl = eglQueryString(dpy_, EGL_EXTENSIONS);
    createImage_ = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(eglGetProcAddress("eglCreateImageKHR"));
    destroyImage_ = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(eglGetProcAddress("eglDestroyImageKHR"));
    functionsOk_ = hasExtension(egl, "EGL_KHR_gl_texture_2D_image") && createImage_ && destroyImage_;
    if (!functionsOk_) failOnce("no EGL_KHR_gl_texture_2D_image (the RGBA texture cannot reach the external one)");
    return functionsOk_;
}

void YuvCopy::releaseTarget() {
    if (image_ != EGL_NO_IMAGE_KHR && destroyImage_) destroyImage_(dpy_, image_);
    image_ = EGL_NO_IMAGE_KHR;
    if (fbo_) glDeleteFramebuffers(1, &fbo_);
    if (target_) glDeleteTextures(1, &target_);
    fbo_ = 0;
    target_ = 0;
    targetW_ = targetH_ = 0;
}

bool YuvCopy::ensureTarget(int width, int height) {
    if (target_ && fbo_ && image_ != EGL_NO_IMAGE_KHR && width == targetW_ && height == targetH_) return true;
    releaseTarget();
    glGenTextures(1, &target_);
    glBindTexture(GL_TEXTURE_2D, target_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glGenFramebuffers(1, &fbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target_, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        failOnce("the RGBA framebuffer is incomplete");
        releaseTarget();
        return false;
    }
    const EGLint attrs[] = {EGL_GL_TEXTURE_LEVEL_KHR, 0, EGL_NONE};
    image_ = createImage_(dpy_, eglGetCurrentContext(), EGL_GL_TEXTURE_2D_KHR,
                          (EGLClientBuffer)(uintptr_t)target_, attrs);
    if (image_ == EGL_NO_IMAGE_KHR) {
        ALOGW("video copy: eglCreateImageKHR(GL texture %dx%d) failed: 0x%x", width, height, eglGetError());
        failOnce("no EGLImage of the RGBA texture");
        releaseTarget();
        return false;
    }
    imageSerial_++;
    targetW_ = width;
    targetH_ = height;
    return true;
}

bool YuvCopy::ensureProgram(int index, bool twoPlane, bool deep) {
    Program& p = programs_[index];
    if (p.id) return true;
    std::string defines;
    if (twoPlane) defines += "#define TWO_PLANE 1\n";
    if (deep) defines += "#define DEEP 1\n";
    const GLuint vs = compileShader(GL_VERTEX_SHADER, kVertexShader);
    const GLuint fs = compileShader(GL_FRAGMENT_SHADER, defines + kFragmentShader);
    GLuint prog = (vs && fs) ? glCreateProgram() : 0;
    if (prog) {
        glAttachShader(prog, vs);
        glAttachShader(prog, fs);
        glBindAttribLocation(prog, 0, "aPos");
        glLinkProgram(prog);
        GLint ok = 0;
        glGetProgramiv(prog, GL_LINK_STATUS, &ok);
        if (!ok) {
            char log[512] = {};
            glGetProgramInfoLog(prog, sizeof(log), nullptr, log);
            ALOGW("video copy: program does not link: %s", log);
            glDeleteProgram(prog);
            prog = 0;
        }
    }
    if (vs) glDeleteShader(vs);
    if (fs) glDeleteShader(fs);
    if (!prog) {
        failOnce("the YUV shader failed");
        return false;
    }
    p.id = prog;
    p.y = glGetUniformLocation(prog, "uY");
    p.u = glGetUniformLocation(prog, "uU");
    p.v = glGetUniformLocation(prog, "uV");
    p.scaleY = glGetUniformLocation(prog, "uScaleY");
    p.scaleU = glGetUniformLocation(prog, "uScaleU");
    p.scaleV = glGetUniformLocation(prog, "uScaleV");
    p.sample = glGetUniformLocation(prog, "uSample");
    p.matrix = glGetUniformLocation(prog, "uMatrix");
    p.offset = glGetUniformLocation(prog, "uOffset");
    return true;
}

void YuvCopy::upload(int plane, const UploadPlan& plan, const uint8_t* data) {
    const PlaneUpload& u = plan.plane[plane];
    glBindTexture(GL_TEXTURE_2D, planes_[plane]);
    const GLint filter = plan.nearest ? GL_NEAREST : GL_LINEAR;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (planeW_[plane] != u.texWidth || planeH_[plane] != u.texHeight || planeFormat_[plane] != u.glFormat) {
        glTexImage2D(GL_TEXTURE_2D, 0, (GLint)u.glFormat, u.texWidth, u.texHeight, 0, (GLenum)u.glFormat,
                     GL_UNSIGNED_BYTE, data);
        planeW_[plane] = u.texWidth;
        planeH_[plane] = u.texHeight;
        planeFormat_[plane] = u.glFormat;
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, u.texWidth, u.texHeight, (GLenum)u.glFormat, GL_UNSIGNED_BYTE, data);
    }
}

bool YuvCopy::draw(const AVFrame* f) {
    if (!f) return false;
    const YuvLayout layout = layoutOf(f->format);
    const UploadPlan plan = planUpload(layout, f->width, f->height, f->linesize);
    if (plan.planes == 0) {
        ALOGW("video copy: a %dx%d %s frame cannot be drawn", f->width, f->height,
              av_get_pix_fmt_name((enum AVPixelFormat)f->format));
        return false;
    }
    if (!ensureFunctions()) return false;

    SavedState saved;
    saved.save();
    while (glGetError() != GL_NO_ERROR) {
        // an earlier call's error is not this draw's
    }
    const int index = (plan.planes == 2 ? 0 : 2) + (plan.nearest ? 1 : 0);
    bool ok = ensureTarget(f->width, f->height) && ensureProgram(index, plan.planes == 2, plan.nearest);
    if (ok) {
        if (!planes_[0]) glGenTextures(3, planes_);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        for (int p = 0; p < plan.planes; p++) {
            glActiveTexture(GL_TEXTURE0 + p);
            upload(p, plan, f->data[p]);
        }
        if (!vbo_) {
            static const GLfloat kQuad[8] = {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f};
            glGenBuffers(1, &vbo_);
            glBindBuffer(GL_ARRAY_BUFFER, vbo_);
            glBufferData(GL_ARRAY_BUFFER, sizeof(kQuad), kQuad, GL_STATIC_DRAW);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
        glViewport(0, 0, f->width, f->height);
        glDisable(GL_BLEND);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glDisable(GL_STENCIL_TEST);
        const Program& pr = programs_[index];
        glUseProgram(pr.id);
        glUniform1i(pr.y, 0);
        glUniform1i(pr.u, 1);
        if (pr.v >= 0) glUniform1i(pr.v, 2);
        glUniform1f(pr.scaleY, plan.plane[0].uScale);
        glUniform1f(pr.scaleU, plan.plane[1].uScale);
        if (pr.scaleV >= 0) glUniform1f(pr.scaleV, plan.plane[2].uScale);
        const YuvMatrix m = yuvMatrix(layout, spaceOf(f), rangeOf(f), f->height);
        glUniform1f(pr.sample, m.sampleScale);
        glUniformMatrix3fv(pr.matrix, 1, GL_FALSE, m.matrix);
        glUniform3fv(pr.offset, 1, m.offset);
        glBindBuffer(GL_ARRAY_BUFFER, vbo_);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        const GLenum err = glGetError();
        if (err != GL_NO_ERROR) {
            if (!failed_) ALOGW("video copy: drawing a %dx%d frame failed: 0x%x", f->width, f->height, err);
            failed_ = true;
            // A plane the GPU had no memory for has no storage: the next frame allocates them again.
            for (int& w : planeW_) w = 0;
            ok = false;
        }
    }
    saved.restore();
    return ok;
}

}  // namespace media
}  // namespace nanolinux

#endif  // NANO_MEDIA_FFMPEG
