# controlkeys.d: the Linux control keys' fragments

Rows of `../ControlKeys.cpp`'s control-key table (CU-REG-NANO; `docs/linux/IMPLEMENTATION.md`,
"Catch-up registries"). Each work package keeps its rows in a file of its own, `<package>.inc`,
one row per line in `kControlRows`' form:

    {"sys.gammaos.nano.qs_summon", "1", Action::Session, "summon", ""},

A fragment row replaces every row of `kControlRows` with the same key and value (a wildcard `""`
or `"*"` replaces a wildcard), so a package can route a key the base table refuses without editing
it. The rows in force are made once, at first use.

Every row is also a row of `tools/nano-tree/control-keys.d/<package>.json` (the same rule there: a
fragment row replaces the base row with the same `match`); `test_control_keys.py` checks that the
two agree. A new fragment file is also named in `ControlKeys.cpp`'s `__has_include` list (the
catch-up plan's names are there already); `test_registries.py` fails on a file the list does not
name.
