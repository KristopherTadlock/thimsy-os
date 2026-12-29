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

// Weak, since Android links all the unit tests into one program and NanoSvg_test.cpp has nanosvg too.
#pragma weak nsvgParseFromFile
#pragma weak nsvgParse
#pragma weak nsvgDuplicatePath
#pragma weak nsvgDelete
#pragma weak nsvgCreateRasterizer
#pragma weak nsvgRasterize
#pragma weak nsvgDeleteRasterizer
#define nsvg__parseXML nanotestParseXML   // the one of its own functions that is not static
#include "nano_test_svg.h"
