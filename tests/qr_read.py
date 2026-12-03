"""Reads a version 4 QR code from a clean picture, following the standard rather than src/qr.h.

Finds the code by its corners, checks the format bits against the published table, undoes the
mask and verifies the error correction by evaluating the codeword polynomial at its roots.
"""
import sys
from PIL import Image

SIZE = 33
# ISO 18004 table C.1: format strings for level L, masks 0 to 7
FORMATS = {"111011111000100": 0, "111001011110011": 1, "111110110101010": 2, "111100010011101": 3,
           "110011000101111": 4, "110001100011000": 5, "110110001000001": 6, "110100101110110": 7}
MASKS = [lambda r, c: (r + c) % 2, lambda r, c: r % 2, lambda r, c: c % 3, lambda r, c: (r + c) % 3,
         lambda r, c: (r // 2 + c // 3) % 2, lambda r, c: r * c % 2 + r * c % 3,
         lambda r, c: (r * c % 2 + r * c % 3) % 2, lambda r, c: ((r + c) % 2 + r * c % 3) % 2]


def modules(path):
    img = Image.open(path).convert("L").point(lambda p: 255 if p < 100 else 0)
    x0, y0, x1, y1 = img.getbbox()
    step = (x1 - x0) / SIZE
    assert abs((y1 - y0) / SIZE - step) < 0.2, "not square"
    return [[img.getpixel((int(x0 + (c + .5) * step), int(y0 + (r + .5) * step))) > 0
             for c in range(SIZE)] for r in range(SIZE)]


def reserved(r, c):
    finder = (r < 9 and c < 9) or (r < 9 and c >= SIZE - 8) or (r >= SIZE - 8 and c < 9)
    return finder or r == 6 or c == 6 or (24 <= r <= 28 and 24 <= c <= 28)


def read(path):
    m = modules(path)
    row8 = [0, 1, 2, 3, 4, 5, 7, 8]
    first = [m[8][c] for c in row8] + [m[r][8] for r in (7, 5, 4, 3, 2, 1, 0)]
    second = [m[SIZE - 1 - i][8] for i in range(7)] + [m[8][SIZE - 8 + i] for i in range(8)]
    text = "".join("01"[b] for b in first)
    assert text == "".join("01"[b] for b in second), "format copies differ"
    mask = MASKS[FORMATS[text]]

    bits, up, col = [], True, SIZE - 1
    while col > 0:
        if col == 6:
            col -= 1
        for r in (range(SIZE - 1, -1, -1) if up else range(SIZE)):
            for c in (col, col - 1):
                if not reserved(r, c):
                    bits.append(m[r][c] ^ (mask(r, c) == 0))
        up, col = not up, col - 2
    assert len(bits) == 807, len(bits)  # 100 codewords and 7 spare bits
    words = [int("".join("01"[b] for b in bits[i * 8:i * 8 + 8]), 2) for i in range(100)]

    exp, x = [], 1
    for _ in range(255):
        exp.append(x)
        x = x << 1 ^ (0x11D if x & 128 else 0)
    log = {v: i for i, v in enumerate(exp)}
    for root in range(20):
        total = 0
        for w in words:
            total = (exp[(log[total] + root) % 255] if total else 0) ^ w
        assert total == 0, "error correction does not match"

    stream = "".join(f"{w:08b}" for w in words[:80])
    assert stream[:4] == "0100", "not byte mode"
    n = int(stream[4:12], 2)
    return bytes(int(stream[12 + i * 8:20 + i * 8], 2) for i in range(n)).decode()


print(read(sys.argv[1]))
