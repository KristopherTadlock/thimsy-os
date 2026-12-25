// The shared encoder, for reference and tests.
// Border hint (format 5): the viewport's outermost screen pixel on each side (after scaling: a fraction
// of a native pixel) is (1 + d, 0, 1) / 255, d a base-4 digit: a ring a step or a few from black. The
// digits form 53-pixel tiles end to end along each edge: the sync 3 0 3 0, then 41 data digits, then 8
// check digits. Data, each field least significant digit first: the frame's width (7 digits), its
// height (7), the viewport's width (7), its height (7), the edge (1: 0 top row, 1 bottom row, 2 left
// column, 3 right column), the tile's number along it (5), the inset (7). Sizes up to 16383; edges up
// to 1024 tiles, 54272 pixels. Check: h = 0, then for each data digit d,
// h = (h * 31 + d + 1) mod 65521; written as 8 digits, least significant first. Rows run along x and
// own the corners; columns run along y from the second row. A tile cut short at an edge's end is 0s.
// Never off the screen: where the viewport runs past the window's left or top (a zoom, an overscan
// crop), the window's own first column or row is inside the viewport, and the ring is drawn there
// instead, its inset saying how far in from the viewport's edge it is. The window's first column and
// row are found from the pixel's own window position, so this needs no screen size: a viewport past
// the right or bottom still has its left or top on screen. (GL's first row is the window's bottom: the
// side is the one of the viewport that row is nearer.)
// One tile that passes its check gives the viewport's rectangle and the frame, so overlays hiding the
// rest of the ring don't matter. The arithmetic is exact in 32-bit floats (no integers needed): only
// divisions by powers of two, and rounding that a division an ulp off can't change.

float tb_pow4(float j)
{
   float p = 1.0;
   for (int k = 0; k < 8; k++) {  // j up to 7: the check's top digit
      if (float(k) < j) p *= 4.0;
   }
   return p;
}

// Digit j (base 4) of v: exact, the divisor being a power of two.
float tb_digitOf(float v, float j)
{
   float q = floor(v / tb_pow4(j));
   return q - 4.0 * floor(q / 4.0);
}

// x mod m for 0 <= x < 2^24, whole numbers, safe from a division an ulp off.
float tb_mod(float x, float m)
{
   float r = x - m * floor((x + 0.5) / m);
   if (r < 0.0) r += m;
   if (r >= m) r -= m;
   return r;
}

// Data digit k: the four sizes (7 digits each), the edge, the tile (5), the inset (7).
float tb_dataDigit(float k, vec4 sizes, float edge, float tile, float inset)
{
   if (k < 28.0) {
      float f = floor((k + 0.5) / 7.0);
      float j = k - 7.0 * f;
      float v = f < 0.5 ? sizes.x : (f < 1.5 ? sizes.y : (f < 2.5 ? sizes.z : sizes.w));
      return tb_digitOf(v, j);
   }
   if (k < 28.5) return edge;
   if (k < 33.5) return tb_digitOf(tile, k - 29.0);
   return tb_digitOf(inset, k - 34.0);
}

float tb_check(vec4 sizes, float edge, float tile, float inset)
{
   float h = 0.0;
   for (int k = 0; k < 41; k++) {
      h = tb_mod(h * 31.0 + tb_dataDigit(float(k), sizes, edge, tile, inset) + 1.0, 65521.0);
   }
   return h;
}

// The digit at position i (from the edge's start) of an edge len pixels long, drawn inset pixels in
// from it.
float tb_digit(float edge, float i, float len, vec4 sizes, float inset)
{
   float tile = floor((i + 0.5) / 53.0);
   float k = i - 53.0 * tile;
   if ((tile + 1.0) * 53.0 > len + 0.5) return 0.0;
   if (k < 3.5) return (k < 0.5 || (k > 1.5 && k < 2.5)) ? 3.0 : 0.0;
   float d = k - 4.0;
   tile = tb_mod(tile, 1024.0);
   if (d < 40.5) return tb_dataDigit(d, sizes, edge, tile, inset);
   return tb_digitOf(tb_check(sizes, edge, tile, inset), d - 41.0);
}

// Whether output pixel p (whole numbers from the viewport's top-left) of a viewport `view` is on the
// ring, and its colour. frame: the native frame's size. win: the pixel's window position
// (gl_FragCoord.xy, centres at .5): the window's first column and row stand in for a viewport edge
// that's off the screen. turned: the viewport is turned a quarter on the window (RetroArch's
// rotation), so the window's first row runs along a viewport column and its first column along a row.
bool tb_ring(vec2 p, vec2 view, vec2 frame, vec2 win, bool turned, vec4& color)
{
   bool top = p.y < 0.5, bottom = p.y > view.y - 1.5;
   bool left = p.x < 0.5, right = p.x > view.x - 1.5;
   float insetY = 0.0, insetX = 0.0;
   bool alongRows = turned ? win.x < 1.0 : win.y < 1.0;     // a window edge along a viewport row
   bool alongColumns = turned ? win.y < 1.0 : win.x < 1.0;  // and along a viewport column
   // A window edge along a row, inside the viewport: the viewport's top or bottom is off the screen.
   if (!(top || bottom) && alongRows) {
      if (p.y < view.y * 0.5) { top = true; insetY = p.y; } else { bottom = true; insetY = view.y - 1.0 - p.y; }
   }
   // A window edge along a column, inside the viewport: its left or right is off the screen.
   if (!(left || right) && alongColumns) {
      if (p.x < view.x * 0.5) { left = true; insetX = p.x; } else { right = true; insetX = view.x - 1.0 - p.x; }
   }
   if (!(top || bottom || left || right)) return false;
   vec4 sizes = vec4(tb_mod(floor(frame.x + 0.5), 16384.0), tb_mod(floor(frame.y + 0.5), 16384.0),
                     tb_mod(floor(view.x + 0.5), 16384.0), tb_mod(floor(view.y + 0.5), 16384.0));
   float d;
   if (top || bottom) {
      d = tb_digit(top ? 0.0 : 1.0, p.x, sizes.z, sizes, tb_mod(insetY, 16384.0));
   } else {
      d = tb_digit(left ? 2.0 : 3.0, p.y - 1.0, sizes.w - 2.0, sizes, tb_mod(insetX, 16384.0));
   }
   color = vec4((1.0 + d) / 255.0, 0.0, 1.0 / 255.0, 1.0);
   return true;
}
