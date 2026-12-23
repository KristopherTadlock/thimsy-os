# settings.d: the Linux settings fragments

Rows of `../Settings.cpp`'s fragment table (CU-REG-NANO; `docs/linux/IMPLEMENTATION.md`,
"Catch-up registries"). Each work package keeps its settings in a file of its own,
`<package>.inc`, so packages that run side by side never edit the same file.

A row is one X-macro call:

    THIMSY_SETTING(kind, key, linuxKey, encoding)
    THIMSY_SETTING_IF(cap, kind, key, linuxKey, encoding)

- `kind`: `Prop` (a property, read and written), `PropReadOnly` (read; a write is refused),
  `PropPrefix` (every property under the prefix `key`, which ends in `.`, kept as it is),
  `Global`, `Secure` or `System` (a row of Android's settings tables).
- `key`: the key Nano's row names.
- `linuxKey`: the property Linux keeps it in. `""` keeps a property under its own name. A
  `Global`, `Secure` or `System` row must name one.
- `encoding`: `AsIs`; `Clock12` (Android's `time_12_24` over Nano's `clock12`); `BuildNumber`
  (the image's version and commit, read-only). A new encoding is added in `Settings.cpp`.
- `cap`: with `THIMSY_SETTING_IF`, the row is supported only while `Platform::has(Cap::<cap>)` is
  true (`nanoplat::Cap`'s name, such as `Leds`). Use it for every setting whose effect needs a
  feature some images or devices lack: a row is never shown when nothing acts on it (OA-4 R3/R4).

Rules, checked by `Settings.cpp` (a broken row is left out and logged; `fragmentProblems()` lists
it, and `settings_reg_nano_test` fails on any):

- one row per setting across `Settings.cpp`'s own tables and every fragment;
- the order of rows and files does not matter: the rows are sorted once, at first use.

Each row also keeps its value in a property of its own, `persist.*` unless it is read-only
(`tools/nano-tree/tests/test_registries.py` checks it): two rows in one property would move together.

A new fragment file is also named in `Settings.cpp`'s `__has_include` list (the catch-up plan's
names are there already); `tools/nano-tree/tests/test_registries.py` fails on a file the list
does not name. Its tests go in `../tests/settings_<package>_test.cpp`, registered by
`../tests/mk.d/<package>.mk`.
