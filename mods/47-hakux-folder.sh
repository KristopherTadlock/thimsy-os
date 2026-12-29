#!/usr/bin/env bash
# Gives hakuX its Xbox games folder at first boot, so it opens on its library
# rather than its own folder setup. Runs after 40-added-apps.sh.
#
# hakuX has no storage permission: it lists only folders picked in Android's
# folder picker. So setup makes ROMs/<the Xbox system's folder> on internal
# storage, asks system_server to give hakuX that folder as if picked there
# (NanoNetBridge's uri_grant, the command Nano sends for Azahar's folder after
# Move Emulator Files to microSD), then extracts hakuX's settings naming it,
# as 45-armsx2-malisx2.sh does ARMSX2's. After that Nano keeps hakuX's folders
# to Game Settings (NanoMenuHakux.cpp), and gives this one itself if setup
# could not. Only a fresh hakuX gets it: a setup re-run keeps the user's
# folders. The folder is given only on the 1.4.4 (Nano) base, whose
# system_server has the bridge.
#
# It also makes PanVK (Thimsy's thimsy8 build, added-apps.txt) hakuX's Vulkan
# driver on a Mali GPU. hakuX has no driver setting: it loads the driver its
# GPU driver screen unpacked into files/gpu_driver (meta.json, the library,
# and .hakux_package naming the package; empty: the system driver), and lists
# the packages in Android/data/<package>/files/gpu_drivers (GpuDriverHelper.kt
# at a7cdb5a). So setup unpacks PanVK's zip there as that screen does, and
# puts PanVK's and MaliSX2's zips in its list, so either is a tap away. Only
# while hakuX has no driver and no package, and setup never did it before: a
# driver the user added, or the system driver picked after, stays. This part
# needs no bridge, so it runs on both bases: on 1.2 after hakuX's install.
#
# Usage: 47-hakux-folder.sh SYSTEM_DIR CACHE_DIR
set -euo pipefail

SYSTEM="$1"
ETC="$SYSTEM/etc"
SETUP="$SYSTEM/bin/setup.sh"
MODS="$(cd "$(dirname "$0")" && pwd)"
PKG="com.rfandango.haku_x"
PACK="hakux.tar.zst"
# PanVK's driver package (added-apps.txt, 48-panvk.sh), unpacked as hakuX's
# driver; MaliSX2's is listed beside it. The driver pack is a .tar.gz, which
# both bases' setup can extract.
PANVK_ZIP="Mesa-PanVK-26.3.1-thimsy8.zip"
MALISX2_ZIP="malisx2-0.7.1.zip"
DRIVER_PACK="hakux-panvk.tar.gz"
work="$(realpath -m "$2")/hakux-folder"
source "$MODS/../scripts/modlib.sh"

nano=0
is_nano_base "$SYSTEM" && nano=1
if ((nano)); then
  installed() { sudo grep -q "^[^#][^|]*|${PKG//./\\.}|" "$ETC/gammaos/apps.list"; }
else
  installed() { sudo grep -q '^pm install /system/etc/hakuX-.*\.apk$' "$SETUP"; }
fi
if ! installed; then
  echo "hakuX isn't in added-apps.txt; skipping"
  exit 0
fi
panvk=0
[[ -f "$ETC/$PANVK_ZIP" ]] && panvk=1
if ((!nano && !panvk)); then
  echo "hakuX gets its folder only on the 1.4.4 base, and PanVK only with its package; skipping"
  exit 0
fi
if ((nano)); then
  # The ROMs folder of the system hakuX plays (nano-systems.txt: "xbox ... player=xbox.com.rfandango.haku_x").
  folder="$(awk -v pkg="$PKG" '$1 !~ /^#/ { for (i = 2; i <= NF; i++)
    if ($i ~ /^(player|package)=/ && (substr($i, length($i) - length(pkg) + 1) == pkg)) { print $1; exit } }' \
    "$MODS/nano-systems.txt")"
  if [[ ! "$folder" =~ ^[A-Za-z0-9_-]+$ ]]; then
    echo "no system in nano-systems.txt plays hakuX; skipping"
    exit 0
  fi
  uri="content://com.android.externalstorage.documents/tree/primary%3AROMs%2F$folder"
