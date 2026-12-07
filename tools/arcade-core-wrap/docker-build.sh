#!/usr/bin/env bash
# Runs `build.sh android` in Docker (the hakuX image's NDK) after checking, from the host, that no
# AOSP build runs: the container can't see one (README.md here). Run it from Git Bash on Windows, a
# WSL distro or a Linux host:
#
#   tools/arcade-core-wrap/docker-build.sh
#
# Checks this shell's own processes and, on Windows, every running WSL distro (aosp_guard.sh), and
# refuses (exit 2) when soong_ui or ninja runs anywhere it can see.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
# shellcheck source=aosp_guard.sh
. "$ROOT/tools/arcade-core-wrap/aosp_guard.sh"

if where="$(aosp_busy)"; then
  echo "an AOSP build is running ($where): not compiling beside it" >&2
  exit 2
fi
cd "$ROOT"
exec docker compose run --rm -e THIMSY_AOSP_IDLE=checked arcadewrap
