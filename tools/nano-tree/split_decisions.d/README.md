# split_decisions.d: the include census's hand decisions, by package

Fragments of `../include_census.py`'s `SPLIT_DECISIONS` (CU-REG-NANO; `docs/linux/IMPLEMENTATION.md`,
"Catch-up registries"). Each work package keeps its decisions in a file of its own,
`<package>.json`:

    {"comment": ["..."],
     "decisions": {"LibretroRunner.cpp": {"section": "core", "reason": "..."}}}

`section` is `core`, `drm`, `firmware` or `census` (drop the hand decision and let the census place
the file). A fragment's decision replaces `SPLIT_DECISIONS`' for the same file; two fragments
deciding one file is an error. After a change, run `py -3.12 -B tools/nano-tree/include_census.py
write` and commit `nano/build/sources.txt`, `unit-closure.txt` and `include-census.json` with it.