fi
app="data/data/$PKG"
stored="/system/etc/$PANVK_ZIP"
listed="\$store/$PANVK_ZIP"
if [[ -f "$ETC/$MALISX2_ZIP" ]]; then
  stored+=" /system/etc/$MALISX2_ZIP"
  listed+=" \$store/$MALISX2_ZIP"
fi

rm -rf "$work"
mkdir -p "$work"
# The PanVK step, for either base. Usage: driver_lines LOG OWN, where LOG and
# OWN are the base's way to write to the setup log and to give hakuX its files.
driver_lines() {
  cat <<EOF
# PanVK as hakuX's Vulkan driver on a Mali GPU: unpacked where hakuX's GPU driver screen puts the
# driver in use, with its package (and MaliSX2's) in that screen's list. Not when hakuX has a
# package, or a driver other than setup's own unfinished PanVK, or setup did this before
# (.thimsy_gpu_driver, written last): the user's choice stays.
hakux_gpu_driver() {
    local data=/sdcard/Android/data/$PKG drv=/$app/files/gpu_driver mark=/$app/files/.thimsy_gpu_driver
    local store=/sdcard/Android/data/$PKG/files/gpu_drivers u g a e
    [ -e /dev/mali0 ] || return 0
    [ -e \$mark ] && return 0
    ls \$store/*.zip >/dev/null 2>&1 && return 0
    if [ -n "\$(ls -A \$drv 2>/dev/null)" ] && [ "\$(cat \$drv/.hakux_package 2>/dev/null)" != $PANVK_ZIP ]; then
        return 0
    fi
    u=\$(stat -c %U /$app) && g=\$(stat -c %G /$app) || return 1
    $1 "Setting up the PanVK driver in hakuX."
    # What this step makes, removed if a step fails: the next setup run then tries again, and
    # hakuX is not left with root's folders it cannot write.
    a=\$drv
    [ -d /$app/files ] || a=/$app/files
    e="$listed"
    [ -d \$store ] || e=\$store
    [ -d \$data/files ] || e=\$data/files
    [ -d \$data ] || e=\$data
    # The Android/data folders and zips get the owner and mode vold gives an app's own (app,
    # ext_data_rw, 2770 and 660), as Nano's BIOS installer does: setup's umask is 077.
    if tar -xzf /system/etc/$DRIVER_PACK -C / && $2 && restorecon -RD /$app/files && \\
        mkdir -p \$store && cp $stored \$store/ && chown -R "\$u:ext_data_rw" \$data && \\
        chmod 2770 \$data \$data/files \$store && chmod 660 $listed && \\
        echo $PANVK_ZIP >\$mark && chown "\$u:\$g" \$mark && chmod 660 \$mark && restorecon \$mark; then
        return 0
    fi
    rm -rf \$a \$e \$mark
    $1 "warning: PanVK was not set up in hakuX; the next setup run tries again."
    return 1
}
EOF
}
# The setup lines go in last: when setup.sh already has them, this mod ran on
# the image before. On 1.4.4 they are hakuX's post-install hook; 1.2 runs the
# PanVK step after hakuX's install.
if ((nano)); then
  setup_lines="$work/hook.sh"
  cat >"$setup_lines" <<EOF
# Gives hakuX a folder ("primary" or a card's uuid, then ROMs/<folder>) as if picked in Android's
# folder picker: NanoNetBridge's uri_grant, sent as Nano's sdUriGrant sends it.
hakux_uri_grant() {
    local i n next
    for i in \$(seq 1 30); do
        [ "\$(getprop sys.gammaos.nano.net_generation)" -gt 0 ] 2>/dev/null && break
        sleep 1
    done
    setprop sys.gammaos.nano.uri_grant ""
    for n in 1 2; do   # a Wi-Fi command Nano sends meanwhile replaces it unread
        # The number after the last command's: the bridge drops what is not above it, and Nano, which counts
        # in milliseconds since the boot, comes next. expr, since the shell's own sums may have 32 bits.
        next=\$(getprop sys.gammaos.nano.net_cmd)
        next=\$(expr "\${next%%|*}" + 1 2>/dev/null) || next=1
        setprop sys.gammaos.nano.net_cmd "\$next|uri_grant|$PKG|\$1|\$2"
        for i in \$(seq 1 50); do
            case "\$(getprop sys.gammaos.nano.uri_grant)" in
                "ok|$PKG") return 0 ;;
                "fail|$PKG") break 2 ;;   # another package's answer: still waiting
            esac
            sleep 0.1
        done
    done
    step "warning: hakuX was not given \$2; Nano gives it later."
    return 1
}

EOF
  if ((panvk)); then
    { driver_lines step "own_app_data $PKG"; echo; } >>"$setup_lines"
  fi
  echo "post_hakux() {" >>"$setup_lines"
  if ((panvk)); then
    echo "    hakux_gpu_driver" >>"$setup_lines"
  fi
  cat >>"$setup_lines" <<EOF
    # Only when hakuX has no settings yet: a re-run keeps the user's folders.
    [ -e /$app/shared_prefs/x1box_prefs.xml ] && return 0
    step "Giving hakuX the Xbox games folder."
    mkdir -p /sdcard/ROMs/$folder && hakux_uri_grant primary ROMs/$folder && \\
        extract_archive /system/etc/$PACK && own_app_data $PKG && \\
        restorecon -RD /$app/shared_prefs
}
EOF
else
  setup_lines="$work/setup-steps.sh"
  { driver_lines echo "chown -R \$u:\$g /$app/files"; printf 'hakux_gpu_driver\n\n'; } >"$setup_lines"
fi
if setup_has "$SYSTEM" "$setup_lines"; then
  rm -rf "$work"
  echo "hakuX already gets its folder and driver; left as it is"
  exit 0
fi

if ((nano)); then
  mkdir -p "$work/tree/$app/shared_prefs"
  # As hakuX's own setup leaves them (AppPrefs), with the folders Nano manages in thimsy_folders.
  cat >"$work/tree/$app/shared_prefs/x1box_prefs.xml" <<EOF
<?xml version='1.0' encoding='utf-8' standalone='yes' ?>
<map>
    <string name="gamesFolders">$uri</string>
    <string name="gamesFolderUri">$uri</string>
    <boolean name="setup_complete" value="true" />
    <string name="thimsy_folders">$uri</string>
</map>
EOF
  chmod 771 "$work/tree/$app/shared_prefs"
  chmod 660 "$work/tree/$app/shared_prefs/x1box_prefs.xml"
  # Only the app's own folder: entries for data/ or data/data/ would reset
  # those directories' owner and mode when extracted.
  (cd "$work/tree" && tar -cf "$work/pack.tar" --owner=0 --group=0 "$app/shared_prefs")
  tar_to_payload "$work/pack.tar" "$work/$PACK"
  install_system_file "$work/$PACK" "$ETC/$PACK"
fi
if ((panvk)); then
  # As GpuDriverHelper.useDriver leaves it: every entry of the zip, and the
  # zip's file name (no newline) in .hakux_package. Setup's mark is not in
  # it: setup writes that once every other step is done.
  drv="$work/driver/$app/files/gpu_driver"
  mkdir -p "$drv"
  unzip -q "$ETC/$PANVK_ZIP" -d "$drv"
  printf '%s' "$PANVK_ZIP" >"$drv/.hakux_package"
  find "$work/driver/$app/files" -type d -exec chmod 771 {} +
  find "$work/driver/$app/files" -type f -exec chmod 660 {} +
  (cd "$work/driver" && tar -czf "$work/$DRIVER_PACK" --owner=0 --group=0 "$app/files")
  install_system_file "$work/$DRIVER_PACK" "$ETC/$DRIVER_PACK"
fi
if ((nano)); then
  apps_list "$SYSTEM" hook "$PKG" post_hakux
  add_setup_functions "$SYSTEM" "$setup_lines"
else
  sudo awk -v steps="$setup_lines" -v marker="$(setup_marker "$setup_lines")" '
    { print }
    /^pm install \/system\/etc\/hakuX-.*\.apk$/ { print ""; print marker; while ((getline line < steps) > 0) print line }
  ' "$SETUP" >"$work/setup.sh"
  write_through "$work/setup.sh" "$SETUP"
fi
rm -rf "$work"
if ((nano)); then
  echo "hakuX will start with ROMs/$folder as its games folder"
fi
if ((panvk)); then
  echo "hakuX will start with PanVK ($PANVK_ZIP) on a Mali GPU"
fi
