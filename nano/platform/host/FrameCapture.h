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

// A frame the host shows, written to a file.
#pragma once

#include <GLES2/gl2.h>

#include <cstdint>
#include <string>

namespace nanohost {

// Reads `fbo` (w x h, RGBA; 0: the current surface) back and writes it as a binary PPM, top row first.
// topFirst: the first row GL reads is already the top one, as with the PRIME Y-flip in the matrix
// (DrmHost.cpp); a window's first row is its bottom one.
bool captureFramebuffer(GLuint fbo, uint32_t w, uint32_t h, bool topFirst, const std::string& path);

}  // namespace nanohost
