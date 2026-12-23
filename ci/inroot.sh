# Runs in the card's root: "run PROGRAM ARGS" or "symbols FILE" (what ldd -r does).
unset XDG_CONFIG_HOME XDG_DATA_HOME XDG_CACHE_HOME XDG_STATE_HOME
export HOME=/storage XDG_RUNTIME_DIR=/tmp SDL_AUDIODRIVER=dummy VK_LOADER_DEBUG=error,driver GALLIUM_DRIVER=softpipe LIBGL_ALWAYS_SOFTWARE=1
cd /storage
what=$1; shift
case $what in
symbols) LD_TRACE_LOADED_OBJECTS=1 LD_WARN=yes LD_BIND_NOW=yes /lib/ld-linux-aarch64.so.1 "$1" ;;
run) exec "$@" ;;
esac
