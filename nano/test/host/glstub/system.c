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

/* What the generic stubs need where the machine's own EGL and GLES are linked (HEADLESS_GL=system): the
 * functions those libraries do not export are stubbed as with glue.c, and named once. */
#include <stdio.h>

#include "glstub.h"

void glstub_note_generic(const char* name, int* seen) {
    if (__atomic_exchange_n(seen, 1, __ATOMIC_RELAXED) == 0) fprintf(stderr, "glstub: %s is not in this GL\n", name);
}
