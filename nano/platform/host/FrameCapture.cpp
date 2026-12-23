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

#define LOG_TAG "NanoHost"

#include "FrameCapture.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <vector>

#include <log/log.h>

namespace nanohost {

bool captureFramebuffer(GLuint fbo, uint32_t w, uint32_t h, bool topFirst, const std::string& path) {
    if (w == 0 || h == 0) return false;
    GLint prev = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    std::vector<unsigned char> rgba((size_t)w * h * 4, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, (GLsizei)w, (GLsizei)h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prev);
    FILE* f = fopen(path.c_str(), "wbe");
    if (!f) {
        ALOGW("capture: can't write %s: %s", path.c_str(), strerror(errno));
        return false;
    }
    fprintf(f, "P6\n%u %u\n255\n", w, h);
    std::vector<unsigned char> row((size_t)w * 3);
    bool ok = true;
    for (uint32_t y = 0; y < h && ok; y++) {
        const unsigned char* src = &rgba[(size_t)(topFirst ? y : h - 1 - y) * w * 4];
        for (uint32_t x = 0; x < w; x++) {
            row[x * 3 + 0] = src[x * 4 + 0];
            row[x * 3 + 1] = src[x * 4 + 1];
            row[x * 3 + 2] = src[x * 4 + 2];
        }
        ok = fwrite(row.data(), 1, row.size(), f) == row.size();
    }
    ok = (fclose(f) == 0) && ok;
    return ok;
}

}  // namespace nanohost
