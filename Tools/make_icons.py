"""Draw the build-menu icons of the Street 16 flexible road variants (Python 3 + Pillow).

One icon per asphalt and accessory combination: the deck is textured with the asphalt it uses,
the game's street lights stand on alternate curbs with the arm over the lane (from 0.1.1) and piers carry
the deck down to a plinth. Run it from any folder:
    python Tools/make_icons.py
"""

from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter, ImageStat

ART = Path(__file__).resolve().parents[1] / "Art"
SUPER = 4                      # disegno a 512 px, poi riduzione a 128 px
SIZE = 128 * SUPER
MARGIN = 6 * SUPER

# Tono a schermo e contrasto della grana: nella texture le differenze sono di pochi livelli, nell'icona
# devono vedersi a 128 px. Le proporzioni restano: fine scuro e liscio, granulare con grana, chiaro chiaro.
ASPHALTS = {
    "Fine": (74, 2.0),
    "Coarse": (90, 4.5),
    "Light": (132, 2.5),
}
CONCRETE = (150, 154, 150)
CURB = (214, 216, 210)
METAL = (92, 98, 104)
LAMP = (255, 214, 120)

LENGTH, WIDTH = 36.0, 9.0      # unità dell'icona, non metri (Street 32: 36 × 16, qui una corsia sola)
DECK = 2.0
CURB_WIDTH, CURB_HEIGHT = 1.1, 0.5
PIER_HEIGHT = 11.0
LAMP_HEIGHT = 6.5                           # lampione del gioco (Street Light): 10,86 m su 16 m di larghezza
LAMP_ARM = WIDTH / 2 - CURB_WIDTH / 2       # il braccio da 7 m arriva sopra l'asse della corsia
LAMP_BACK = 1.1                             # dietro al palo sporge 2 m


def shade(color, factor):
    return tuple(max(0, min(255, round(c * factor))) for c in color[:3]) + (255,)


class Scene:
    """Proiezione isometrica: x lungo la strada, y di traverso, z in alto; si vede da +x, +y, +z."""

    def __init__(self):
        self.items = []      # (profondità, tipo, dati)

    def box(self, x0, x1, y0, y1, z0, z1, color):
        self.items.append(((x1 + y1) + 0.01 * z0, "box", (x0, x1, y0, y1, z0, z1, color)))

    def deck(self, z0, texture):
        self.items.append((-1e9 + 1, "deck", (z0, texture)))

    def glow(self, x, y, z):
        self.items.append((1e9, "glow", (x, y, z)))

    def points(self):
        for _, kind, data in self.items:
            if kind == "box":
                x0, x1, y0, y1, z0, z1, _ = data
                yield from ((x, y, z) for x in (x0, x1) for y in (y0, y1) for z in (z0, z1))
            elif kind == "deck":
                z0, _ = data
                yield from ((x, y, z) for x in (-LENGTH / 2, LENGTH / 2) for y in (-WIDTH / 2, WIDTH / 2)
                            for z in (z0 - DECK, z0 + CURB_HEIGHT))
            else:
                x, y, z = data
                yield from ((x, y, z + 1.6), (x, y, z - 1.6))

    def render(self, size=128):
        raw = [(x - y) * 0.866 for x, y, z in self.points()], [(x + y) * 0.5 - z for x, y, z in self.points()]
        scale = (SIZE - 2 * MARGIN) / max(max(raw[0]) - min(raw[0]), max(raw[1]) - min(raw[1]))
        ox = SIZE / 2 - (max(raw[0]) + min(raw[0])) / 2 * scale
        oy = SIZE / 2 - (max(raw[1]) + min(raw[1])) / 2 * scale

        def project(x, y, z):
            return (ox + (x - y) * 0.866 * scale, oy + ((x + y) * 0.5 - z) * scale)

        image = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
        draw = ImageDraw.Draw(image)

        def box(x0, x1, y0, y1, z0, z1, color):
            front = [project(x0, y1, z0), project(x1, y1, z0), project(x1, y1, z1), project(x0, y1, z1)]
            side = [project(x1, y0, z0), project(x1, y1, z0), project(x1, y1, z1), project(x1, y0, z1)]
            top = [project(x0, y0, z1), project(x1, y0, z1), project(x1, y1, z1), project(x0, y1, z1)]
            draw.polygon(front, fill=shade(color, 0.78))
            draw.polygon(side, fill=shade(color, 0.6))
            draw.polygon(top, fill=shade(color, 1.0))

        # I piloni sotto la soletta vanno disegnati prima, la soletta li copre in alto.
        decks = [data for _, kind, data in self.items if kind == "deck"]
        deck_z = decks[0][0] if decks else 0.0
        ordered = sorted(self.items, key=lambda item: item[0])
        below = [item for item in ordered if item[1] == "box" and item[2][5] <= deck_z - DECK + 1e-6]
        above = [item for item in ordered if item[1] == "box" and item not in below]
        for _, _, data in below:
            box(*data)
        for z0, texture in decks:
            half_l, half_w = LENGTH / 2, WIDTH / 2
            box(-half_l, half_l, -half_w, half_w, z0 - DECK, z0, CONCRETE)
            top = [project(-half_l, -half_w, z0), project(half_l, -half_w, z0),
                   project(half_l, half_w, z0), project(-half_l, half_w, z0)]
            mask = Image.new("L", (SIZE, SIZE), 0)
            ImageDraw.Draw(mask).polygon(top, fill=255)
            image.paste(texture, (0, 0), mask)
            for side in (-1, 1):
                inner = side * (half_w - CURB_WIDTH)
                box(-half_l, half_l, min(inner, side * half_w), max(inner, side * half_w),
                    z0, z0 + CURB_HEIGHT, CURB)
        for _, _, data in above:
            box(*data)
        glows = [data for _, kind, data in self.items if kind == "glow"]
        if glows:
            light = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
            light_draw = ImageDraw.Draw(light)
            for x, y, z in glows:
                cx, cy = project(x, y, z - 0.4)
                radius = 3.0 * scale
                light_draw.ellipse((cx - radius, cy - radius * 0.7, cx + radius, cy + radius * 0.7),
                                   fill=LAMP + (190,))
            image = Image.alpha_composite(image, light.filter(ImageFilter.GaussianBlur(1.4 * scale)))
            draw = ImageDraw.Draw(image)
            for x, y, z in glows:
                cx, cy = project(x, y, z - 0.25)
                radius = 0.8 * scale
                draw.ellipse((cx - radius, cy - radius * 0.6, cx + radius, cy + radius * 0.6), fill=LAMP + (255,))
        return image.resize((size, size), Image.Resampling.LANCZOS)


