/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 */

// NanoShadeCompile - runs the shared launch policy of custom global shaders (shade/ShadeCompile.h's
// ShadeDriver; SHADER-CUSTOM, docs/linux/DECISIONS.md CU-W40-D6-3) in Nano, on a thread of its own.
//
// Where the platform launches compiles (nanoseam::shadercompile::io(): Linux and the host) and offers
// custom presets (Cap::CustomShaders), start() starts one thread that reads the shader keys every
// 500 ms (at once after nudge()), acts on each moment (a preset picked, a custom type on or off, an
// Apply To change, the process's start) and collects a compile's end. It is a thread, not a tick
// of the render loop, because Nano draws only on change and the home exits while a game runs: the
// overlay, which may not draw for minutes, must still publish the bundle a compile the home started
// ends with. One process drives at a time (nanoseam::shadercompile::claim). Elsewhere (Android, where
// SurfaceFlinger compiles a preset itself) start() does nothing and shown() is empty.
//
// The menu reads shown() for the Custom Shader row (the compile status while it is not ok, and a
// failure's first line) and ends() to look for the new preset's parameters after a compile; a change
// wakes the render loop (FrameFlag::wake).
#pragma once

#include <string>
#include <vector>

#include "shade/ShadeCompile.h"

namespace nanoshade {

// roots: the preset browser's roots that exist (the shaderc job's --root list; canonicalised here).
// Once per process; later calls do nothing.
void start(const std::vector<std::string>& roots);

// This process changed a key (a preset picked): read the keys now rather than within 500 ms.
void nudge();

// Whether the driver runs in this process.
bool running();

// What the launcher has to say about the preset that is on (empty compile: nothing; Nano then shows
// the runner's sys.gammaos.shader.status alone). Any thread.
thimsy::shade::ShadeShown shown();

// Compiles that have ended in this process. Any thread.
unsigned long ends();

}  // namespace nanoshade
