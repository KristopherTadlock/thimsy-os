#!/usr/bin/env bash
# Edit of the source tree (argument 1), as a script because the source's files
# have CRLF line endings. The OpenGL renderer centres the 4:3 (or 16:9) picture
# only on a screen wider than it is tall; any other screen it treats as a phone
# held upright and puts the picture at the top, leaving the space below for its
# touch pad. The RG Cube's 720x720 screen is square, so the picture sat at the top
# with a 180-pixel black band under it (owner, 2026-12-15: "is there a setting to
# center the game on the screen"; the app has none). A square screen now counts
# as a wide one: the picture is centred, 90 pixels above and below. Wider screens
# (a monitor) are unchanged; taller ones (a phone upright) still put it at the top.
# The Vulkan renderer already centres (it is not in this build).
set -euo pipefail
exec python3 -I - "$1/yabause/src/vidogl.c" <<'PY'
import sys

path = sys.argv[1]
data = open(path, "rb").read()
old = (b"            if (  (GlHeight * wrate) > GlWidth) {\r\n"
       b"              if (GlWidth > GlHeight) {\r\n")
new = (b"            if (  (GlHeight * wrate) > GlWidth) {\r\n"
       b"              if (GlWidth >= GlHeight) {   /* Thimsy: a square screen centres too */\r\n")
assert data.count(old) == 1, "vidogl.c: not the expected SetSaturnResolution"
open(path, "wb").write(data.replace(old, new))
PY
