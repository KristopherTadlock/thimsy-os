/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Who runs as whom (owner decision of 2026-12-22, docs/linux/DECISIONS.md ROOT-ORDERS-1; it replaces
 * OA-28). The ids are users.table's (linux/board/common/users.table); linux/tests/test_users_table.py
 * holds the two and S00base's NANO_ID to each other.
 *
 *   nano  1000  Nano, its overlay, thimsy-stage, the scraper and the helpers. Group nano may write
 *               the config store, which is where the orders to root travel.
 *   game  1001  RetroArch, the standalone emulators and the ports. Never in group nano.
 *   app   1002  Nano's Apps (the browser, PortMaster's own screen, Joey64's app). Never in group nano.
 *   library     gid 1003, a group without members of its own: nano, game and app all have it, for
 *               what they share and no mount can map (network shares, a card put in during a game,
 *               the keyboard bridge).
 *   syncthing 1004  the Syncthing daemon, whose page answers every program on the device. Never in
 *               group nano, and not one of the launched users either.
 *
 * C as well as C++, macros and one inline function only.
 */
#ifndef THIMSY_USERS_H
#define THIMSY_USERS_H

#include <sys/types.h>

#define THIMSY_UID_NANO 1000
#define THIMSY_GID_NANO 1000
#define THIMSY_UID_GAME 1001
#define THIMSY_GID_GAME 1001
#define THIMSY_UID_APP 1002
#define THIMSY_GID_APP 1002
#define THIMSY_GID_LIBRARY 1003
#define THIMSY_UID_SYNCTHING 1004
#define THIMSY_GID_SYNCTHING 1004

/* A user that launched programs run as: a game or an app, never Nano or root. */
static inline int thimsy_is_launch_uid(uid_t uid) { return uid == THIMSY_UID_GAME || uid == THIMSY_UID_APP; }

/* Who a server run by `self` lets on the sockets a game's plane hook uses (overlay.sock, rescue.sock):
 * itself, root and launched programs. */
static inline int thimsy_is_hook_peer(uid_t uid, uid_t self) {
    return uid == self || uid == 0 || thimsy_is_launch_uid(uid);
}

#endif /* THIMSY_USERS_H */
