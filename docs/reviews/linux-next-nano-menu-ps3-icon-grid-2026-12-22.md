# Adversarial review: `nano/NanoMenuPS3IconGrid.cpp`

Review #434. Reviewed at queue base `373eaef6` (404 lines); the file is
byte-identical at linux-next tip `128b5ee5c` (no diff base→tip), and the
`NanoMenu.h` IconGrid declarations are unchanged there, so every finding
stands at tip. Callers checked at tip: `NanoMenuPS3Menu.cpp` (dpad/enter/
back/render dispatch, `PS3_GS_PICKFILE`), `NanoMenuInput.cpp` (Y filter OSK,
X import, Home), `NanoMenuPS3Icons.cpp` (`decodeRetroIconRGBA`,
`bevelFromRGBA`, `resolveSystemIcon`), `NanoMenuPS3Folder.cpp`
(`otherIconRefs`, `gsRemoveSystem`, folder browser), `NanoMenuOverlay.cpp`
(GPU park). Review only — no fixes. A Python probe modeled the geometry,
LRU and cursor/top logic; no code compiled, no device run. Deduped against
prior PR #160 reports (see bottom).

## Architecture verdict

Shared `[core]` TU (`nano/build/sources.txt:53`, also in `Android.bp`), zero
`#if`; platform contract is the Android-shaped filesystem
(`/data/system/...` dev override, then `/system/etc/...`), same as the rest
of the PS3 menu family. It is really two subsystems sharing a screen: the
grid picker (enumerate/filter/LRU thumbnails/render/nav) and the custom-icon
importer (`gsOpenIconFilePicker`/`gsIconFileSelect`, file copy + config
commit). `downscaleRGBA` (`:104-122`) duplicates the box-average
`artDownscaleRGBA` in `NanoMenuPS3Icons.cpp:538` (static there, so a second
copy here). The folder-picker target is a bare magic int (`9`) spread across
this file, `NanoMenuPS3Folder.cpp:619` and the `PS3_GS_PICKFILE` dispatch —
and the header comment still says target 6 (`NanoMenu.h:4437`), the exact
collision the folder browser comment says was fixed by moving to 9. No test
links or references this TU.

## Medium

1. **The selection can be off-screen: cursor/top invariant is not
   maintained on open or on filter.** `openIconGridPicker` (`:166-188`)
   pre-selects the system's current `retroarch:` icon by setting
   `mIconGridCursor = i` but leaves `mIconGridTop = 0`, so reopening the
   picker for any icon past the first page (15 cells at 5×3; the set is
   849) shows page one with no visible selection ring — only the footer
   name betrays where the cursor is. Same shape in `applyIconGridFilter`
   (`:83-99`): it resets `mIconGridTop = 0` but only clamps the cursor, so
   filtering from deep in the list leaves the cursor (e.g. clamped to 99 of
   100 matches) below the visible rows. `iconGridNav` repairs `top` only
   when the user next moves, and then the view jumps. Probe confirmed both
   states render with the cursor outside `first..last`. Fix seam: one
   `ensureCursorVisible()` used by open, filter and nav.

2. **Icon import overwrites in place and can destroy the previous icon;
   close errors are ignored and nothing is fsynced.**
   `gsIconFileSelect` (`:237-259`) opens the destination with `"wb"`,
   truncating it before a single byte is copied. On re-import over the
   system's own current icon file, any mid-copy failure (share/SD drop,
   disk full) then `unlink(dst)` — the old icon is gone while `iconRef`
   still points at that path, so the system silently falls back to the
   generic cartridge. `fclose(out)`'s return is ignored, so a buffered
   write error surfacing only at close (full filesystem, NFS share) leaves
   `ok == true` and commits a truncated file. And there is no fsync of the
   file (or directory) before `saveSystemsConfig()` persists the `file:`
   ref, so a power cut can leave config pointing at a zero-length icon.
   Fix seam: copy to a temp name in the same directory, check
   `fflush`/`fclose`, fsync, rename over the destination.

## Low-medium

3. **Re-import leaks the cached texture pair.** `:260-263` erases the
   `mPs3IconRefCache` entry for the new `file:` ref without
   `glDeleteTextures` on either handle. For a real (non-fallback) entry
   both textures are owned solely by that cache — compare the GPU-park
   sweep in `NanoMenuOverlay.cpp:1884-1895`, which deletes them with an
   alias guard for the failure entries that point at
   `mIconTextures[16]`/its bevel. Each re-import of an icon for the same
   system leaks a full-resolution texture plus its bevel (the import is
   copied verbatim, so the texture is whatever size the source was) for
   the rest of the process. Fix needs the same alias guard, not a bare
   delete.

## Low

4. **Thumbnail LRU cap (28) is smaller than the maximum visible cell
   count (30), and failure entries bypass eviction.**
   `kGridThumbMax = 28` (`:36`) vs `gridCols` ≤ 6 × `gridRows` ≤ 5 = 30
   visible cells (`:38-49`, `:340-341`). At 6×5 (needs a ≥1140-wide,
   taller-than-wide panel, e.g. 1140×1440 portrait/external — not the
   720×720 Cube, which shows 6) the render loop's sequential scan over a
   smaller LRU is the classic 100%-miss pattern: the probe shows all 30
   cells re-decoding PNG + regenerating the bevel synchronously in
   `renderIconGridPicker` every frame, forever, while the grid is open.
   Separately, the decode-failure path (`:136-140`) inserts into
   `mIconGridLru`/`mIconGridThumb` with no eviction loop — eviction only
   runs on the success path (`:147-156`) — so a directory of broken icons
   grows both containers to the full name count (probe: 849 entries vs
   cap 28) until a success happens to trim them. Bounded and small, but
   the cap is not the invariant the comment claims. Fix seam: cap ≥
   cols×rows (or derive it), evict on both paths.

5. **Icon enumeration latches once and a stray dev file shadows the whole
   shipped set.** `loadIconGridNames` (`:54-81`) returns forever once
   `mIconGridNames` is non-empty, and stops at the first directory with
   any `.png`: one stray file in `/data/system/nano_xmb/icons_retroarch`
   hides all 849 shipped icons, and icons added to either directory after
   first open never appear until restart — despite the dev-override dir
   existing precisely for iterating on assets. Entries are not stat'd, so
   subdirectories or unreadable files named `*.png` are listed, render as
   permanently blank cells (negative-cached at `:137`), and are still
   selectable, assigning a `retroarch:` ref that resolves to the fallback
   cartridge. Case-variant duplicates (`Foo.png`/`foo.png`) both list and
   sort adjacently with unspecified order.

## Deduped (already filed, still standing at tip)

- JPEG imports can never display (`resolveSystemIcon` decodes `file:` with
  libpng only) and the uncapped synchronous full-res decode of imported
  icons: PS3Icons review findings 4 and 1, which cite this file's
  `:211-264`. Not recounted here.
- Synchronous decode in the render path generally: same PS3Icons finding 1;
  finding 4 above is only the LRU-cap interaction that makes it per-frame
  at 6×5.

## Gaps

No compile (TU needs the full NanoMenu/GL/Android header surface), no
device run; geometry/LRU/cursor claims are from a Python model of the
extracted logic, not the binary. Touch-zone behavior, OSK filter flow and
folder-browser dispatch were read statically only. Whether any shipping
panel actually reaches 6×5 was not verified against the display-mode list.
