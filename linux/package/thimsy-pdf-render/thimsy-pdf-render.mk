################################################################################
#
# thimsy-pdf-render
#
################################################################################

# thimsy-pdf-render (linux/docs/manuals.md; DECISIONS.md CU-PDF): draws PDF
# game manuals for Nano, which starts /usr/libexec/thimsy/thimsy-pdf-render per
# open manual. Selected by configs/fragments/features/pdf.fragment, which also
# selects libarchive; package/thimsy-nano/deps.d/pdf.mk then builds Nano with
# NANO_WITH_PDF=ON.
#
# Its source is in this external tree (linux/src/thimsy-pdf-render/, MIT),
# which a public release publishes with the rest of linux/ at the tag, so a
# local site is enough here (IMPLEMENTATION.md E.3): legal-info saves no source
# for it, and saves Poppler's, a Buildroot package. The binary links Poppler,
# so it is a GPL combined work (OA-43): both licences are named here, and
# NOTICE says so beside LICENSE. Poppler's xpdf code is GPL version 2 or 3
# only (Buildroot's poppler.mk records GPL-2.0+ for the library as a whole),
# so the combined work is "GPL-2.0 or GPL-3.0", as NOTICE says. The version is the commit (build.sh passes
# THIMSY_GIT_SHA), so every commit gets its own build directory
# (build-integration-3).
THIMSY_PDF_RENDER_VERSION = $(or $(THIMSY_GIT_SHA),dev)
THIMSY_PDF_RENDER_SITE = $(BR2_EXTERNAL_THIMSY_PATH)/src/thimsy-pdf-render
THIMSY_PDF_RENDER_SITE_METHOD = local
THIMSY_PDF_RENDER_LICENSE = MIT (source), GPL-2.0 or GPL-3.0 (binary, links poppler)
THIMSY_PDF_RENDER_LICENSE_FILES = LICENSE NOTICE
# poppler-data is read at run time only (CU-IMAGE-APPS-5).
THIMSY_PDF_RENDER_DEPENDENCIES = poppler poppler-data host-pkgconf
THIMSY_PDF_RENDER_CONF_OPTS = -DTHIMSY_BUILD_TESTS=OFF

$(eval $(cmake-package))
