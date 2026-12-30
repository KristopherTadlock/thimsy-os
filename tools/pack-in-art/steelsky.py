#!/usr/bin/env python3
"""Makes Beneath a Steel Sky's art from the game's own files.

  steelsky.py GAME_DIR ART_DIR

capture.py runs libretro cores, and there is none for ScummVM's desktop build, so this reads the pictures
where the game keeps them (sky.dnr, the index; sky.dsk, the files, most packed with RNC method 1), as
ScummVM's sky engine does (engines/sky/disk.cpp, intro.cpp and screen.cpp). Nothing is drawn by hand:

  title        the opening's title, as it stands on the screen
  screenshot   the opening's scene with the commander, as it stands on the screen
  marquee      the title's letters, cut out of the picture behind them
  box          the title's letters over the picture behind them, and that scene

The game's readme allows modified versions when they are marked as such: LICENSE.txt and
mods/pack-in-media.txt say so. Needs Pillow.
"""

import os
import struct
import sys

from PIL import Image

W, H = 320, 200
SCENE_ROWS = 192   # a flirt (animation) covers the game's 320x192, not the panel under it
TITLE_PALETTE, TITLE_SCREEN = 60080, 60081
TITLE_FLIRTS = (60082, 60083)   # the machines slide by, and the title grows out of them
TITLE_STANDS, TITLE_LEAVES = 60084, 60085   # it stands there, then fades: the same picture without it
SCENE, SCENE_PALETTE = 59550, 59547
BOX = (720, 1000)


def u16(data, at):
    return int.from_bytes(data[at:at + 2], "little")


