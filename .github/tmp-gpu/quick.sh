#!/bin/bash
# In a debian:trixie container: Mesa 26.3.3 with the recipe's drivers plus lavapipe, and both patched SDLs.
set -euxo pipefail
export DEBIAN_FRONTEND=noninteractive
apt-get -qq update
V=$(apt-cache show llvm-dev | sed -n 's/^Version: 1:\([0-9]*\).*/\1/p' | sort -n | tail -1); CLC=$(apt-cache search --names-only "^libclc-$V(-dev)?\$" | cut -d' ' -f1 | tr '\n' ' ')
echo "LLVM $V, $CLC"
apt-get -qq install -y --no-install-recommends build-essential cmake ninja-build meson pkg-config git curl xz-utils ca-certificates \
  python3 python3-mako python3-yaml python3-packaging bison flex zlib1g-dev libexpat1-dev libdrm-dev libelf-dev libzstd-dev \
  llvm-dev libclang-dev libclang-cpp-dev clang $CLC libllvmspirvlib-$V-dev spirv-tools glslang-tools libudev-dev libvulkan-dev vulkan-tools gdb valgrind \
  >/dev/null || { apt-cache search libclc; apt-cache search LLVMSPIRV; apt-cache policy llvm-dev; exit 1; }
gcc --version | head -1; pkg-config --modversion libdrm; meson --version
R=/src; mkdir -p /w /opt/t; cd /w
curl -fsSLO https://archive.mesa3d.org/mesa-26.3.3.tar.xz
grep -E '^sha(256|512) .*mesa-26' $R/linux/package/mesa3d/26.3.3/mesa3d.hash | while read -r a h f; do echo "$h  $f" | ${a}sum -c -; done
tar xf mesa-26.3.3.tar.xz; cd mesa-26.3.3
grep -E '^sha256 .*(license|licenses)' $R/linux/package/mesa3d/26.3.3/mesa3d.hash | while read -r a h f; do echo "$h  $f" | sha256sum -c -; done
for p in $R/linux/package/mesa3d/26.3.3/*.patch; do patch -p1 -F0 < "$p"; done
# Test only: lavapipe says it can present on any card when asked, to run SDL's path on vkms.
python3 - <<'PY'
p='src/gallium/frontends/lavapipe/lvp_wsi.c'; t=open(p).read()
t=t.replace('VkResult\nlvp_init_wsi(','static bool lvp_any(VkPhysicalDevice p, int fd) { return true; }\n\nVkResult\nlvp_init_wsi(',1)
t=t.replace('   physical_device->wsi_device.wants_linear = true;\n','   physical_device->wsi_device.wants_linear = true;\n   if (getenv("LVP_TEST_ANY_CARD")) physical_device->wsi_device.can_present_on_device = lvp_any;\n',1)
assert 'lvp_any;' in t; open(p,'w').write(t)
# Lavapipe leaves the display platform out; PanVK has it (panvk_instance.h).
p='src/gallium/frontends/lavapipe/lvp_device.c'; t=open(p).read()
x='#if defined(VK_USE_PLATFORM_WAYLAND_KHR) || \\\n    defined(VK_USE_PLATFORM_WIN32_KHR)'
assert t.count(x)==1; t=t.replace(x,x.replace('(VK_USE_PLATFORM_WAYLAND_KHR)','(VK_USE_PLATFORM_DISPLAY_KHR) || defined(VK_USE_PLATFORM_WAYLAND_KHR)'))
x='   .EXT_debug_utils                          = true,\n#ifdef LVP_USE_WSI_PLATFORM\n'
assert t.count(x)==1; t=t.replace(x,x+'   .KHR_get_display_properties2 = true, .KHR_display = true, .EXT_acquire_drm_display = true, .EXT_direct_mode_display = true,\n')
open(p,'w').write(t)
# Mesa leaves this pointer unset for software drivers, which PanVK is not.
p='src/vulkan/wsi/wsi_common.c'; t=open(p).read()
x='   if (!wsi->sw)\n      WSI_GET_CB(GetMemoryFdKHR);'
assert t.count(x)==1; open(p,'w').write(t.replace(x,'   WSI_GET_CB(GetMemoryFdKHR);'))
PY
meson setup b --prefix=/opt/t --libdir=lib -Dbuildtype=debugoptimized -Dplatforms= -Dglx=disabled -Degl=enabled -Dgbm=enabled \
  -Dgles1=enabled -Dgles2=enabled -Dopengl=true -Dgallium-drivers=panfrost,llvmpipe,softpipe -Dvulkan-drivers=panfrost,swrast \
  -Dvulkan-manifest-per-architecture=true -Dgallium-vc4-neon=disabled -Dmicrosoft-clc=disabled -Dllvm=enabled -Dshared-llvm=enabled -Dvideo-codecs= -Dlibunwind=disabled -Dvalgrind=disabled
ninja -C b install >/tmp/mesa.log 2>&1 || { tail -60 /tmp/mesa.log; exit 1; }
cd /w; find /opt/t -name '*panfrost*' -o -name '*_icd*' -o -name '*gbm*.so' -o -name 'libgallium*'
cat /opt/t/share/vulkan/icd.d/panfrost_icd*.json
grep -c PAN_MESA_DEBUG /opt/t/lib/libgallium-26.3.3.so
for v in 2 3; do
  if [ $v = 2 ]; then V=2.32.10; T=SDL2-$V; P=sdl2; else V=3.4.22; T=SDL3-$V; P=sdl3; fi
  curl -fsSLO https://github.com/libsdl-org/SDL/releases/download/release-$V/$T.tar.gz
  h=$(cat $R/linux/package/thimsy-sdl2/2.32.10/thimsy-sdl2.hash $R/linux/package/thimsy-sdl3/thimsy-sdl3.hash | awk -v f=$T.tar.gz '$1=="sha256" && $3==f {print $2}'); echo "$h  $T.tar.gz" | sha256sum -c -
  tar xf $T.tar.gz
  for p in $R/linux/gpl/patches/$P/$V/*.patch; do patch -d $T -p1 -F0 < "$p"; done
  # The recipe's options (thimsy-sdl2.mk, thimsy-sdl3.mk).
  opts=$(sed -n "/^THIMSY_SDL${v}_SDL_OPTS = /,/[^\\\\]\$/p" $R/linux/package/thimsy-sdl$v/thimsy-sdl$v.mk | grep -o -- '-DSDL_[A-Z0-9_]*=[A-Z]*' | grep -v 'ALSA\|LIBUDEV' | tr '\n' ' ')
  echo "options: $opts"; [[ $opts == *-DSDL_VULKAN=ON* ]]
  for vk in ON OFF; do
    PKG_CONFIG_PATH=/opt/t/lib/pkgconfig cmake -S $T -B b$v$vk -GNinja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/opt/t $opts -DSDL_VULKAN=$vk -DSDL_LIBUDEV=ON \
      -DCMAKE_C_FLAGS="-DSDL_THIMSY=1 -Wall -Wextra -Wno-unused-parameter" >/tmp/cm.log || { tail -40 /tmp/cm.log; exit 1; }
    grep -i "kmsdrm\|vulkan" /tmp/cm.log || true
    ninja -C b$v$vk 2>&1 | tee /tmp/sdl$v$vk.log | tail -3
    echo "== warnings in Thimsy's Vulkan file (SDL$v, Vulkan $vk)"; grep -n "thimsy_vulkan.*warning" /tmp/sdl$v$vk.log || echo none
  done
  ninja -C b${v}ON install >/dev/null
  nm -C b${v}ON/libSDL$v*.so | grep -c KMSDRM_Thimsy_Vulkan
done
# The series as it was before this change, to see the same cases fail.
for v in 2 3; do
  if [ $v = 2 ]; then V=2.32.10; T=SDL2-$V; P=sdl2; else V=3.4.22; T=SDL3-$V; P=sdl3; fi
  rm -rf $T; tar xf $T.tar.gz; for p in $R/old/linux/gpl/patches/$P/$V/*.patch; do patch -d $T -p1 -F0 < "$p" >/dev/null; done
  PKG_CONFIG_PATH=/opt/t/lib/pkgconfig cmake -S $T -B o$v -GNinja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/opt/old -DCMAKE_INSTALL_LIBDIR=lib \
    $(sed -n "/^THIMSY_SDL${v}_SDL_OPTS = /,/[^\\\\]\$/p" $R/linux/package/thimsy-sdl$v/thimsy-sdl$v.mk | grep -o -- '-DSDL_[A-Z0-9_]*=[A-Z]*' | grep -v 'ALSA\|LIBUDEV' | tr '\n' ' ') -DSDL_LIBUDEV=ON -DCMAKE_C_FLAGS=-DSDL_THIMSY=1 >/tmp/cm.log
  ninja -C o$v install >/tmp/old$v.log
done
D="$(pkg-config --cflags libdrm)"
gcc -g -Wall -o /opt/t/probe2 $R/.github/tmp-gpu/probe.c $D -I/opt/t/include -L/opt/t/lib -lSDL2 -ldrm -ldl
gcc -g -Wall -DUSE_SDL3 -o /opt/t/probe3 $R/.github/tmp-gpu/probe.c $D -I/opt/t/include -L/opt/t/lib -lSDL3 -ldrm -ldl
