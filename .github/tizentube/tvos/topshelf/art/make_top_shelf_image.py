"""Draws the TizenTube Top Shelf images (static fallback; formerly also the full-screen
background of the Top Shelf extension): colored rounded "play" triangles
around the TizenTube logo, on a light background."""
import math, random, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

logo_path, out_dir = sys.argv[1], sys.argv[2]
W, H, SS = 4640, 1440, 2  # final size (@2x Wide) and supersampling
PALETTE = ["#FF3D3D", "#FF8A1F", "#FFC928", "#2FC46B", "#16B7D9", "#2F7CF6",
           "#6A4CF5", "#E84393", "#5C2D51", "#00A7A0"]

def rounded_triangle(cx, cy, r, rot, rad):
    """Equilateral triangle (circumradius r) with rounded corners (radius rad)."""
    pts = []
    for k in range(3):
        a = rot + k * 2 * math.pi / 3
        # corner circle center, pulled in so the outline keeps circumradius r
        d = r - rad / math.sin(math.pi / 6)
        ccx, ccy = cx + d * math.cos(a), cy + d * math.sin(a)
        for j in range(13):  # arc spanning 120 degrees around the corner
            t = a - math.pi / 3 + j * (2 * math.pi / 3) / 12
            pts.append((ccx + rad * math.cos(t), ccy + rad * math.sin(t)))
    return pts

def render(W, H, ex, ey, count, hx, hy, lw, seed=2026):
    rng = random.Random(seed)
    big = Image.new("RGBA", (W * SS, H * SS))
    # background: soft off-white vertical gradient
    g = np.linspace(0, 1, H * SS)[:, None]
    top, bot = np.array([252, 252, 255]), np.array([238, 241, 248])
    bgarr = (top * (1 - g) + bot * g)[:, None, :].repeat(W * SS, axis=1)
    big = Image.fromarray(np.dstack([bgarr, np.full((H * SS, W * SS), 255)]).astype(np.uint8), "RGBA")

    # keep-out ellipse around the logo
    tris = []
    tries = 0
    while len(tris) < count and tries < 20000:
        tries += 1
        x, y = rng.uniform(-150, W + 150), rng.uniform(-150, H + 150)
        dn = ((x - W / 2) / ex) ** 2 + ((y - H / 2) / ey) ** 2
        if dn < 1:
            continue
        # bigger triangles further from the logo
        r = rng.uniform(70, 150) + min(dn - 1, 3) * rng.uniform(30, 90)
        if any(math.hypot(x - tx, y - ty) < (r + tr) * 0.78 for tx, ty, tr, *_ in tris):
            continue
        tris.append((x, y, r, rng.uniform(0, 2 * math.pi), rng.choice(PALETTE),
                     rng.uniform(0.80, 1.0)))

    shadow = Image.new("L", big.size, 0)
    sd = ImageDraw.Draw(shadow)
    layer = Image.new("RGBA", big.size, (0, 0, 0, 0))
    ld = ImageDraw.Draw(layer)
    for x, y, r, rot, col, op in sorted(tris, key=lambda t: t[2]):
        pts = [(px * SS, py * SS) for px, py in rounded_triangle(x, y, r, rot, r * 0.22)]
        spts = [(px + 10 * SS, py + 16 * SS) for px, py in pts]
        sd.polygon(spts, fill=40)
        c = tuple(int(col[i:i + 2], 16) for i in (1, 3, 5)) + (int(255 * op),)
        ld.polygon(pts, fill=c)
    shadow = shadow.filter(ImageFilter.GaussianBlur(22 * SS))
    big.alpha_composite(Image.merge("RGBA", (Image.new("L", big.size, 30),) * 3 + (shadow,)))
    big.alpha_composite(layer)
    img = big.resize((W, H), Image.LANCZOS)

    # white halo behind the logo
    halo = Image.new("L", (W, H), 0)
    ImageDraw.Draw(halo).ellipse((W / 2 - hx, H / 2 - hy, W / 2 + hx, H / 2 + hy), fill=235)
    halo = halo.filter(ImageFilter.GaussianBlur(90))
    img.alpha_composite(Image.merge("RGBA", (Image.new("L", (W, H), 255),) * 3 + (halo,)))

    logo = Image.open(logo_path).convert("RGBA")
    logo = logo.resize((lw, round(logo.height * lw / logo.width)), Image.LANCZOS)
    img.alpha_composite(logo, ((W - logo.width) // 2, (H - logo.height) // 2))
    img = img.convert("RGB")
    return img

img = render(W, H, 1350, 560, 95, 1300, 470, 2200)

wide2 = img
wide1 = img.resize((W // 2, H // 2), Image.LANCZOS)
std2 = img.crop(((W - 3840) // 2, 0, (W - 3840) // 2 + 3840, H))
std1 = std2.resize((1920, 720), Image.LANCZOS)
for im, name in ((wide2, "wide@2x"), (wide1, "wide"), (std2, "std@2x"), (std1, "std")):
    im.save(f"{out_dir}/{name}.png", optimize=True)
# Full-screen background shown by the Top Shelf extension when there are no
# recommendations (3840x2160, the size of the 4K home screen).
full = render(3840, 2160, 1250, 640, 150, 1200, 560, 2000)
# Copied by hand to ../Background.jpg.
full.convert("RGB").save(f"{out_dir}/Background.jpg", quality=92, optimize=True)
print("ok")
