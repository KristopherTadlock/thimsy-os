# Sourced by build.sh and docker-build.sh: is an AOSP build running where this shell can see?
#
# The build host's rule: no compiles beside an AOSP build, and every WSL distro and Docker Desktop
# share one VM. pgrep sees soong_ui / ninja only in its own distro or container, so on Windows (Git
# Bash, or a WSL distro with interop) every running distro is asked too, through wsl.exe. A
# container that is not a WSL distro sees nothing of the host: aosp_blind says so.

AOSP_PATTERN='soong_ui|ninja'

# Prints where an AOSP build runs and succeeds, or fails when none is seen.
aosp_busy() {
  if command -v pgrep >/dev/null 2>&1 && pgrep -x "$AOSP_PATTERN" >/dev/null 2>&1; then
    echo "this host"
    return 0
  fi
  command -v wsl.exe >/dev/null 2>&1 || return 1
  local distro
  # wsl.exe -l writes UTF-16: drop the NULs and the carriage returns. --exec, not --: through the
  # distro's shell the | in the pattern would be a pipe.
  while IFS= read -r distro; do
    [[ -n "$distro" ]] || continue
    if MSYS_NO_PATHCONV=1 wsl.exe -d "$distro" --exec pgrep -x "$AOSP_PATTERN" >/dev/null 2>&1; then
      echo "WSL distro $distro"
      return 0
    fi
  done < <(wsl.exe -l --running -q 2>/dev/null | tr -d '\000\r')
  return 1
}

# A container (not a WSL distro, which may carry /.dockerenv when imported from an image) with no
# wsl.exe: an AOSP build on the host is invisible from here.
aosp_blind() {
  [[ -z "${WSL_DISTRO_NAME:-}" ]] && ! command -v wsl.exe >/dev/null 2>&1 &&
    [[ -f /.dockerenv || -f /run/.containerenv ]]
}