def unpack_rnc(data):
    """RNC method 1: blocks of Huffman coded runs, the plain bytes standing between the bits."""
    if data[:4] != b"RNC\x01":
        raise ValueError("not packed with RNC method 1")
    size, packed = struct.unpack(">II", data[4:12])
    blocks, src = data[17], data[18:18 + packed]
    out, at, held, count = bytearray(), 0, 0, 0

    def bits(want):
        nonlocal at, held, count
        while count < want:
            held |= u16(src, at) << count
            at += 2
            count += 16
        value = held & ((1 << want) - 1)
        held >>= want
        count -= want
        return value

    def table():
        lengths = [bits(4) for _ in range(bits(5))]
        codes, code = {}, 0
        for length in range(1, 17):
            for i, have in enumerate(lengths):
                if have == length:
                    codes[length, int(format(code >> (16 - length), f"0{length}b")[::-1], 2)] = i
                    code += 1 << (16 - length)
        return codes

    def value(codes):
        code = 0
        for length in range(1, 17):
            code |= bits(1) << (length - 1)
            if (length, code) in codes:
                n = codes[length, code]
                return n if n < 2 else bits(n - 1) | 1 << (n - 1)
        raise ValueError("a code that is in no table")

    bits(2)
    for _ in range(blocks):
        raw, back, length = table(), table(), table()
        for left in range(bits(16), 0, -1):
            n = value(raw)
            if n:
                start = at - 2 * (count // 16)   # the words read ahead are plain bytes
                out += src[start:start + n]
                at, count = start + n, count % 16
                held &= (1 << count) - 1
            if left > 1:
                distance = value(back) + 1
                for _ in range(value(length) + 2):
                    out.append(out[-distance])
    if len(out) != size:
        raise ValueError(f"{len(out)} bytes unpacked, not {size}")
    return bytes(out)


class Game:
    def __init__(self, folder):
        with open(os.path.join(folder, "sky.dnr"), "rb") as f:
            index = f.read()
        self.files = {}
        for at in range(4, 4 + 8 * struct.unpack_from("<I", index)[0], 8):
            self.files.setdefault(u16(index, at), index[at:at + 8])
        self.path = os.path.join(folder, "sky.dsk")

    def load(self, number):
        entry = self.files[number]
        flags = int.from_bytes(entry[5:8], "little")
        offset = int.from_bytes(entry[2:5], "little")
        offset = (offset & 0x7FFFFF) << 4 if offset >> 23 else offset   # the CD version's 16-byte units
        with open(self.path, "rb") as f:
            f.seek(offset)
            data = f.read(flags & 0x3FFFFF)
        if flags >> 23 or not u16(data, 0) & 0x80:
            return data
        plain = unpack_rnc(data[22:])
        return plain if flags >> 22 & 1 else data[:22] + plain

    def palette(self, number):
        return bytes((v << 2) + (v >> 4) for v in self.load(number)[:768])   # 6 bits a colour, on a VGA

    def flirt(self, number, screen):
        """Plays an animation onto `screen`: per frame, runs of pixels to pass over and to set."""
        data = self.load(number)
        at = 1
        for _ in range(data[0]):
            pos = 0
            while pos < W * SCENE_ROWS:
                run = 255
                while run == 255:
                    run = data[at]
                    at += 1
                    pos += run
                run = 255
                while run == 255:
                    run = data[at]
                    screen[pos:pos + run] = data[at + 1:at + 1 + run]
                    at += 1 + run
                    pos += run


def picture(screen, palette):
    img = Image.frombytes("P", (W, H), bytes(screen[:W * H]).ljust(W * H, b"\0"))
    img.putpalette(palette)
    return img.convert("RGB")


def letters(title, behind):
    """The title's letters alone: what differs from the picture behind, without the sparks beside them."""
    left = {i for i, (a, b) in enumerate(zip(title.getdata(), behind.getdata())) if a != b}
    mask = bytearray(W * H)
    while left:
        shape, todo = [], [left.pop()]
        while todo:
            i = todo.pop()
            shape.append(i)
            for j in (i - W, i + W, i - 1, i + 1):
                if j in left:
                    left.remove(j)
                    todo.append(j)
        if len(shape) > 100:
            for i in shape:
                mask[i] = 255
    alpha = Image.frombytes("L", (W, H), bytes(mask))
    out = title.convert("RGBA")
    out.putalpha(alpha)
    return out.crop(alpha.getbbox())


def scaled(img, width):
    return img.resize((width, round(img.height * width / img.width)), Image.NEAREST)


def box(scene, behind, logo):
    """A PC box: the machines filling it, the title above and the scene across it."""
    art = behind.crop((0, 0, W, SCENE_ROWS))
    art = art.resize((round(art.width * BOX[1] / art.height), BOX[1]), Image.NEAREST)
    left = (art.width - BOX[0]) // 2
    art = art.crop((left, 0, left + BOX[0], BOX[1]))
    art = Image.blend(art, Image.new("RGB", BOX, "#000000"), 0.35)
    big = scaled(logo, logo.width * 2)
    art.paste(big, ((BOX[0] - big.width) // 2, 60), big)
    wide = scaled(scene.crop((0, 0, W, SCENE_ROWS)), BOX[0])
    top = BOX[1] - wide.height - 90
    art.paste("#101010", (0, top - 6, BOX[0], top + wide.height + 6))
    art.paste(wide, (0, top))
    return art


def main():
    game = Game(sys.argv[1])
    out = os.path.join(sys.argv[2], "scummvm")
    os.makedirs(out, exist_ok=True)

    palette = game.palette(TITLE_PALETTE)
    screen = bytearray(game.load(TITLE_SCREEN)).ljust(W * H, b"\0")
    for flirt in TITLE_FLIRTS:
        game.flirt(flirt, screen)
    game.flirt(TITLE_STANDS, screen)
    title = picture(screen, palette)
    game.flirt(TITLE_LEAVES, screen)
    behind = picture(screen, palette)
    scene = picture(game.load(SCENE), game.palette(SCENE_PALETTE))
    logo = letters(title, behind)

    for name, img in (("title", title), ("screenshot", scene), ("marquee", scaled(logo, logo.width * 4)),
                      ("box", box(scene, behind, logo))):
        path = os.path.join(out, f"Beneath a Steel Sky - {name}.png")
        img.save(path, optimize=True)
        print(path, img.size)


if __name__ == "__main__":
    main()
