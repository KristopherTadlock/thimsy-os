# sources.d: sources.txt's fragments

Paths added to `../sources.txt`'s hand sections (`[linux]`, `[host]`, `[scrape]`, `[test-unit]`,
`[android]`, `[android-drop]`),
one file per work package, `<package>.txt`, in `sources.txt`'s format (CU-REG-NANO;
`docs/linux/IMPLEMENTATION.md`, "Catch-up registries"):

    # what these files are
    [linux]
    platform/linux/NewSeam.cpp
    [host]
    platform/host/NewSeam.cpp

`nano/cmake/sources.cmake`, `nano/test/host/Makefile`'s awk and `tools/nano-tree/nanotree/sources.py`
read them after `sources.txt`, in name order. A fragment never adds to a generated section
(`[core]`, `[drm]`, `[firmware]`, `[dropped-linux]`: the include census's; a file's place there is
changed with a `tools/nano-tree/split_decisions.d` fragment), and no path is listed twice in one
section. A `[test-unit]` entry still needs its line in `nano/Android.bp`'s
`gammaos_nano_unit_tests`. Run `py -3.12 -B tools/nano-tree/include_census.py write` afterwards.
