/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The fake GLES 3 (fake.h): every GL call libthimsy-plane and libthimsy-shade make, each a no-op
 * that answers as a working driver would (names handed out, shaders compiled, framebuffers
 * complete, fences signalled, no error), so the shader pass and path (c) run their real code paths
 * on the host without a GPU. It checks nothing about the pictures: the llvmpipe tests do that. The one
 * pass it does draw is the border ring's line pass (fk_gl_picture), whose readback decides what comes next.
 */
#define _GNU_SOURCE

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include <GLES3/gl3.h>

#include "fake.h"

static GLuint s_next_name = 1;
static unsigned char s_mapped[1 << 20];
static uint32_t s_read_fill;
static int s_reads;
static pthread_mutex_t s_view_lock = PTHREAD_MUTEX_INITIALIZER;
static int s_view[4], s_draw_view[4]; /* glViewport's, and the last glDrawArrays' */

void fk_gl_read_fill(uint32_t rgba) {
    __atomic_store_n(&s_read_fill, rgba, __ATOMIC_RELAXED);
    __atomic_store_n(&s_reads, 0, __ATOMIC_RELAXED);
}
void fk_gl_draw_view(int out[4]) {
    pthread_mutex_lock(&s_view_lock);
    memcpy(out, s_draw_view, sizeof(s_draw_view));
    pthread_mutex_unlock(&s_view_lock);
}
int fk_gl_reads(void) { return __atomic_load_n(&s_reads, __ATOMIC_RELAXED); }

/* The border ring's line pass (fake.h, fk_gl_picture). The state is the calling thread's, as a context's is. */
#define RUN_LOCATION 7101 /* the uniform uRun: 1 for columns, the first line, the step, the first row drawn */
#define LINES_MAX_W 4096
#define LINES_MAX_H 32
static pthread_mutex_t s_lines_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned char* s_picture;
static int s_picture_w, s_picture_h, s_float, s_lose_lines, s_hold_fences;
static struct {
    GLuint pbo;
    unsigned char* px;
} s_line_buffers[16];
static __thread unsigned char* t_lines; /* what the pass has drawn since its last readback */
static __thread GLint t_run[4], t_view[4];
static __thread int t_run_set, t_lines_w;
static __thread GLuint t_pack;

void fk_gl_float(int on) { __atomic_store_n(&s_float, on, __ATOMIC_RELAXED); }
void fk_gl_lose_lines(int count) { __atomic_store_n(&s_lose_lines, count, __ATOMIC_RELAXED); }
void fk_gl_hold_fences(int on) { __atomic_store_n(&s_hold_fences, on, __ATOMIC_RELAXED); }
void fk_gl_picture(const unsigned char* rgba, int w, int h) {
    unsigned char* next = rgba ? (unsigned char*)malloc((size_t)w * (size_t)h * 4) : NULL;
    unsigned char* old;
    if (next) memcpy(next, rgba, (size_t)w * (size_t)h * 4);
    pthread_mutex_lock(&s_lines_lock);
    old = s_picture;
    s_picture = next;
    s_picture_w = w;
    s_picture_h = h;
    pthread_mutex_unlock(&s_lines_lock);
    free(old);
}

static int clamped(int v, int n) { return v < 0 ? 0 : v >= n ? n - 1 : v; }

/* One run of the pass, into rows y to y + h. */
static void draw_run(int y, int w, int h) {
    int i, k;
    if (t_lines == NULL) t_lines = (unsigned char*)malloc((size_t)LINES_MAX_W * LINES_MAX_H * 4);
    if (t_lines == NULL || w <= 0 || w > LINES_MAX_W || y < 0 || h < 0 || y + h > LINES_MAX_H || y != t_run[3]) {
        fk_violation("line pass: a run at row %d in a viewport of %d x %d at %d", (int)t_run[3], w, h, y);
        return;
    }
    t_lines_w = w;
    pthread_mutex_lock(&s_lines_lock);
    for (k = 0; k < h; k++)
        for (i = 0; i < w; i++) {
            unsigned char* o = t_lines + ((size_t)(y + k) * (size_t)w + (size_t)i) * 4;
            const int q = t_run[1] + k * t_run[2];
            memset(o, 0, 4);
            if (s_picture)
                memcpy(o, s_picture + ((size_t)clamped(t_run[0] ? i : q, s_picture_h) * (size_t)s_picture_w +
                                       (size_t)clamped(t_run[0] ? q : i, s_picture_w)) * 4, 4);
        }
    pthread_mutex_unlock(&s_lines_lock);
}

