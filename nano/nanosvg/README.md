# nanosvg (vendored)

Header-only SVG parser (`nanosvg.h`) + rasterizer (`nanosvgrast.h`) from
github.com/memononen/nanosvg, zlib license. The ES-DE theme engine
(`../NanoThemeEngine.cpp`) uses it to rasterize theme logo/console SVGs to RGBA and
upload them as GL textures (cached). `nanosvg_impl.c` is the single translation unit
that instantiates the implementation; it is built as the static lib `libnanosvg_nano`
with warnings relaxed (the upstream source is not `-Werror` clean), mirroring the
`liba52_nano` / `librcheevos_nano` vendoring pattern.

## Base and changes

The base is upstream's commit `239e102ec2c6` (2026-07-09), as PR 160's review found by comparing the
files on 2026-12-22. Take a newer upstream as a three-way merge against it, or these changes are lost:

- `<clipPath>` and `<mask>` subtrees are not drawn (`nonRenderDepth`).
- Limits on the file, numbers, shapes, points, gradients, stops, class styles and the steps spent on
  them (`NSVG_MAX_*`), and on a picture's edges, dashes and drawing steps (`NSVG__MAX*`). A theme's SVG
  files are anybody's: a few hundred bytes could take all memory or never finish.
- `class` and `style` inside a style declaration are ignored (a class naming itself never ended).
- `transform`: a function without its arguments is ignored instead of using unset values, and a broken
  list is passed over once.
- A failed `realloc` keeps the old block; a shape that can't be added takes its paths with it.
- Numbers that are infinite or no number are replaced as they are read (told by their bits where it
  matters, since Nano is built with `-ffast-math`). A shape that still ends out
  of range has its `NSVG_FLAGS_VISIBLE` cleared, and an image size out of range is 0.
- The casts of CVE-2026-88366, CVE-2026-88367 and CVE-2026-88368 are bounded.
- `nsvg__xformInverse` writes the identity to its result for a matrix without an inverse; a gradient
  of no length is its last colour.
- A comment ends at `-->`; a style text ending in spaces is not read past its end; a `viewBox` may
  start with a space; a gradient's plain `href` works like `xlink:href`.
- The rasterizer passes over the rows a shape does not reach, and resets only the memory pages the last
  shape used. The pixels are the same.

The cases are in `../test/unit/NanoSvg_test.cpp`.
