# A disc of our own: turns the display on and loops. No game data.
import struct, sys
S = 2048
img = bytearray(S * 400)
img[0:16] = b"SEGA SEGASATURN "
img[0x20:0x2a] = b"THIMSYTEST"
img[0xE0:0xE4] = struct.pack(">I", 0x1000)
img[0xF0:0xF4] = struct.pack(">I", 0x06010000)
# mov.l tvmd,r1; mov.w on,r0; mov.w r0,@r1; loop: bra loop; nop
img[0xE00:0xE12] = struct.pack(">9H", 0xD102, 0x9005, 0x2101, 0xAFFE, 9, 9, 0x25F8, 0, 0x8000)
both = lambda n: struct.pack("<I", n) + struct.pack(">I", n)
def rec(name, lba, size, d):
    r = bytes([0]) + both(lba) + both(size) + bytes(7) + bytes([2 if d else 0, 0, 0]) + struct.pack("<HH", 1, 256) + bytes([len(name)]) + name
    if len(r) % 2 == 0: r += b"\0"
    return bytes([len(r) + 1]) + r
v = 16 * S
img[v:v + 7] = b"\x01CD001\x01"
img[v + 80:v + 88] = both(400); img[v + 128:v + 132] = struct.pack("<HH", S, 8)[:2] + struct.pack(">H", S)
root = rec(b"\0", 18, S, True); img[v + 156:v + 156 + len(root)] = root
img[17 * S:17 * S + 7] = b"\xffCD001\x01"
d = root + rec(b"\1", 18, S, True) + rec(b"A.BIN;1", 19, S, False)
img[18 * S:18 * S + len(d)] = d
open(sys.argv[1], "wb").write(img)