/* The pass's rows into the bound pixel buffer's own store. */
static void keep_lines(int w, int h) {
    int i, slot = -1;
    if (w != t_lines_w || h > LINES_MAX_H) {
        fk_violation("line pass: read %d x %d of %d wide lines", w, h, t_lines_w);
        return;
    }
    pthread_mutex_lock(&s_lines_lock);
    for (i = 0; i < 16; i++)
        if (s_line_buffers[i].px && s_line_buffers[i].pbo == t_pack) slot = i;
    for (i = 0; slot < 0 && i < 16; i++)
        if (s_line_buffers[i].px == NULL) slot = i;
    if (slot >= 0) {
        if (s_line_buffers[slot].px == NULL) s_line_buffers[slot].px = (unsigned char*)malloc((size_t)LINES_MAX_W * LINES_MAX_H * 4);
        s_line_buffers[slot].pbo = t_pack;
        if (s_line_buffers[slot].px) memcpy(s_line_buffers[slot].px, t_lines, (size_t)w * (size_t)h * 4);
    }
    pthread_mutex_unlock(&s_lines_lock);
}

static GLuint name(void) { return __atomic_fetch_add(&s_next_name, 1, __ATOMIC_RELAXED); }

static void gen(GLsizei n, GLuint* out) {
    GLsizei i;
    for (i = 0; out && i < n; i++) out[i] = name();
}

