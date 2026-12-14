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

#include "padshell/PadShell.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>

#include "ShellGate.h"

namespace nanolinux {
namespace padshell {

int run(const char* command) {
    if (!command || !*command) {
        fprintf(stderr, "thimsy-pad-shell: no command\n");
        return 2;
    }
    const shellgate::Decision d = shellgate::classifyCommand(command);
    if (d.verdict == shellgate::Verdict::Refuse)
        fprintf(stderr, "thimsy-pad-shell: the shell gate refuses this command (%s)\n", d.shape.c_str());
    const int status = system(command);   // __wrap_system: the gate decides again and runs it
    if (status == -1) {
        perror("thimsy-pad-shell: system");
        return 127;
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 1;
}

}  // namespace padshell
}  // namespace nanolinux
