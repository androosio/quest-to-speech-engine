"""The installer's pictures, in the website's colours: the tall image of its first and last page
(wizard.png), the emblem at the top of the others (wizard-small.png) and the icon (icon.ico). They are
committed; run this (any Python with Pillow) only to change them."""
import random
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = Path(__file__).parent
NIGHT, STONE = (7, 7, 10), (29, 26, 21)
GOLD, GOLD_DEEP, EMBER, PARCHMENT = (242, 198, 90), (184, 134, 46), (255, 122, 47), (236, 224, 195)
# A bold serif: Georgia on Windows, else one Linux has.
FONTS = ("C:/Windows/Fonts/georgiab.ttf", "/usr/share/fonts/noto/NotoSerifDisplay-Bold.ttf",
         "/usr/share/fonts/TTF/DejaVuSerif-Bold.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSerif-Bold.ttf")
FONT = next((f for f in FONTS if Path(f).exists()), None)
if FONT is None:
    raise SystemExit(f"none of these fonts is installed: {', '.join(FONTS)}")


def bubble(k, inset=0.0):
    """A speech bubble in the emblem's 40-unit square (scaled by k), its tail at the lower left:
    the body's box and corner radius, and the tail's triangle, each shrunk by inset."""
    i = inset
    body = [(4 + i) * k, (5 + i) * k, (36 - i) * k, (29 - i) * k]
    tail = [((10 + i) * k, (27 - i) * k), ((9 + i * 0.6) * k, (37 - i * 1.6) * k), ((20 - i * 1.4) * k, (27 - i) * k)]
    return body, (8 - i) * k, tail


def emblem(size, line=None):
    """The emblem: a speech bubble holding a quest giver's "!", gold, on transparency (drawn 4x, shrunk)."""
    s = size * 4
    img = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    k = s / 40
    w = (line or max(4, s // 18)) / k  # the outline's width, in emblem units
    for colour, inset in ((GOLD, 0.0), ((20, 18, 15), w)):
        body, radius, tail = bubble(k, inset)
        d.rounded_rectangle(body, radius=radius, fill=colour + (255,))
        d.polygon(tail, fill=colour + (255,))
    # The "!": a bar narrowing downwards, and its dot.
    d.polygon([(17.5 * k, 9 * k), (22.5 * k, 9 * k), (21.3 * k, 19 * k), (18.7 * k, 19 * k)], fill=GOLD)
    d.ellipse([17.8 * k, 20.6 * k, 22.2 * k, 25 * k], fill=GOLD)
    return img.resize((size, size), Image.LANCZOS)


def glow(base, center, radius, colour, strength):
    layer = Image.new("RGBA", base.size, (0, 0, 0, 0))
    ImageDraw.Draw(layer).ellipse([center[0] - radius, center[1] - radius, center[0] + radius, center[1] + radius],
                                  fill=colour + (strength,))
    base.alpha_composite(layer.filter(ImageFilter.GaussianBlur(radius / 2)))


def wizard(width=410, height=785):
    img = Image.new("RGBA", (width, height), NIGHT + (255,))
    d = ImageDraw.Draw(img)
    for y in range(height):  # stone at the top fading to night
        t = y / height
        d.line([(0, y), (width, y)], fill=tuple(int(STONE[i] * (1 - t) + NIGHT[i] * t) for i in range(3)))
    glow(img, (width // 2, int(height * 0.3)), width * 0.55, EMBER, 70)
    rng = random.Random(7)
    sparks = Image.new("RGBA", img.size, (0, 0, 0, 0))
    sd = ImageDraw.Draw(sparks)
    for _ in range(46):  # embers drifting up
        x, y, r = rng.uniform(0, width), rng.uniform(height * 0.25, height), rng.uniform(1.2, 3.2)
        if 0.12 * width < x < 0.88 * width and 0.5 * height < y < 0.77 * height:
            continue  # not over the name
        sd.ellipse([x - r, y - r, x + r, y + r], fill=EMBER + (int(rng.uniform(90, 230)),))
    img.alpha_composite(sparks.filter(ImageFilter.GaussianBlur(1.2)))
    img.alpha_composite(sparks)

    mark = emblem(int(width * 0.52))
    img.alpha_composite(mark, ((width - mark.width) // 2, int(height * 0.3 - mark.height / 2)))

    d = ImageDraw.Draw(img)
    def centred(text, y, size, colour, spacing=0):
        font = ImageFont.truetype(FONT, size)
        widths = [d.textlength(c, font=font) for c in text]
        x = (width - sum(widths) - spacing * (len(text) - 1)) / 2
        for c, w in zip(text, widths):
            d.text((x, y), c, font=font, fill=colour)
            x += w + spacing
    centred("QUEST TO", int(height * 0.525), int(width * 0.085), PARCHMENT, spacing=width * 0.02)
    centred("SPEECH", int(height * 0.585), int(width * 0.145), GOLD, spacing=width * 0.012)
    y = int(height * 0.7)
    d.line([(width * 0.22, y), (width * 0.78, y)], fill=GOLD_DEEP, width=2)
    centred("VOICEPACK", y + int(height * 0.02), int(width * 0.06), PARCHMENT, spacing=width * 0.02)
    # A thin gold frame, as the site's panels have.
    d.rectangle([6, 6, width - 7, height - 7], outline=GOLD_DEEP + (160,), width=2)
    img.convert("RGB").save(HERE / "wizard.png")


def small(size=138):
    img = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    mark = emblem(int(size * 0.94))
    img.alpha_composite(mark, ((size - mark.width) // 2, (size - mark.height) // 2))
    img.save(HERE / "wizard-small.png")


def icon():
    emblem(256).save(HERE / "icon.ico", sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])


if __name__ == "__main__":
    wizard()
    small()
    icon()
    print("wrote", ", ".join([p.name for p in sorted(HERE.glob("*.png"))] + ["icon.ico"]), "with", FONT)
