# ARMSX2 feature request (draft — post only on the owner's go-ahead)

Design: `player_slots_plan.md` §15.5, owner decision Q11, phase 11.
Status: drafted, **not posted**. Thimsy accepts the current behaviour in
the meantime; this asks upstream for the missing option.

---

**Title:** Option to ignore controllers beyond the armed ports instead of
folding them into player 1

**Body:**

ARMSX2's pad router pins controllers to unified slots
(`pad_router_pinned`, `PadRouter.kt`). With Multitap off, two ports are
armed; a pinned controller above port 2, or any extra controller with no
free port, currently plays as player 1 (`PadRouter.kt:423` in 2.9.2).

That is a problem for a system where controllers have fixed player
numbers. Thimsy OS gives every connected controller a stable player slot
("Thimsy Player 1..8", pinned to ARMSX2's unified slots 0..7) so that
player N is the same person in every emulator. In a 2-player game with
Multitap off, a third person's controller then also drives player 1,
which nobody expects: player 3's pad should do nothing until Multitap is
turned on for a 3+ player game.

Could ARMSX2 add an "ignore extra controllers" option (for example
`pad_router_ignore_extra`, default off so current behaviour is
unchanged)? When on, a controller whose pinned slot is not armed — or an
unpinned controller with no free armed port — would send no input
instead of joining player 1. `pad_router_all_p1` already covers the
opposite choice explicitly, so ignoring extras would complete the set:
all-to-P1, fold-to-P1 (today), or ignore.

Happy to test a build: 3 controllers pinned to slots 0, 1, 2, Multitap
off — the third should be inert; Multitap on, it should play as 1B.