void glActiveTexture(GLenum texture) { (void)texture; }
void glAttachShader(GLuint program, GLuint shader) { (void)program; (void)shader; }
void glBindAttribLocation(GLuint program, GLuint index, const GLchar* n) { (void)program; (void)index; (void)n; }
void glBindBuffer(GLenum target, GLuint buffer) {
    if (target == GL_PIXEL_PACK_BUFFER) t_pack = buffer;
}
void glBindFramebuffer(GLenum target, GLuint framebuffer) { (void)target; (void)framebuffer; }
void glBindRenderbuffer(GLenum target, GLuint renderbuffer) { (void)target; (void)renderbuffer; }
void glBindSampler(GLuint unit, GLuint sampler) { (void)unit; (void)sampler; }
void glBindTexture(GLenum target, GLuint texture) { (void)target; (void)texture; }
void glBindVertexArray(GLuint array) { (void)array; }
void glBlendEquationSeparate(GLenum modeRGB, GLenum modeAlpha) { (void)modeRGB; (void)modeAlpha; }
void glBlendFuncSeparate(GLenum sfactorRGB, GLenum dfactorRGB, GLenum sfactorAlpha, GLenum dfactorAlpha) {
    (void)sfactorRGB;
    (void)dfactorRGB;
    (void)sfactorAlpha;
    (void)dfactorAlpha;
}
void glBlitFramebuffer(GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1,
                       GLint dstY1, GLbitfield mask, GLenum filter) {
    (void)srcX0;
    (void)srcY0;
    (void)srcX1;
    (void)srcY1;
    (void)dstX0;
    (void)dstY0;
    (void)dstX1;
    (void)dstY1;
    (void)mask;
    (void)filter;
}
void glBufferData(GLenum target, GLsizeiptr size, const void* data, GLenum usage) {
    (void)target;
    (void)size;
    (void)data;
    (void)usage;
}
GLenum glCheckFramebufferStatus(GLenum target) {
    (void)target;
    return GL_FRAMEBUFFER_COMPLETE;
}
void glClear(GLbitfield mask) { (void)mask; }
void glClearColor(GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha) {
    (void)red;
    (void)green;
    (void)blue;
    (void)alpha;
}
GLenum glClientWaitSync(GLsync sync, GLbitfield flags, GLuint64 timeout) {
    (void)sync;
    (void)flags;
    (void)timeout;
    return __atomic_load_n(&s_hold_fences, __ATOMIC_RELAXED) ? GL_TIMEOUT_EXPIRED : GL_ALREADY_SIGNALED;
}
void glColorMask(GLboolean red, GLboolean green, GLboolean blue, GLboolean alpha) {
    (void)red;
    (void)green;
    (void)blue;
    (void)alpha;
}
void glCompileShader(GLuint shader) { (void)shader; }
void glCopyTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint x, GLint y, GLsizei width,
                         GLsizei height) {
    (void)target;
    (void)level;
    (void)xoffset;
    (void)yoffset;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
}
GLuint glCreateProgram(void) { return name(); }
GLuint glCreateShader(GLenum type) {
    (void)type;
    return name();
}
void glDeleteBuffers(GLsizei n, const GLuint* buffers) {
    int i, k;
    pthread_mutex_lock(&s_lines_lock);
    for (i = 0; buffers && i < n; i++)
        for (k = 0; k < 16; k++)
            if (s_line_buffers[k].px && s_line_buffers[k].pbo == buffers[i]) {
                free(s_line_buffers[k].px);
                s_line_buffers[k].px = NULL;
            }
    pthread_mutex_unlock(&s_lines_lock);
}
void glDeleteFramebuffers(GLsizei n, const GLuint* framebuffers) { (void)n; (void)framebuffers; }
void glDeleteProgram(GLuint program) { (void)program; }
void glDeleteRenderbuffers(GLsizei n, const GLuint* renderbuffers) { (void)n; (void)renderbuffers; }
void glDeleteShader(GLuint shader) { (void)shader; }
void glDeleteSync(GLsync sync) { (void)sync; }
void glDeleteTextures(GLsizei n, const GLuint* textures) { (void)n; (void)textures; }
void glDisable(GLenum cap) { (void)cap; }
void glDisableVertexAttribArray(GLuint index) { (void)index; }
void glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    (void)mode;
    (void)first;
    (void)count;
    pthread_mutex_lock(&s_view_lock);
    memcpy(s_draw_view, s_view, sizeof(s_draw_view));
    pthread_mutex_unlock(&s_view_lock);
    if (t_run_set) draw_run(t_view[1], t_view[2], t_view[3]);
    t_run_set = 0;
    fk_logf("gl-draw");
}
void glEnable(GLenum cap) { (void)cap; }
void glEnableVertexAttribArray(GLuint index) { (void)index; }
GLsync glFenceSync(GLenum condition, GLbitfield flags) {
    (void)condition;
    (void)flags;
    return (GLsync)(uintptr_t)name();
}
void glFinish(void) {}
void glFlush(void) {}
void glFramebufferRenderbuffer(GLenum target, GLenum attachment, GLenum renderbuffertarget, GLuint renderbuffer) {
    (void)target;
    (void)attachment;
    (void)renderbuffertarget;
    (void)renderbuffer;
}
void glFramebufferTexture2D(GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level) {
    (void)target;
    (void)attachment;
    (void)textarget;
    (void)texture;
    (void)level;
}
void glGenBuffers(GLsizei n, GLuint* buffers) { gen(n, buffers); }
void glGenFramebuffers(GLsizei n, GLuint* framebuffers) { gen(n, framebuffers); }
void glGenRenderbuffers(GLsizei n, GLuint* renderbuffers) { gen(n, renderbuffers); }
void glGenTextures(GLsizei n, GLuint* textures) { gen(n, textures); }
void glGenerateMipmap(GLenum target) { (void)target; }
void glGetActiveUniform(GLuint program, GLuint index, GLsizei bufSize, GLsizei* length, GLint* size, GLenum* type,
                        GLchar* n) {
    (void)program;
    (void)index;
    if (length) *length = 0;
    if (size) *size = 1;
    if (type) *type = GL_FLOAT;
    if (n && bufSize > 0) n[0] = '\0';
}
void glGetBooleanv(GLenum pname, GLboolean* data) {
    if (data == NULL) return;
    if (pname == GL_COLOR_WRITEMASK) {
        data[0] = data[1] = data[2] = data[3] = GL_TRUE;
        return;
    }
    data[0] = GL_FALSE;
}
GLenum glGetError(void) { return GL_NO_ERROR; }
void glGetFloatv(GLenum pname, GLfloat* data) {
    if (data == NULL) return;
    if (pname == GL_COLOR_CLEAR_VALUE || pname == GL_BLEND_COLOR) {
        data[0] = data[1] = data[2] = data[3] = 0.0f;
        return;
    }
    if (pname == GL_DEPTH_RANGE || pname == GL_ALIASED_LINE_WIDTH_RANGE || pname == GL_ALIASED_POINT_SIZE_RANGE) {
        data[0] = data[1] = 0.0f;
        return;
    }
    data[0] = 0.0f;
}
void glGetIntegerv(GLenum pname, GLint* data) {
    if (data == NULL) return;
    switch (pname) {
        case GL_VIEWPORT:
            data[0] = data[1] = 0;
            data[2] = 640;
            data[3] = 480;
            return;
        case GL_SCISSOR_BOX:
            data[0] = data[1] = data[2] = data[3] = 0;
            return;
        case GL_MAX_VIEWPORT_DIMS:
            data[0] = data[1] = 4096;
            return;
        case GL_MAX_TEXTURE_SIZE: data[0] = 4096; return;
        case GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS: data[0] = 16; return;
        case GL_IMPLEMENTATION_COLOR_READ_FORMAT: data[0] = GL_RGBA; return;
        case GL_IMPLEMENTATION_COLOR_READ_TYPE: data[0] = GL_UNSIGNED_BYTE; return;
        case GL_RED_BITS:
        case GL_GREEN_BITS:
        case GL_BLUE_BITS:
        case GL_ALPHA_BITS: data[0] = 8; return;
        case GL_UNPACK_ALIGNMENT: data[0] = 4; return;
        case GL_ACTIVE_TEXTURE: data[0] = GL_TEXTURE0; return;
        case GL_BLEND_SRC_RGB:
        case GL_BLEND_SRC_ALPHA: data[0] = GL_ONE; return;
        case GL_BLEND_DST_RGB:
        case GL_BLEND_DST_ALPHA: data[0] = GL_ZERO; return;
        case GL_BLEND_EQUATION_RGB:
        case GL_BLEND_EQUATION_ALPHA: data[0] = GL_FUNC_ADD; return;
        default: data[0] = 0; return;
    }
}
void glGetProgramInfoLog(GLuint program, GLsizei bufSize, GLsizei* length, GLchar* infoLog) {
    (void)program;
    if (length) *length = 0;
    if (infoLog && bufSize > 0) infoLog[0] = '\0';
}
void glGetProgramiv(GLuint program, GLenum pname, GLint* params) {
    (void)program;
    if (params == NULL) return;
    *params = (pname == GL_LINK_STATUS || pname == GL_VALIDATE_STATUS) ? GL_TRUE : 0;
}
void glGetShaderInfoLog(GLuint shader, GLsizei bufSize, GLsizei* length, GLchar* infoLog) {
    (void)shader;
    if (length) *length = 0;
    if (infoLog && bufSize > 0) infoLog[0] = '\0';
}
void glGetShaderPrecisionFormat(GLenum shadertype, GLenum precisiontype, GLint* range, GLint* precision) {
    (void)shadertype;
    (void)precisiontype;
    if (range) range[0] = range[1] = 127;
    if (precision) *precision = 23;
}
void glGetShaderiv(GLuint shader, GLenum pname, GLint* params) {
    (void)shader;
    if (params == NULL) return;
    *params = pname == GL_COMPILE_STATUS ? GL_TRUE : 0;
}
const GLubyte* glGetString(GLenum n) {
    if (n == GL_VERSION) return (const GLubyte*)"OpenGL ES 3.0 fake";
    if (n == GL_SHADING_LANGUAGE_VERSION) return (const GLubyte*)"OpenGL ES GLSL ES 3.00 fake";
    if (n == GL_EXTENSIONS)
        return (const GLubyte*)(__atomic_load_n(&s_float, __ATOMIC_RELAXED) ? "GL_EXT_color_buffer_float" : "");
    return (const GLubyte*)"fake";
}
GLint glGetUniformLocation(GLuint program, const GLchar* n) {
    (void)program;
    return n && strcmp(n, "uRun") == 0 ? RUN_LOCATION : 0;
}
void glGetVertexAttribPointerv(GLuint index, GLenum pname, void** pointer) {
    (void)index;
    (void)pname;
    if (pointer) *pointer = NULL;
}
void glGetVertexAttribiv(GLuint index, GLenum pname, GLint* params) {
    (void)index;
    if (params == NULL) return;
    *params = pname == GL_VERTEX_ATTRIB_ARRAY_SIZE ? 4 : pname == GL_VERTEX_ATTRIB_ARRAY_TYPE ? GL_FLOAT : 0;
}
GLboolean glIsEnabled(GLenum cap) {
    (void)cap;
    return GL_FALSE;
}
void glLinkProgram(GLuint program) { (void)program; }
void* glMapBufferRange(GLenum target, GLintptr offset, GLsizeiptr length, GLbitfield access) {
    unsigned char* lines = NULL;
    int i, lose;
    (void)target;
    (void)offset;
    (void)access;
    pthread_mutex_lock(&s_lines_lock);
    for (i = 0; i < 16; i++)
        if (s_line_buffers[i].px && s_line_buffers[i].pbo == t_pack) lines = s_line_buffers[i].px;
    pthread_mutex_unlock(&s_lines_lock);
    if (lines) {
        lose = __atomic_load_n(&s_lose_lines, __ATOMIC_RELAXED);
        if (lose > 0) __atomic_sub_fetch(&s_lose_lines, 1, __ATOMIC_RELAXED);
        return lose ? NULL : lines;
    }
    return length >= 0 && (size_t)length <= sizeof(s_mapped) ? s_mapped : NULL;
}
void glPixelStorei(GLenum pname, GLint param) { (void)pname; (void)param; }
void glReadBuffer(GLenum src) { (void)src; }
void glReadPixels(GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, void* pixels) {
    uint32_t fill = __atomic_load_n(&s_read_fill, __ATOMIC_RELAXED);
    (void)x;
    (void)y;
    if (pixels == NULL && t_lines_w > 0) {
        keep_lines((int)width, (int)height);
        t_lines_w = 0;
        fk_logf("gl-lines %d", (int)height);
        return;
    }
    __atomic_fetch_add(&s_reads, 1, __ATOMIC_RELAXED);
    fk_logf("gl-read %dx%d", (int)width, (int)height); /* where a readback falls among the flips */
    if (fill && pixels && format == GL_RGBA && type == GL_UNSIGNED_BYTE && width > 0 && height > 0) {
        unsigned char* p = pixels;
        size_t i, n = (size_t)width * (size_t)height;
        for (i = 0; i < n; i++) {
            p[i * 4 + 0] = (unsigned char)(fill >> 24);
            p[i * 4 + 1] = (unsigned char)(fill >> 16);
            p[i * 4 + 2] = (unsigned char)(fill >> 8);
            p[i * 4 + 3] = (unsigned char)fill;
        }
    }
}
void glScissor(GLint x, GLint y, GLsizei width, GLsizei height) {
    (void)x;
    (void)y;
    (void)width;
    (void)height;
}
void glShaderSource(GLuint shader, GLsizei count, const GLchar* const* string, const GLint* length) {
    (void)shader;
    (void)count;
    (void)string;
    (void)length;
}
void glTexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border,
                  GLenum format, GLenum type, const void* pixels) {
    (void)target;
    (void)level;
    (void)internalformat;
    (void)width;
    (void)height;
    (void)border;
    (void)format;
    (void)type;
    (void)pixels;
}
void glTexParameteri(GLenum target, GLenum pname, GLint param) {
    (void)target;
    (void)pname;
    (void)param;
}
void glUniform1f(GLint location, GLfloat v0) { (void)location; (void)v0; }
void glUniform1i(GLint location, GLint v0) { (void)location; (void)v0; }
void glUniform1ui(GLint location, GLuint v0) { (void)location; (void)v0; }
void glUniform2f(GLint location, GLfloat v0, GLfloat v1) {
    (void)location;
    (void)v0;
    (void)v1;
}
void glUniform4f(GLint location, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3) {
    (void)location;
    (void)v0;
    (void)v1;
    (void)v2;
    (void)v3;
}
void glUniform4i(GLint location, GLint v0, GLint v1, GLint v2, GLint v3) {
    if (location != RUN_LOCATION) return;
    t_run[0] = v0;
    t_run[1] = v1;
    t_run[2] = v2;
    t_run[3] = v3;
    t_run_set = 1;
}
void glUniformMatrix3fv(GLint location, GLsizei count, GLboolean transpose, const GLfloat* value) {
    (void)location;
    (void)count;
    (void)transpose;
    (void)value;
}
void glUniformMatrix4fv(GLint location, GLsizei count, GLboolean transpose, const GLfloat* value) {
    (void)location;
    (void)count;
    (void)transpose;
    (void)value;
}
GLboolean glUnmapBuffer(GLenum target) {
    (void)target;
    return GL_TRUE;
}
void glUseProgram(GLuint program) { (void)program; }
void glVertexAttribDivisor(GLuint index, GLuint divisor) { (void)index; (void)divisor; }
void glVertexAttribIPointer(GLuint index, GLint size, GLenum type, GLsizei stride, const void* pointer) {
    (void)index;
    (void)size;
    (void)type;
    (void)stride;
    (void)pointer;
}
void glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride,
                           const void* pointer) {
    (void)index;
    (void)size;
    (void)type;
    (void)normalized;
    (void)stride;
    (void)pointer;
}
void glViewport(GLint x, GLint y, GLsizei width, GLsizei height) {
    t_view[0] = x;
    t_view[1] = y;
    t_view[2] = width;
    t_view[3] = height;
    pthread_mutex_lock(&s_view_lock);
    s_view[0] = x;
    s_view[1] = y;
    s_view[2] = width;
    s_view[3] = height;
    pthread_mutex_unlock(&s_view_lock);
}

