"""Render the Cairn app icon: a minimal red squirrel on a white disc.

No SVG rasteriser is available here, so paths are sampled to polylines and
filled by PIL at 8x, then box-filtered down. That is what gives clean edges at
16px, which is the size that actually matters for a taskbar.
"""
from PIL import Image, ImageDraw
import math, sys

S = 3072                      # render size (downsampled later)
RED   = (196, 62, 42)         # warm red, not a fire-engine primary
DARK  = (150, 44, 30)
WHITE = (255, 255, 255)

def cubic(p0, p1, p2, p3):
    """Sample a cubic finely enough that no chord is longer than ~2 device
    pixels at the master resolution. A fixed sample count is what made the long
    sweep of the tail visibly faceted: 48 chords across a 1200px arc is a 25px
    straight line, and it shows."""
    ctrl = (abs(p1[0]-p0[0]) + abs(p1[1]-p0[1]) +
            abs(p2[0]-p1[0]) + abs(p2[1]-p1[1]) +
            abs(p3[0]-p2[0]) + abs(p3[1]-p2[1]))       # control-polygon length, 0..100 units
    n = int(max(24, min(2000, ctrl * S / 100.0 / 2.0)))
    out = []
    for i in range(1, n + 1):
        t = i / n
        u = 1 - t
        out.append((
            u*u*u*p0[0] + 3*u*u*t*p1[0] + 3*u*t*t*p2[0] + t*t*t*p3[0],
            u*u*u*p0[1] + 3*u*u*t*p1[1] + 3*u*t*t*p2[1] + t*t*t*p3[1],
        ))
    return out


def flatten(segs):
    """segs: [('M',x,y), ('C',x1,y1,x2,y2,x,y), ('L',x,y), ...] in a 0..100 box."""
    pts, cur = [], None
    for seg in segs:
        k = seg[0]
        if k == 'M':
            cur = (seg[1], seg[2]); pts.append(cur)
        elif k == 'L':
            cur = (seg[1], seg[2]); pts.append(cur)
        elif k == 'C':
            p1, p2, p3 = (seg[1], seg[2]), (seg[3], seg[4]), (seg[5], seg[6])
            pts.extend(cubic(cur, p1, p2, p3)); cur = p3
    pts = [(50 + (x - 50) * FIT, 50 + (y - 50) * FIT) for x, y in pts]
    return [(x * S / 100.0, y * S / 100.0) for x, y in pts]

def render(paths, bg_circle=True):
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    if bg_circle:
        d.ellipse([0, 0, S - 1, S - 1], fill=WHITE)
    for segs, colour in paths:
        d.polygon(flatten(segs), fill=colour)
    return img

# --------------------------------------------------------------------------
# The squirrel. Sitting in profile, facing left, tail sweeping up behind.
# --------------------------------------------------------------------------
# Composition: a small, compact animal low and left, under an enormous tail that
# arcs over it and hooks down at the tip. That size contrast - not anatomical
# detail - is what makes the shape read as a squirrel at 16 pixels.

# Drawn first, so the body sits on top of it.
TAIL = [
    ('M', 50, 84),
    ('C', 72, 87, 88, 72, 89, 50),      # outer: out right, up the side
    ('C', 90, 30, 78, 14, 58,  9),      # over the crest
    ('C', 45,  6, 33, 12, 31, 22),      # down the left, into the hook
    ('C', 30, 28, 33, 33, 37, 33),      # the tip
    ('C', 40, 31, 40, 27, 43, 24),      # inner edge, back up and over
    ('C', 50, 20, 58, 25, 64, 35),      # then down, following the back
    ('C', 70, 46, 70, 60, 64, 70),
    ('C', 60, 78, 55, 82, 50, 84),
]

# Head, chest, haunch and feet as one silhouette, facing left.
BODY = [
    ('M', 16, 53),                      # snout
    ('C', 16, 48, 18, 45, 22, 43),      # muzzle up to the brow
    ('C', 21, 38, 22, 33, 25, 32),      # front edge of the ear
    ('C', 28, 33, 30, 38, 30, 43),      # tip, then down behind it
    ('C', 34, 45, 36, 48, 36, 51),      # skull to the nape
    ('C', 34, 52, 33, 54, 33, 56),      # the neck notch
    ('C', 40, 59, 46, 65, 49, 72),      # back into the haunch
    ('C', 52, 79, 50, 84, 45, 86),      # rump to the ground
    ('C', 39, 87, 32, 87, 28, 84),      # hind foot along the base
    ('C', 25, 82, 25, 78, 27, 76),      # up to the front leg
    ('C', 23, 75, 20, 75, 19, 73),      # front paw, tucked, pointing left
    ('C', 18, 70, 21, 68, 24, 69),
    ('C', 22, 63, 20, 58, 19, 55),      # chest and chin
    ('C', 18, 54, 17, 53, 16, 53),
]

