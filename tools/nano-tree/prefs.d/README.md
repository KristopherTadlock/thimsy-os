# prefs.d: the settings inventory's fragments

Rows of `../prefs.json` (CU-REG-NANO; `docs/linux/IMPLEMENTATION.md`, "Catch-up registries"). Each
work package keeps its rows in a file of its own, `<package>.json`:

    {"comment": ["..."], "rows": [ {"match": "...", "class": "...", "note": "..."} ]}

`nanotree/prefs.py`'s `load_table` reads them after `prefs.json`, in name order. A fragment row
replaces the `prefs.json` row with the same `match`, else it is added; two fragments with a row for
one `match` are reported by `test_prefs.py` ("two rows for ..."). The rows follow `prefs.json`'s
rules (its "comment"). The "unclassified" list stays in `prefs.json`.
