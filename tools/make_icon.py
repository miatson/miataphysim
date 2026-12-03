"""Draws the MiataPhySim artwork in the app's colours:
  app/resources/icon.ico   exe + window icon (flat: finned dart striking a plate, spall off the back)
  app/resources/icon.png   1024 px icon, for Discord (Rich Presence asset "icon")
  app/resources/banner.png 1920x1080 cover in the style of the loading screen (main.cpp)
Run: python tools/make_icon.py   (needs Pillow; fonts from C:/Windows/Fonts)"""
import os
from PIL import Image, ImageDraw, ImageFont

OUT = os.path.join(os.path.dirname(__file__), "..", "app", "resources")
FONTS = "C:/Windows/Fonts"


def icon(S=1024, k=2):
    """Flat mark: a finned long-rod dart striking an armour plate, spall off the back.
    Three flat colours, no gradients or glow. Drawn at k x size for clean edges."""
    W = S * k
    img = Image.new("RGBA", (W, W), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)

    def P(*pts):  # icon units (0..1024) -> pixels
        return [(x * k, y * k) for x, y in pts]

    BG, BLUE, WHITE, HOT = (17, 19, 26), (66, 133, 220), (238, 241, 247), (255, 140, 50)
    d.rounded_rectangle([0, 0, W - 1, W - 1], radius=228 * k, fill=BG)

    # Plate with a V crater in its face and a bulge on its back face.
    d.rectangle([610 * k, 150 * k, 790 * k, 874 * k], fill=BLUE)
    d.polygon(P((610, 400), (712, 512), (610, 624)), fill=BG)
    d.polygon(P((790, 452), (828, 512), (790, 572)), fill=BLUE)
    # Spall shards flying off the back.
    d.polygon(P((856, 462), (902, 482), (864, 514)), fill=HOT)
    d.polygon(P((904, 526), (942, 548), (900, 570)), fill=HOT)
    d.polygon(P((856, 556), (884, 590), (848, 600)), fill=HOT)

    # The dart: body, sharp nose (tip just short of the crater apex), swept fins.
    y, h = 512, 27
    d.rectangle([180 * k, (y - h) * k, 586 * k, (y + h) * k], fill=WHITE)
    d.polygon(P((586, y - h), (700, y), (586, y + h)), fill=WHITE)
    d.polygon(P((180, y - h), (326, y - h), (226, y - 104), (196, y - 104)), fill=WHITE)
    d.polygon(P((180, y + h), (326, y + h), (226, y + 104), (196, y + 104)), fill=WHITE)
    return img.resize((S, S), Image.LANCZOS)


def banner(W=1920, H=1080):
    # Same look as the loading screen: drifting particles, big title, blue subtitle.
    img = Image.new("RGBA", (W, H), (14, 16, 22, 255))
    dots = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    dd = ImageDraw.Draw(dots)
    seed = 12345  # same generator and seed as runLoadingScreen()

    def rnd():
        nonlocal seed
        seed = (seed * 1664525 + 1013904223) % 2**32
        return (seed >> 8) / 16777216.0

    sc = W / 1600
    for _ in range(90):
        x, y = rnd(), rnd()
        rnd(); rnd()  # velocities (unused in a still image)
        r = (1.5 + 3.0 * rnd()) * sc * 1.4
        t = 0.5 + 0.5 * x
        dd.ellipse([x * W - r, y * H - r, x * W + r, y * H + r], fill=(int(60 + 120 * t), 110, int(230 - 120 * t), 110))
    img = Image.alpha_composite(img, dots)

    d = ImageDraw.Draw(img)
    title = ImageFont.truetype(f"{FONTS}/segoeuib.ttf", 170)
    sub = ImageFont.truetype(f"{FONTS}/seguisb.ttf", 46)
    foot = ImageFont.truetype(f"{FONTS}/segoeui.ttf", 24)
    ty = int(H * 0.33)
    d.text((W / 2, ty), "MiataPhySim", font=title, fill=(235, 240, 250), anchor="mt")
    d.text((W / 2, ty + 215), "impact & armour physics", font=sub, fill=(120, 165, 235), anchor="mt")
    bw, by = 504, int(H * 0.64)  # the loading bar, full
    d.rounded_rectangle([W / 2 - bw / 2, by, W / 2 + bw / 2, by + 10], radius=5, fill=(66, 133, 220))
    d.text((W / 2, H - 52), "github.com/miatson/miataphysim", font=foot, fill=(90, 98, 115), anchor="mt")
    return img


os.makedirs(OUT, exist_ok=True)
ic = icon()
assert ic.size == (1024, 1024) and ic.getpixel((0, 0))[3] == 0  # transparent outside the rounded tile
ic.save(os.path.join(OUT, "icon.png"))
ic.resize((256, 256), Image.LANCZOS).save(os.path.join(OUT, "icon.ico"),
                                          sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
banner().convert("RGB").save(os.path.join(OUT, "banner.png"))
print("wrote", os.path.abspath(OUT))