/* The shared runner's calls (nano/shade/gl/ShadeGlRunner.c, SHADE-CHAIN): format 2's attributes,
 * its typed uniforms and the integer targets' clears. */
void glClearBufferiv(GLenum buffer, GLint drawbuffer, const GLint* value) {
    (void)buffer;
    (void)drawbuffer;
    (void)value;
}
void glClearBufferuiv(GLenum buffer, GLint drawbuffer, const GLuint* value) {
    (void)buffer;
    (void)drawbuffer;
    (void)value;
}
void glGetActiveUniformsiv(GLuint program, GLsizei uniformCount, const GLuint* uniformIndices, GLenum pname,
                           GLint* params) {
    GLsizei i;
    (void)program;
    (void)pname;
    (void)uniformIndices;
    for (i = 0; params && i < uniformCount; i++) params[i] = -1; /* no uniform block */
}
GLint glGetAttribLocation(GLuint program, const GLchar* n) {
    (void)program;
    if (n && (strcmp(n, "aPosition") == 0 || strcmp(n, "Position") == 0)) return 0;
    if (n && strcmp(n, "TexCoord") == 0) return 1;
    return -1;
}
void glUniform2fv(GLint location, GLsizei count, const GLfloat* value) {
    (void)location;
    (void)count;
    (void)value;
}
void glUniform3fv(GLint location, GLsizei count, const GLfloat* value) {
    (void)location;
    (void)count;
    (void)value;
}
void glUniform4fv(GLint location, GLsizei count, const GLfloat* value) {
    (void)location;
    (void)count;
    (void)value;
}
void glUniform2i(GLint location, GLint v0, GLint v1) {
    (void)location;
    (void)v0;
    (void)v1;
}
void glUniform2ui(GLint location, GLuint v0, GLuint v1) {
    (void)location;
    (void)v0;
    (void)v1;
}
void glUniform4ui(GLint location, GLuint v0, GLuint v1, GLuint v2, GLuint v3) {
    (void)location;
    (void)v0;
    (void)v1;
    (void)v2;
    (void)v3;
}
void glVertexAttrib4f(GLuint index, GLfloat x, GLfloat y, GLfloat z, GLfloat w) {
    (void)index;
    (void)x;
    (void)y;
    (void)z;
    (void)w;
}
