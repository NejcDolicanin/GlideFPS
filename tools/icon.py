#!/usr/bin/env python3
# Make src/glidefps.ico from a square picture with "FPS" written over it in orange: 16, 32 and 48
# pixels, 256 colours each (Windows 98 reads no PNG or alpha icons).    tools/icon.py <picture> [out.ico]
import os, struct, sys
from PIL import Image, ImageDraw, ImageFont

ORANGE = (255, 128, 0)
TTF = next((p for p in ('/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf',
                         '/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf') if os.path.exists(p)), None)
FONT = {'F': ('####', '#...', '###.', '#...', '#...'),          # 4 x 5 pixels, for the 16 pixel icon
        'P': ('###.', '#..#', '###.', '#...', '#...'),
        'S': ('.###', '#...', '.##.', '...#', '###.')}

def label(im, n, text='FPS'):
    d = ImageDraw.Draw(im)
    if n >= 32 and TTF:                                         # a real font where there is room for one
        f = ImageFont.truetype(TTF, n * 7 // 16)
        l, t, r, b = d.textbbox((0, 0), text, font=f, stroke_width=n // 16)
        d.text(((n - (r - l)) // 2 - l, -t), text, font=f, fill=ORANGE, stroke_width=n // 16, stroke_fill=(0, 0, 0))
        return
    k = n // 16
    cells = [(1 + i * 5 + x, 1 + y) for i, c in enumerate(text) for y, r in enumerate(FONT[c])
             for x, v in enumerate(r) if v == '#']
    for x, y in cells:                                          # black edge first, then the letters
        d.rectangle(((x - 1) * k, (y - 1) * k, (x + 2) * k - 1, (y + 2) * k - 1), fill=(0, 0, 0))
    for x, y in cells:
        d.rectangle((x * k, y * k, (x + 1) * k - 1, (y + 1) * k - 1), fill=ORANGE)

def entry(src, n):
    logo = src.resize((n, n), Image.LANCZOS)
    im = logo.copy()
    label(im, n)
    white = logo.split()[2].point(lambda v: 0 if v < 96 else min(255, (v - 96) * 2))    # the white "3dfx" lettering
    im.paste(logo, (0, 0), white)                               # back on top: its f reaches up into the label
    im = im.quantize(256, method=Image.MEDIANCUT, dither=Image.NONE)
    pal = im.getpalette()[:768] + [0] * 768
    pix = im.tobytes()
    row = (n + 3) & ~3
    xor = b''.join(pix[y * n:(y + 1) * n] + bytes(row - n) for y in range(n - 1, -1, -1))   # bottom-up
    mask = bytes(((n + 31) // 32 * 4) * n)                                                  # opaque
    head = struct.pack('<IiiHHIIiiII', 40, n, n * 2, 1, 8, 0, len(xor) + len(mask), 0, 0, 256, 0)
    table = b''.join(bytes((pal[i * 3 + 2], pal[i * 3 + 1], pal[i * 3], 0)) for i in range(256))
    return head + table + xor + mask

src = Image.open(sys.argv[1]).convert('RGB')
out = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'src', 'glidefps.ico')
sizes = (16, 32, 48)
data = [entry(src, n) for n in sizes]
with open(out, 'wb') as f:
    f.write(struct.pack('<HHH', 0, 1, len(sizes)))
    off = 6 + 16 * len(sizes)
    for n, d in zip(sizes, data):
        f.write(struct.pack('<BBBBHHII', n, n, 0, 0, 1, 8, len(d), off))
        off += len(d)
    for d in data:
        f.write(d)