EYE = [
    ('M', 25, 43),
    ('C', 27, 43, 28, 45, 27, 47),
    ('C', 25, 48, 23, 47, 23, 45),
    ('C', 23, 44, 24, 43, 25, 43),
]

paths = [(TAIL, DARK), (BODY, RED), (EYE, WHITE)]

if __name__ == "__main__":
    img = render(paths)
    img.save("/home/claude/icon/master.png")
    # Contact sheet on a dark ground so the white disc is actually visible,
    # plus the two sizes a taskbar and a title bar really use.
    sheet = Image.new("RGB", (900, 300), (38, 42, 48))
    sheet.paste(img.resize((280, 280), Image.LANCZOS), (10, 10), img.resize((280, 280), Image.LANCZOS))
    for i, px in enumerate((48, 32, 16)):
        s2 = img.resize((px, px), Image.LANCZOS)
        big = s2.resize((256, 256), Image.NEAREST)
        sheet.paste(big, (310 + i * 0, 10), big) if False else None
    x = 310
    for px in (48, 32, 16):
        s2 = img.resize((px, px), Image.LANCZOS)
        big = s2.resize((px * 5, px * 5), Image.NEAREST)
        sheet.paste(big, (x, 10), big)
        x += px * 5 + 20
    sheet.save("/home/claude/icon/contact.png")
    print("written")

def _bmp_frame(img):
    """One ICO frame in the classic BMP form: BITMAPINFOHEADER, a bottom-up
    32bpp BGRA image, then a 1bpp AND mask.

    Windows documents PNG-compressed frames only for 256x256. Smaller PNG
    frames are accepted by some shell paths and quietly ignored by others -
    and when they are ignored Windows falls back to the 256px frame and scales
    it down, which is exactly what a "low resolution" taskbar icon looks like.
    BMP for everything under 256 removes that failure mode.
    """
    import struct
    w, h = img.size
    px = img.convert("RGBA").load()

    xor = bytearray()
    for y in range(h - 1, -1, -1):              # bottom-up
        for x in range(w):
            r, g, b, a = px[x, y]
            xor += bytes((b, g, r, a))

    # 1bpp AND mask, rows padded to 4 bytes. All zero = "use the alpha channel".
    row_bytes = ((w + 31) // 32) * 4
    and_mask = bytes(row_bytes * h)

    header = struct.pack("<IiiHHIIiiII",
                         40, w, h * 2, 1, 32, 0, len(xor) + len(and_mask), 0, 0, 0, 0)
    return header + bytes(xor) + and_mask


def build_ico(path):
    """Two artworks in one file: the detailed mark for 32px and up, and a
    tighter, eyeless version for 16-24px, where the eye is one grey pixel and
    the padding is the difference between a squirrel and a red smudge."""
    global FIT
    FIT = 0.88
    detail = render(paths)
    # Below 32px the two-tone tail and the eye are noise: the darker tail becomes
    # the loudest thing in the mark and the animal disappears under it. The small
    # frames are one flat red, drawn nearly full-bleed, and rely on the white
    # channel between tail and back to carry the shape.
    FIT = 1.03
    small = render([(TAIL, RED), (BODY, RED)])
    FIT = 0.88

    frames = []
    for px in (16, 20, 24):
        frames.append(small.resize((px, px), Image.LANCZOS))
    for px in (32, 40, 48, 64, 96, 128, 256):
        frames.append(detail.resize((px, px), Image.LANCZOS))

    import io, struct
    payloads = []
    for f in frames:
        if f.width >= 256:
            buf = io.BytesIO()
            f.save(buf, format="PNG")           # PNG only where Windows guarantees it
            payloads.append(buf.getvalue())
        else:
            payloads.append(_bmp_frame(f))

    out = io.BytesIO()
    out.write(struct.pack("<HHH", 0, 1, len(frames)))
    offset = 6 + 16 * len(frames)
    for f, data in zip(frames, payloads):
        w = 0 if f.width >= 256 else f.width    # 0 means 256 in an ICONDIRENTRY
        h = 0 if f.height >= 256 else f.height
        out.write(struct.pack("<BBBBHHII", w, h, 0, 0, 1, 32, len(data), offset))
        offset += len(data)
    for data in payloads:
        out.write(data)
    open(path, "wb").write(out.getvalue())
    return [(f.width, f.height) for f in frames]
