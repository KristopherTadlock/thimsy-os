# ES-DE theme layering (variant / colorScheme / fontSize / aspectRatio / variables)

An ES-DE theme is not one flat document: a base layer is overlaid by the selected `variant`,
`colorScheme`, `fontSize` and `aspectRatio` blocks, plus `${variables}` that any layer can define and
later layers override. Getting this layering right is what lets ONE theme adapt to every
option/panel; getting the precedence wrong silently corrupts colours, sizes and which layout file
loads. nano implements it in `rust/crates/nano-core/src/esde_theme.rs`; this document records the model, which follows the ES-DE source (`es-core/src/ThemeData.cpp`).

## Selection (which block of each kind is active)

Resolved once at load (`Choice::new`), each against the theme's declared capabilities:

| kind | `Choice` member | selection rule (matches ThemeData) |
|------|-------------|-------------------------------------|
| variant | `variant` | the `ThemeVariant` setting if the theme declares it, else the first declared variant (the menu offers only `selectable` ones; a trigger may name any). A `<variant>` block applies if its (comma-list) `name` contains the selection **or `all`**. |
| colorScheme | `color_scheme` | the setting if declared, else the first. A block applies only on an exact `name` match - **no `all` wildcard** (ES-DE has none for colorScheme; `custom` is a real selectable scheme in some themes, so treating it as a wildcard would leak that block everywhere). |
| fontSize | `font_size` | the setting if declared, else `medium` if declared, else the first. Applies on a `name`-list match **or `all`**. |
| aspectRatio | `aspect_ratio` | the setting if declared, else `automatic`, which resolves to the declared ratio nearest the real screen aspect, **seeded from 16:9** (see IMAGE.md / the load code) so it falls back to 16:9 when nothing is closer. Applies on an exact `name`-list match. |
| language | `language` | the device's locale if declared, else the first declared one of the same language, else `en_US`. |

A block whose condition fails is not read at all.

## The parse order

`Loader::theme` is a port of ThemeData's order. There is one pass: a variable is resolved when it
is defined and a property when its view is read, with the variables as they are at that moment. For the
root file, and again for every included file, the order is

1. `<transitions>` (a profile name), `<variables>`
2. the selected `<colorScheme>`, `<fontSize>` and `<language>` blocks (variables and includes)
3. `<include>`s, each read whole in this same order
4. `<view>`s
5. the selected `<variant>` blocks: 1 to 4 again inside each, then its `<aspectRatio>` blocks
6. the selected `<aspectRatio>` blocks: `<variables>`, 2, 3 and 4 inside each

A later value replaces an earlier one, so views layer as **base < variant < aspectRatio**, whatever order
the blocks have in the file, and a variable redefined in an included file holds for the views read after
it. A view's elements are kept by type and name; `keep_one_primary` merges several primaries of one type in
that key order, as ES-DE's views do.

`${system.*}` stays raw in paths and variables (the renderer fills it in per system).
`${system.X.noCollections}` is `${system.X}`, and a property with `${system.X.autoCollections}` or
`${system.X.customCollections}` is left out: Nano's systems are never ES-DE collections.

## fontSize as a layer

`fontSize` is a real layer in ES-DE (`parseFontSizes` contributes variables + includes when the
selected size matches), not just a font scale. Themes use it to swap `${variables}` per size - e.g.
Canvas switches `scaledimagetype` (the gamelist media type) and metadata visibility between
`small/medium/large` and `x-large`, so choosing a font size can change **which boxart type and layout**
the gamelist shows. nano matches a `<fontSize name="...">` block against the selected size (or `all`) and
walks its variables/includes; the medium default and the min(W,H) normalization live in `fontPx`
(see IMPLEMENTATION.md).

## Where it lives in nano

All in `rust/crates/nano-core/src/esde_theme.rs` and the folder beside it:

- selection: `Choice::new` (`aspect_ratio` has the 16:9-seeded automatic loop, `font_size` the fallback).
- parse order: `Loader::theme`, `Loader::block` and the functions they call.
- `${var}` expansion: `variables.rs`, `put_in`.

## Verifying a change

Set the option on both nano (`persist.gammaos.nano.esde.{variant,colorscheme,fontsize,aspectratio}`)
and the control (`es_settings.xml` `Theme{Variant,ColorScheme,FontSize,AspectRatio}`, relaunch), and
diff. Exercise the axes the reference set actually varies: art-book-next / catppuccin declare several
`colorScheme`s and `fontSize`s; art-book-next declares 12 `aspectRatio`s. Watch the variant-trigger
confound (a `noVideos`/`noMedia`/`noGameMedia` trigger can swap the variant when media is absent) -
disable `ThemeVariantTriggers` on the control for a clean same-variant comparison.
