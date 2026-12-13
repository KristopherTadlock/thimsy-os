/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The one spelling of the hook's export attribute. Internal.
 */
#ifndef THIMSY_PLANE_EXPORT_H
#define THIMSY_PLANE_EXPORT_H

/* The library is built with -fvisibility=hidden: only the interposers, dlsym and the thimsy_plane_*
 * API (thimsy/plane.h) carry this. */
#define TP_EXPORT __attribute__((visibility("default")))

#endif /* THIMSY_PLANE_EXPORT_H */