def asphalt_texture(name):
    target, contrast = ASPHALTS[name]
    source = Image.open(ART / f"T_Street16_{name}.png").convert("L")
    mean = ImageStat.Stat(source).mean[0]
    # Un quadrato della texture ingrandito quanto basta perché la grana resti visibile dopo la riduzione.
    tile = source.crop((0, 0, 256, 256)).resize((SIZE, SIZE), Image.Resampling.NEAREST)
    tinted = tile.point(lambda v: max(0, min(255, round(target + (v - mean) * contrast))))
    blue = tinted.point(lambda v: min(255, v + 6))
    return Image.merge("RGBA", (tinted, tinted, blue, Image.new("L", (SIZE, SIZE), 255)))


def variant_icon(asphalt, lamps, piers, size=128):
    scene = Scene()
    top = PIER_HEIGHT if piers else 0.0
    scene.deck(top, asphalt_texture(asphalt))
    if piers:
        bottom = top - DECK
        for x in (-LENGTH * 0.3, LENGTH * 0.3):
            scene.box(x - 1.0, x + 1.0, -WIDTH * 0.42, WIDTH * 0.42, bottom - 1.0, bottom, CONCRETE)
            for y in (-WIDTH * 0.25, WIDTH * 0.25):
                scene.box(x - 1.6, x + 1.6, y - 1.6, y + 1.6, 0.0, 0.7, CONCRETE)
                scene.box(x - 0.9, x + 0.9, y - 0.9, y + 0.9, 0.7, bottom - 1.0, shade(CONCRETE, 0.92))
    if lamps:
        # Un lampione per punto, alternato sui due bordi, come AStreet16Flexible dalla 0.1.1.
        for index, x in enumerate((-LENGTH * 0.25, LENGTH * 0.25)):
            side = 1 if index % 2 == 0 else -1
            y = side * (WIDTH / 2 - CURB_WIDTH / 2)
            base = top + CURB_HEIGHT
            scene.box(x - 0.35, x + 0.35, y - 0.35, y + 0.35, base, base + LAMP_HEIGHT, METAL)
            arm_end = y - side * LAMP_ARM
            back = y + side * LAMP_BACK
            scene.box(x - 0.2, x + 0.2, min(back, arm_end), max(back, arm_end),
                      base + LAMP_HEIGHT - 0.3, base + LAMP_HEIGHT, METAL)
            scene.box(x - 0.5, x + 0.5, arm_end - 0.7, arm_end + 0.7,
                      base + LAMP_HEIGHT - 0.55, base + LAMP_HEIGHT - 0.1, shade(METAL, 0.8))
            scene.glow(x, arm_end, base + LAMP_HEIGHT - 0.55)
    return scene.render(size)


# Nome dell'asset (come FLEXIBLE_VARIANTS in import_into_unreal.py), asfalto, lampioni, piloni.
VARIANTS = (
    ("FineRoad", "Fine", False, False),
    ("FineRoadLamps", "Fine", True, False),
    ("FineRoadPillars", "Fine", False, True),
    ("FineLampsPillars", "Fine", True, True),
    ("CoarseRoad", "Coarse", False, False),
    ("CoarseRoadLamps", "Coarse", True, False),
    ("CoarseRoadPillars", "Coarse", False, True),
    ("CoarseLampsPillars", "Coarse", True, True),
    ("LightRoad", "Light", False, False),
    ("LightRoadLamps", "Light", True, False),
    ("LightRoadPillars", "Light", False, True),
    ("LightLampsPillars", "Light", True, True),
)


def main():
    for part, asphalt, lamps, piers in VARIANTS:
        variant_icon(asphalt, lamps, piers).save(ART / f"I_Street16_{part}.png")
    print(f"{len(VARIANTS)} icone scritte in {ART}")


if __name__ == "__main__":
    main()
