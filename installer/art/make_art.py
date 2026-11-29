"""The installer's pictures, in the website's colours and typeface: the tall image of its first and last page
(wizard.png and wizard-<width>.png, one per display scale), the emblem at the top of the others (wizard-small.png) and the icon (icon.ico). They are
committed; run this (any Python with Pillow) only to change them."""
import random
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = Path(__file__).parent
NIGHT, STONE = (7, 7, 10), (29, 26, 21)
GOLD, GOLD_DEEP, EMBER, PARCHMENT = (242, 198, 90), (184, 134, 46), (255, 122, 47), (236, 224, 195)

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


# The setup's tall image is shown 164 x 314 at 100 % display scale and larger at higher scales; Inno Setup
# picks the file nearest the scale, so each is drawn at its own size and the name never gets shrunk.
WIZARD_SIZES = ((164, 314), (205, 392), (246, 471), (328, 628), (410, 785))
# The site's typeface (Nunito, SIL Open Font License: OFL-Nunito.txt), heavy and rounded, readable when small.
NUNITO = HERE / "Nunito.ttf"


def nunito(size, weight=b"Black"):
    font = ImageFont.truetype(str(NUNITO), size)
    font.set_variation_by_name(weight)
    return font


def wizard(width, height):
    u = width / 164  # layout in units of the 100 % image
    img = Image.new("RGBA", (width, height), NIGHT + (255,))
    d = ImageDraw.Draw(img)
    for y in range(height):  # stone at the top fading to night
        t = y / height
        d.line([(0, y), (width, y)], fill=tuple(int(STONE[i] * (1 - t) + NIGHT[i] * t) for i in range(3)))
    glow(img, (width // 2, int(height * 0.27)), width * 0.5, EMBER, 60)
    rng = random.Random(7)
    sparks = Image.new("RGBA", img.size, (0, 0, 0, 0))
    sd = ImageDraw.Draw(sparks)
    for _ in range(26):  # a few embers drifting up, kept off the name
        x, y, r = rng.uniform(0, width), rng.uniform(height * 0.08, height), rng.uniform(0.5, 1.2) * u
        if 0.46 * height < y < 0.8 * height:
            continue
        sd.ellipse([x - r, y - r, x + r, y + r], fill=EMBER + (int(rng.uniform(80, 200)),))
    img.alpha_composite(sparks.filter(ImageFilter.GaussianBlur(0.5 * u)))
    img.alpha_composite(sparks)

    mark = emblem(int(width * 0.56))
    img.alpha_composite(mark, ((width - mark.width) // 2, int(height * 0.27 - mark.height / 2)))

    # The name: a soft dark halo behind it so no glow or ember lowers its contrast.
    text = Image.new("RGBA", img.size, (0, 0, 0, 0))
    td = ImageDraw.Draw(text)
    def centred(s, y, size, colour, spacing=0.0):
        font = nunito(int(size * u))
        widths = [td.textlength(c, font=font) for c in s]
        x = (width - sum(widths) - spacing * u * (len(s) - 1)) / 2
        for c, w in zip(s, widths):
            td.text((x, y * u), c, font=font, fill=colour)
            x += w + spacing * u
    centred("QUEST TO", 160, 20, PARCHMENT, spacing=1.5)
    centred("SPEECH", 180, 36, GOLD, spacing=0.5)
    td.rounded_rectangle([42 * u, 228 * u, 122 * u, 230 * u], radius=u, fill=GOLD_DEEP)
    centred("VOICES", 236, 15, PARCHMENT, spacing=3)
    halo = Image.new("RGBA", img.size, (0, 0, 0, 0))
    halo.putalpha(text.getchannel("A").filter(ImageFilter.MaxFilter(3)).filter(ImageFilter.GaussianBlur(4 * u)))
    img.alpha_composite(Image.composite(Image.new("RGBA", img.size, NIGHT + (255,)), halo, halo.getchannel("A")))
    img.alpha_composite(text)
    # A thin gold frame, as the site's panels have.
    f = max(1, round(u))
    d = ImageDraw.Draw(img)
    d.rectangle([3 * u, 3 * u, width - 1 - 3 * u, height - 1 - 3 * u], outline=GOLD_DEEP, width=f)
    name = "wizard.png" if (width, height) == WIZARD_SIZES[0] else f"wizard-{width}.png"
    img.convert("RGB").save(HERE / name)
    return name


def small(size=138):
    img = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    mark = emblem(int(size * 0.94))
    img.alpha_composite(mark, ((size - mark.width) // 2, (size - mark.height) // 2))
    img.save(HERE / "wizard-small.png")


def icon():
    emblem(256).save(HERE / "icon.ico", sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])


if __name__ == "__main__":
    for w, h in WIZARD_SIZES:
        wizard(w, h)
    small()
    icon()
    print("wrote", ", ".join([p.name for p in sorted(HERE.glob("*.png"))] + ["icon.ico"]))
