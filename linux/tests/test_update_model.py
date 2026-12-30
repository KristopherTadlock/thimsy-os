#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""Every state an update can leave the card in, one power cut behind the other without end
(linux/docs/update.md, "Why a power cut cannot spoil it"; DECISIONS.md CU-ONE-COPY).

A small model of the card: the record's two copies, the partition table's two, the two boot halves, the
one system and the two files on the games drive. A write is one step; the power can go before it, in the
middle (what was written is then neither old nor new) and after it. From each state the loader's rule
(board/rk3566/uboot/boot.cmd) says what starts, and what starts may write what thimsy-update and
thimsy-start write, in their order. Every state that can be reached is looked at: none may start a system
that is not whole, or one with the kernel of another version.

The model has to notice what would go wrong: with the two copies of the record and of the table written
in a fixed order, instead of first the one that is not in use, it finds the faults. The programs
themselves are cut short in rust/crates/thimsy-update/src/tests/power_cuts.rs, the script in
test_update_trial.py; this one is about their order, over three updates and any number of cuts."""

from __future__ import annotations

import unittest
from collections import deque
from typing import Any, Dict, List, NamedTuple, Optional, Tuple

TORN = "torn"       # a sector that is neither what was there nor what was written
PARTLY = -1         # a boot half or a system of which only a part is written


class Record(NamedTuple):
    go: int
    tries: int
    otherwise: int
    step: str
    old: int
    new: int
    old_half: int


class Table(NamedTuple):
    boot: int                    # the half the boot entry names
    boot_next: Optional[int]


class Card(NamedTuple):
    record_a: Any
    record_b: Any
    table_main: Any
    table_backup: Any
    half0: int                   # the version of the kernel in it
    half1: int
    system: int
    files: Optional[Tuple[int, int]]      # system.bak and system.new: the versions they hold


IDLE = Record(0, 0, 0, "idle", 0, 0, 0)
Script = List[Tuple[str, Any]]


class Model:
    def __init__(self, updates: int, safe_order: bool) -> None:
        self.updates = updates
        self.safe_order = safe_order
        self.seen: Dict[Card, Optional[Tuple[Card, str]]] = {}
        self.faults: Dict[str, Card] = {}

    @staticmethod
    def table(c: Card) -> Any:
        return c.table_main if c.table_main != TORN else c.table_backup

    @staticmethod
    def record(c: Card) -> Record:
        return next((r for r in (c.record_a, c.record_b) if r != TORN), IDLE)

    @staticmethod
    def half(c: Card, n: int) -> int:
        return c.half1 if n else c.half0

    def writes(self, c: Card, what: str, value: Any) -> Script:
        """The two writes of something that is there twice."""
        a, b = ("record_a", "record_b") if what == "record" else ("table_main", "table_backup")
        if self.safe_order and getattr(c, a) != TORN:
            a, b = b, a
        return [(a, value), (b, value)]

    def loader(self, c: Card) -> List[Tuple[Card, str]]:
        """The states the loader may leave, each with what it then starts ("" for a cut)."""
        read = "record_a" if c.record_a != TORN else "record_b" if c.record_b != TORN else ""
        t = self.table(c)
        if t == TORN:
            return [(c, "nothing")]
        if not read:
            return [(c, "normal")]
        r = getattr(c, read)
        go = r.go
        if go == 1 and t.boot_next is None:
            go = 0
        if go == 0 or r.tries == 0:
            return [(c, ("normal", "trial", "start")[r.otherwise if go else 0])]
        taken = r._replace(tries=r.tries - 1)
        out = []
        for field, value in self.writes(c, "record", taken):
            out.append((c._replace(**{field: TORN}), ""))
            c = c._replace(**{field: value})
            out.append((c, ""))
        out[-1] = (c, ("normal", "trial", "start")[go])
        return out

    def scripts(self, c: Card, what: str) -> List[Optional[Script]]:
        """What the started system may write before it is switched off; None: it has no way on."""
        t, r = self.table(c), self.record(c)
        clear: Script = [("record", IDLE), ("files", None)]
        if what == "trial":
            return [[], [("table", Table(t.boot_next, None))] + clear]
        if what == "start":
            if r.step == "idle":
                return [[("record", r)]]
            if t.boot != r.old_half:
                return [[("record", IDLE)] if c.system == r.new else None]
            if c.files != (r.old, r.new):
                return [None]
            if r.step in ("ready", "writing"):
                return [[("record", r._replace(go=2, tries=0, otherwise=2, step="writing")), ("system", PARTLY),
                         ("system", r.new), ("record", r._replace(go=1, tries=3, otherwise=2, step="trial"))]]
            return [[("record", r._replace(go=2, tries=0, otherwise=2, step="restoring")), ("system", PARTLY),
                     ("system", r.old), ("record", IDLE)]]
        settle: Script = [("record", IDLE), ("table", Table(t.boot, None)), ("files", None)]
        out: List[Optional[Script]] = [[], settle]
        have = self.half(c, t.boot)
        if have != PARTLY and have < self.updates:
            spare = 1 - t.boot
            out.append(settle + [("files", (have, have + 1)), ("half%d" % spare, PARTLY), ("half%d" % spare, have + 1),
                                 ("table", Table(t.boot, spare)),
                                 ("record", Record(2, 3, 0, "ready", have, have + 1, t.boot))])
        return out

    def fault(self, c: Card, what: str) -> str:
        if what in ("", "nothing"):
            return "both partition tables are gone" if what else ""
        t = self.table(c)
        kernel = self.half(c, t.boot_next if what == "trial" else t.boot)
        if kernel == PARTLY:
            return "a boot half that is not whole is started"
        if what == "start":
            return ""
        if c.system == PARTLY:
            return "a system that is not whole is started"
        return "" if c.system == kernel else "a system is started with another version's kernel"

    def reach(self, c: Card, before: Card, how: str) -> None:
        if c not in self.seen:
            self.seen[c] = (before, how)
            self.queue.append(c)

    def run(self) -> "Model":
        first = Card(IDLE, IDLE, Table(0, None), Table(0, None), 0, PARTLY, 0, None)
        self.seen[first] = None
        self.queue = deque([first])
        while self.queue:
            before = self.queue.popleft()
            for c, what in self.loader(before):
                bad = self.fault(c, what)
                if bad:
                    self.faults.setdefault(bad, before)
                    continue
                self.reach(c, before, "off after " + (what or "the loader's write"))
                for script in self.scripts(c, what) if what else []:
                    if script is None:
                        self.faults.setdefault("the start system has no way on", before)
                        continue
                    self.play(c, what, script, before)
        return self

    def play(self, c: Card, what: str, script: Script, before: Card) -> None:
        todo = list(script)
        while todo:
            field, value = todo.pop(0)
            if field in ("record", "table"):
                todo = self.writes(c, field, value) + todo
                continue
            if field.startswith(("record", "table")):
                self.reach(c._replace(**{field: TORN}), before, "%s, %s torn" % (what, field))
            c = c._replace(**{field: value})
            self.reach(c, before, "%s, %s written" % (what, field))

    def story(self, c: Card) -> str:
        out = []
        at: Optional[Card] = c
        while at is not None and self.seen[at] is not None:
            at, how = self.seen[at]     # type: ignore[misc]
            out.append(how)
        return " | ".join(reversed(out))


class UpdateModel(unittest.TestCase):
    def test_no_power_cut_ends_in_a_system_that_does_not_start(self) -> None:
        m = Model(updates=3, safe_order=True).run()
        self.assertEqual([(bad, m.story(c)) for bad, c in m.faults.items()], [])
        self.assertGreater(len(m.seen), 400)
        for n in range(4):      # every version was reached and settled
            self.assertTrue(any(c.system == n and c.record_a == c.record_b == IDLE and c.files is None for c in m.seen), n)

    def test_the_model_notices_a_fixed_order(self) -> None:
        m = Model(updates=2, safe_order=False).run()
        self.assertIn("both partition tables are gone", m.faults)
        self.assertIn("a system that is not whole is started", m.faults)
        self.assertIn("a system is started with another version's kernel", m.faults)


if __name__ == "__main__":
    unittest.main()
