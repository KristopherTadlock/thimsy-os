#!/system/bin/sh
# Thimsy's own stand-in for the first-boot script of the 1.4.4 (Nano) base, /system/bin/setup.sh: GammaOS's
# with Thimsy's patch. Written for the tests, not copied from it. It holds what the mods insert at and what
# their steps and post-install hooks use of it, so the hooks run where there is no patched AOSP tree
# (setup_sandbox.setup_text(); with a tree, the same tests run in the real script):
#   step, extract_archive, own_app_data, APP_U and APP_G, FRESH_SETUP, the walk through apps.list with its
#   conditions and hooks, the log file, and the two lines the mods look for.
#   post_flycast and post_ppsspp, which 26-emulator-settings.sh's hooks call.
# Left out: GammaOS's settings, swap files, install retries, its other apps' hooks and the default ROMs.
# test_setup_sandbox.py's tests of those need the real script.

LOG=/data/data/org.lineageos.setupwizard/files/gammaos_setup.log
exec >"$LOG" 2>&1

step() {
    echo "[setup] $*"
}
trap 'step "setup.sh exited with $?"' EXIT

FRESH_SETUP=1
if [ -e /data/setupcompleted ]; then
    FRESH_SETUP=0
fi

# Unpacks the zstd tar $1 on /.
extract_archive() {
    if [ ! -f "$1" ]; then
        step "warning: missing payload $1"
        return 1
    fi
    if ! (set -o pipefail; zstd -dc "$1" | tar -x -P -C /); then
        step "warning: $1 could not be extracted"
        return 1
    fi
}

# Gives package $1's data folder to the owner it had before the hook unpacked anything.
own_app_data() {
    if [ -z "$APP_U" ]; then
        step "warning: no owner captured for $1"
        return 1
    fi
    chown -R "$APP_U:$APP_G" "/data/data/$1"
}

# Whether an app with the condition $1 is for this device.
wanted() {
    local kb
    kb=$(awk '$1 == "MemTotal:" { print $2 }' /proc/meminfo 2>/dev/null)
    case "$1" in
        minmem:*) [ -z "$kb" ] || [ "$kb" -gt "${1#minmem:}" ] ;;
        maxmem:*) [ -n "$kb" ] && [ "$kb" -le "${1#maxmem:}" ] ;;
    esac
}

# As in the real script, a hook's standard input is the rest of the list: one that reads it takes the
# apps after its own away.
install_apps() {
    local name pkg src cond hook
    while IFS='|' read -r name pkg src cond hook; do
        case "$name" in '' | '#'*) continue ;; esac
        wanted "$cond" || continue
        if [ ! -e "$src" ]; then
            step "warning: $src is not in the image"
            continue
        fi
        if ! pm path "$pkg" >/dev/null 2>&1; then
            step "Installing $name."
            case "$(pm install -r "$src" 2>&1)" in
                *Success*) ;;
                *) step "warning: $name install failed"; continue ;;
            esac
        fi
        [ -n "$hook" ] || continue
        APP_U=$(stat -c %U "/data/data/$pkg" 2>/dev/null)
        APP_G=$(stat -c %G "/data/data/$pkg" 2>/dev/null)
        if type "$hook" >/dev/null 2>&1; then
            "$hook"
        else
            step "warning: unknown post-install hook '$hook' for $name."
        fi
    done </system/etc/gammaos/apps.list
}

post_flycast() {
    extract_archive /system/etc/flycast.tar.zst && own_app_data com.flycast.emulator
}

post_ppsspp() {
    extract_archive /system/etc/ppsspp.tar.zst && own_app_data org.ppsspp.ppsspp
    appops set --uid org.ppsspp.ppsspp MANAGE_EXTERNAL_STORAGE allow
}

step "Starting configuration of the Thimsy system..."
install_apps

mkdir -p /data/setupcompleted
step "All settings have been applied successfully."
