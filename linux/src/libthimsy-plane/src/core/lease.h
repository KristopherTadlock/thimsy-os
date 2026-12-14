/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The game's display lease (DUAL-1; docs/linux/DECISIONS.md CU-DUAL): while the screens are arranged
 * as Dual Screen, thimsy-session leases the game's output and gives the game that lease as an
 * inherited descriptor, naming it in THIMSY_DRM_LEASE_FD. The game's own KMS code opens the card by
 * its path, so the hook's open() (shell/lease.c) hands it a copy of the lease instead, and the game
 * draws on its own screen, as DRM master of the leased objects, unchanged. The decisions here are
 * pure; shell/lease.c is the interposers.
 *
 * Both names repeat libthimsy's (thimsy/kms.h: kLeaseFdNumber's variable kLeaseFdEnv, and
 * kLeaseCardPath), which the session and thimsy-stage use; the hook is C and links no libthimsy.
 */
#ifndef THIMSY_PLANE_CORE_LEASE_H
#define THIMSY_PLANE_CORE_LEASE_H

#define TP_LEASE_ENV "THIMSY_DRM_LEASE_FD"
#define TP_LEASE_CARD "/dev/dri/card0"

/* The descriptor THIMSY_DRM_LEASE_FD names: a decimal number from 0 up, with nothing else; -1 for
 * NULL, empty or anything else. */
int tp_lease_parse_fd(const char* value);

/* 1 when an open of path with flags is the card the lease was made on, and so gets the lease: the
 * card's own absolute path, opened for anything but O_PATH. 0 for every other path (render nodes,
 * other cards, relative paths, NULL). */
int tp_lease_wants(const char* path, int flags);

#endif /* THIMSY_PLANE_CORE_LEASE_H */
