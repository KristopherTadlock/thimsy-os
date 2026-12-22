################################################################################
#
# libretro-melondsds
#
################################################################################

# The melondsds core (IMPLEMENTATION.md E.3), built by package/libretro/libretro.mk.
# On Panfrost it renders in software
# (its GL renderer asks for desktop GL; plan 6.2). Not in the Android build
# (DS is a standalone app there), so its commit is chosen for Linux alone.

# Pinned to the commit of an upstream release tag, v1.4.0 (2026-09-27, the
# newest release when it was pinned), outside decision I10 (CU-PARITY03-4):
# Android does not build this core, so mods/retroarch-cores.src.lock has no
# line for it (scripts/core_sources.py's LINUX_PINNED). tools/lint_packages.py
# wants a full 40-digit commit here; --sync-cores leaves it alone.
LIBRETRO_MELONDSDS_VERSION = f394adbacb5722ee97c1b37c8064da9a25818310
LIBRETRO_MELONDSDS_SITE = https://github.com/JesseTG/melonds-ds.git
LIBRETRO_MELONDSDS_SITE_METHOD = git
LIBRETRO_MELONDSDS_GIT_SUBMODULES = YES
LIBRETRO_MELONDSDS_LICENSE = GPL-3.0
LIBRETRO_MELONDSDS_LICENSE_FILES = LICENSE
LIBRETRO_MELONDSDS_DEPENDENCIES = host-pkgconf libegl libgles zlib
LIBRETRO_MELONDSDS_SO = src/libretro/melondsds_libretro.so

# melonDS and the other sources its cmake/FetchDependencies.cmake (read at the
# pin, 2026-12-22) would clone with CMake's FetchContent while it configures,
# one of them from a branch that moves: each is a hashed download here, at the
# commit the pin's tag or branch named that day, unpacked where FetchContent
# keeps its clones, so CMake fetches nothing (FULLY_DISCONNECTED).
#   <folder>=<owner>/<repository>=<commit>
LIBRETRO_MELONDSDS_DEPS = \
	melonds=JesseTG/melonDS=16f127dbb587a73371827ce79689c5d237c4b59b \
	libretro-common=libretro/libretro-common=fa8a1b572a444fcb552007019f8caf68281108aa \
	embed-binaries=andoalon/embed-binaries=078b62beba97e8192c99bfb16d5e17220cfc7598 \
	glm=g-truc/glm=6f14f4792a0cde5d0cf2c910506724d61cb95834 \
	libslirp=JesseTG/libslirp-mirror=e61dbd459c8c06607b3a84694489427e8ec60f17 \
	pntr=robloach/pntr=a47fe167703b0ac3bfad00785b20b0dce6712509 \
	fmt=fmtlib/fmt=1be298e1bd68957e4cd352e1f676f00e07dcfb57 \
	yamc=yohhoy/yamc=4e015a7e8eb0d61c34e6928676c8c78881a72d73 \
	span-lite=martinmoene/span-lite=f63fe2974943b5f555b928b10d910e457fbb93d4 \
	date=HowardHinnant/date=179a6b921ccd6179b5b04dce812a89f71a51b4df \
	zlib=madler/zlib=da607da739fa6047df13e66a2af6b8bec7c2a498
# $(1): one of them; its folder, repository, commit, and archive.
LIBRETRO_MELONDSDS_DEP_NAME = $(word 1,$(subst =, ,$(1)))
LIBRETRO_MELONDSDS_DEP_REPO = $(word 2,$(subst =, ,$(1)))
LIBRETRO_MELONDSDS_DEP_COMMIT = $(word 3,$(subst =, ,$(1)))
LIBRETRO_MELONDSDS_DEP_ARCHIVE = $(call LIBRETRO_MELONDSDS_DEP_NAME,$(1))-$(call LIBRETRO_MELONDSDS_DEP_COMMIT,$(1)).tar.gz
LIBRETRO_MELONDSDS_EXTRA_DOWNLOADS = $(foreach d,$(LIBRETRO_MELONDSDS_DEPS),https://github.com/$(call LIBRETRO_MELONDSDS_DEP_REPO,$(d))/archive/$(call LIBRETRO_MELONDSDS_DEP_COMMIT,$(d))/$(call LIBRETRO_MELONDSDS_DEP_ARCHIVE,$(d)))

define LIBRETRO_MELONDSDS_EXTRACT_DEPS
	$(foreach d,$(LIBRETRO_MELONDSDS_DEPS),
		mkdir -p $(@D)/thimsy-deps/$(call LIBRETRO_MELONDSDS_DEP_NAME,$(d))-src
		$(call suitable-extractor,$(call LIBRETRO_MELONDSDS_DEP_ARCHIVE,$(d))) \
			$(LIBRETRO_MELONDSDS_DL_DIR)/$(call LIBRETRO_MELONDSDS_DEP_ARCHIVE,$(d)) | \
			$(TAR) --strip-components=1 -C $(@D)/thimsy-deps/$(call LIBRETRO_MELONDSDS_DEP_NAME,$(d))-src $(TAR_OPTIONS) -$(sep))
endef
LIBRETRO_MELONDSDS_POST_EXTRACT_HOOKS += LIBRETRO_MELONDSDS_EXTRACT_DEPS

# melonDS's teakra refuses a build in its source folder. BUILD_SHARED_LIBS off:
# Buildroot turns it on, and the core would then need libraries (fmt, date,
# GLM) that nothing installs.
LIBRETRO_MELONDSDS_SUPPORTS_IN_SOURCE_BUILD = NO
LIBRETRO_MELONDSDS_CONF_OPTS = \
	-DFETCHCONTENT_BASE_DIR=$(@D)/thimsy-deps \
	-DFETCHCONTENT_FULLY_DISCONNECTED=ON \
	-DBUILD_SHARED_LIBS=OFF \
	-DENABLE_OPENGL=OFF \
	-DENABLE_JIT=ON \
	-DBUILD_TESTING=OFF

$(eval $(libretro-cmake-core-package))
