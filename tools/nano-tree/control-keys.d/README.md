# control-keys.d: the control-key table's fragments

Rows of `../control-keys.json` (CU-REG-NANO; `docs/linux/IMPLEMENTATION.md`, "Catch-up
registries"). Each work package keeps its rows in a file of its own, `<package>.json`:

    {"comment": ["..."], "rows": [ {"match": "...", "disposition": "...", "route": "...", "note": "..."} ]}

`nanotree/controlkeys.py`'s `load_table` reads them after `control-keys.json`, in name order. A
fragment row replaces the base row with the same `match`, else it is added. The C++ rows of a
fragment are `nano/platform/linux/controlkeys.d/<package>.inc`; `test_control_keys.py` checks that
the two agree.
