"""Export the Street 16 meshes, metadata, textures and top-down icons with Blender 5.2.

Run it in Blender (blender --background --python Tools/export_roads.py). It writes FBX files,
PNG icons and textures, and Pieces.json (ports with their road width, clearance boxes, collision hull counts, bounds)
into Art/, which Tools/import_into_unreal.py reads.
"""

import json
import math
import random
import struct
import zlib
from pathlib import Path

try:
    import bpy
except ImportError:          # build_pieces() also runs outside Blender, for geometry checks
    bpy = None


ROOT = Path(__file__).resolve().parents[1]
DEST = ROOT / "Art"
PREFIX = "Street16"
WIDTH = 16.0               # due fondazioni: corsia da 14 m e bordi rialzati da 1 m
HALF_WIDTH = WIDTH / 2
CURB = 1.0
CURB_HEIGHT = 0.18
WIDE_HALF = 16.0           # Street 32: due corsie da 15 m e bordi da 1 m, 32 m in tutto
THICKNESS = 0.35
CURVE_RADIUS = 24.0        # raggio dell'asse delle curve (Street 32: 48 m su 32 m di larghezza)
ARM = 8.0                  # bracci degli incroci: una fondazione
FOUNDATION = 8.0
ASPHALT, SHOULDER, PAINT = range(3)
MATERIALS = ("Asphalt", "Shoulder", "Paint")
COLORS = ((0.046, 0.052, 0.056, 1), (0.25, 0.26, 0.25, 1), (0.68, 0.66, 0.59, 1))

# Prefabbricati con bordi rialzati: id, nome in gioco, lunghezza, curva, salita, incrocio, costo.
PARTS = (
    ("Straight16", "Straight 16 m", 16, 0, 0, "", 4),
    ("Straight32", "Straight 32 m", 32, 0, 0, "", 8),
    ("Curve45L", "Curve 45° Left", 0, -45, 0, "", 6),
    ("Curve45R", "Curve 45° Right", 0, 45, 0, "", 6),
    ("Curve90L", "Curve 90° Left", 0, -90, 0, "", 10),
    ("Curve90R", "Curve 90° Right", 0, 90, 0, "", 10),
    ("RampUp", "Ramp Up 4 m", 32, 0, 4, "", 10),
    ("RampDown", "Ramp Down 4 m", 32, 0, -4, "", 10),
    ("TJunction", "T Junction", 0, 0, 0, "T", 10),
    ("Crossroads", "Crossroads", 0, 0, 0, "X", 12),
)

# Adattatori tra Street 32 e Street 16. Allineamento visto percorrendo il pezzo dalla porta 0 alla porta 1:
# a sinistra Street 16 resta a filo del bordo sinistro di Street 32 (spostata di una fondazione, 8 m).
ALIGNMENTS = (("Centre", 0.0), ("Left", -1.0), ("Right", 1.0))
LENGTHS = (("Long", 32.0, 12), ("Short", 16.0, 8))


def adapters():
    for direction in ("Narrow", "Widen"):
        for size, length, cost in LENGTHS:
            for align, side in ALIGNMENTS:
                shift = side * (WIDE_HALF - HALF_WIDTH)
                if direction == "Narrow":   # Street 32 alla porta 0, Street 16 alla porta 1
                    start, end = (-WIDE_HALF, WIDE_HALF), (shift - HALF_WIDTH, shift + HALF_WIDTH)
                    label = f"32 to 16 {align} {size}"
                else:                       # Street 16 alla porta 0, Street 32 alla porta 1
                    start, end = (-HALF_WIDTH, HALF_WIDTH), (-shift - WIDE_HALF, -shift + WIDE_HALF)
                    label = f"16 to 32 {align} {size}"
                yield f"{direction}{align}{size}", label, length, start, end, cost


def cm(values):
    return [round(100 * value, 5) for value in values]


def port(position, yaw, width=WIDTH):
    """Road end: position on the driving surface, outward yaw and road width there (Street 32 ends are 32 m)."""
    return {"location": cm(position), "yaw": yaw, "width": round(100 * width, 5)}


def box(center, half_size, yaw=0):
    return {"center": cm(center), "half_size": cm(half_size), "yaw": yaw}


class Deck:
    def __init__(self, thickness=THICKNESS):
        self.thickness = thickness
        self.vertices = []
        self.faces = []
        self.slots = []
        self.hulls = []

    def face(self, points, slot):
        start = len(self.vertices)
        self.vertices.extend(points)
        self.faces.append(tuple(range(start, len(self.vertices))))
        self.slots.append(slot)

    def prism(self, face):
        self.hulls.append(
            list(face) + [(x, y, z - self.thickness) for x, y, z in face]
        )

    def slab_strip(self, span):
        """Collision prism and underside of one strip of the deck."""
        self.prism(span)
        self.face([(x, y, z - self.thickness) for x, y, z in reversed(span)], ASPHALT)

    def close_slab(self, outline):
        bottom = [(x, y, z - self.thickness) for x, y, z in outline]
        for index, point in enumerate(outline):
            previous = index - 1
            self.face([outline[previous], bottom[previous], bottom[index], point], ASPHALT)


def make_run(length, turn, rise, dense=False, thickness=THICKNESS):
    deck = Deck(thickness)
    angle = math.radians(turn)
    if angle:
        length = abs(angle) * CURVE_RADIUS

    def heading(distance):
        return angle * distance / length

    def frame(distance, lateral=0, dz=0):
        yaw = heading(distance)
        if angle:
            radius = math.copysign(CURVE_RADIUS, angle)
            x = radius * math.sin(yaw)
            y = radius * (1 - math.cos(yaw))
        else:
            x, y = distance, 0
        # La rampa cubica entra ed esce in piano.
        t = distance / length
        z = rise * t * t * (3 - 2 * t)
        return x - lateral * math.sin(yaw), y + lateral * math.cos(yaw), z + dz

    def strip(first, last, low, high, dz=0):
        return [
            frame(first, low, dz), frame(last, low, dz),
            frame(last, high, dz), frame(first, high, dz),
        ]

    inner = HALF_WIDTH - CURB
    count = math.ceil(length / (1.0 if turn or rise or dense else 8.0))
    stops = [length * i / count for i in range(count + 1)]
    for first, last in zip(stops, stops[1:]):
        deck.face(strip(first, last, -HALF_WIDTH, -inner), SHOULDER)
        deck.face(strip(first, last, -inner, inner), ASPHALT)
        deck.face(strip(first, last, inner, HALF_WIDTH), SHOULDER)
        deck.slab_strip(strip(first, last, -HALF_WIDTH, HALF_WIDTH))
    deck.close_slab(
        [frame(distance, -HALF_WIDTH) for distance in stops] +
        [frame(distance, HALF_WIDTH) for distance in reversed(stops)]
    )

    clearance = []
    clearance_count = math.ceil(length / 6.0)
    step = length / clearance_count
    width_at_inside = (CURVE_RADIUS - HALF_WIDTH) / CURVE_RADIUS if turn else 1.0
    for index in range(clearance_count):
        center = frame(step * (index + 0.5), 0, 0.18)
        clearance.append(box(center, (step * width_at_inside / 2 - 0.12, HALF_WIDTH - 0.15, 0.15),
                             math.degrees(heading(step * (index + 0.5)))))
    return deck, [port(frame(0), 180), port(frame(length), turn)], clearance


def make_junction(kind):
    """T junction (entry at -X, branches to -Y and +Y, closed at +X) or crossroads, 8 m arms."""
    h = HALF_WIDTH
    deck = Deck()
    hub_start, hub_end = ARM, ARM + 2 * h
    xs = [0, hub_start, hub_end - CURB, hub_end] + ([hub_end + ARM] if kind == "X" else [])
    ys = [-(h + ARM), -h, -(h - CURB), h - CURB, h, h + ARM]
    border = {}
    for x0, x1 in zip(xs, xs[1:]):
        for y0, y1 in zip(ys, ys[1:]):
            hub = hub_start <= x0 and x1 <= hub_end
            main = -h <= y0 and y1 <= h
            if not (hub or main):
                continue
            points = [(x0, y0, 0), (x1, y0, 0), (x1, y1, 0), (x0, y1, 0)]
            outer_arm = y0 >= h or y1 <= -h
            shoulder = (
                (not hub and (y1 <= -(h - CURB) or y0 >= h - CURB))
                or (outer_arm and (x1 <= hub_start + CURB or x0 >= hub_end - CURB))
                or (kind == "T" and x0 >= hub_end - CURB)
            )
            # Il bordo da 1 m sul lato ovest di ogni braccio segue il suo margine esposto.
            if outer_arm and x0 == hub_start and x1 == hub_end - CURB:
                deck.face([(x0, y0, 0), (x0 + CURB, y0, 0), (x0 + CURB, y1, 0), (x0, y1, 0)], SHOULDER)
                deck.face([(x0 + CURB, y0, 0), (x1, y0, 0), (x1, y1, 0), (x0 + CURB, y1, 0)], ASPHALT)
            else:
                deck.face(points, SHOULDER if shoulder else ASPHALT)
            deck.face([(x, y, -THICKNESS) for x, y, _ in reversed(points)], ASPHALT)
            deck.prism(points)
            for first, last in zip(points, points[1:] + points[:1]):
                if (last, first) in border:
                    del border[(last, first)]
                else:
                    border[(first, last)] = True
    for first, last in border:
        x1, y1, _ = first
        x2, y2, _ = last
        deck.face([first, (x1, y1, -THICKNESS), (x2, y2, -THICKNESS), last], ASPHALT)

    middle = ARM + h
    ports = [port((0, 0, 0), 180, 2 * h), port((middle, -(h + ARM), 0), -90, 2 * h),
             port((middle, h + ARM, 0), 90, 2 * h)]
    clearance = [box((hub_end / 2, 0, 0.18), (hub_end / 2 - 0.1, h - 0.15, 0.15)),
                 box((middle, -(h + ARM / 2), 0.18), (h - 0.15, ARM / 2 - 0.1, 0.15)),
                 box((middle, h + ARM / 2, 0.18), (h - 0.15, ARM / 2 - 0.1, 0.15))]
    if kind == "X":
        ports.append(port((hub_end + ARM, 0, 0), 0, 2 * h))
        clearance.append(box((hub_end + ARM / 2, 0, 0.18), (ARM / 2 - 0.1, h - 0.15, 0.15)))
    return deck, ports, clearance


def adapter_edges(start, end, length, x):
    """Left and right outer edges at x and their slopes dy/dx: smoothstep, parallel at both ends."""
    t = x / length
    s = t * t * (3 - 2 * t)
    ds = 6 * t * (1 - t) / length
    left = start[0] + (end[0] - start[0]) * s
    right = start[1] + (end[1] - start[1]) * s
    return left, right, (end[0] - start[0]) * ds, (end[1] - start[1]) * ds


def make_adapter(length, start, end):
    """Flat taper between a 32 m and a 16 m road end. The curbs stay 1 m wide across the slope."""
    deck = Deck()
    # Più stazioni dove il bordo si sposta di più: la pendenza massima della smoothstep è 1,5 × spostamento / lunghezza.
    # Così tra un tratto e l'altro il bordo piega di circa 3° al massimo (32 stazioni per il Long centrato, 96 per i
    # Short allineati a una corsia).
    shift = max(abs(end[0] - start[0]), abs(end[1] - start[1]))
    count = min(96, max(32, round(64 * 1.5 * shift / length)))
    stations = []
    for index in range(count + 1):
        x = length * index / count
        left, right, dl, dr = adapter_edges(start, end, length, x)
        nl, nr = math.hypot(1, dl), math.hypot(1, dr)
        stations.append((
            (x, left, 0), (x - dl * CURB / nl, left + CURB / nl, 0),
            (x + dr * CURB / nr, right - CURB / nr, 0), (x, right, 0),
        ))
    for a, b in zip(stations, stations[1:]):
        outer_l, inner_l, inner_r, outer_r = 0, 1, 2, 3
        deck.face([a[outer_l], b[outer_l], b[inner_l], a[inner_l]], SHOULDER)
        deck.face([a[inner_l], b[inner_l], b[inner_r], a[inner_r]], ASPHALT)
        deck.face([a[inner_r], b[inner_r], b[outer_r], a[outer_r]], SHOULDER)
        deck.slab_strip([a[outer_l], b[outer_l], b[outer_r], a[outer_r]])
    deck.close_slab([s[0] for s in stations] + [s[3] for s in reversed(stations)])

    # Un tratto della linea centrale di Street 32 a 4 m dall'estremità larga, come sui pezzi di Street 32.
    wide_at_start = start[1] - start[0] > end[1] - end[0]
    wide_center = (start[0] + start[1]) / 2 if wide_at_start else (end[0] + end[1]) / 2
    middle = 4.0 if wide_at_start else length - 4.0
    x0, x1, y0, y1 = middle - 1.65, middle + 1.65, wide_center - 0.15, wide_center + 0.15
    deck.face([(x0, y0, 0.009), (x1, y0, 0.009), (x1, y1, 0.009), (x0, y1, 0.009)], PAINT)

    clearance = []
    slices = math.ceil(length / 4.0)
    for index in range(slices):
        x0, x1 = length * index / slices, length * (index + 1) / slices
        e0, e1 = adapter_edges(start, end, length, x0), adapter_edges(start, end, length, x1)
        low, high = max(e0[0], e1[0]), min(e0[1], e1[1])   # bordi monotoni: la parte comune alle due sezioni
        clearance.append(box(((x0 + x1) / 2, (low + high) / 2, 0.18),
                             ((x1 - x0) / 2 - 0.12, (high - low) / 2 - 0.15, 0.15)))
    ports = [port((0, (start[0] + start[1]) / 2, 0), 180, start[1] - start[0]),
             port((length, (end[0] + end[1]) / 2, 0), 0, end[1] - end[0])]
    return deck, ports, clearance


def raise_shoulders(deck):
    edges = {}
    for index, slot in enumerate(deck.slots.copy()):
        if slot != SHOULDER:
            continue
        old = [deck.vertices[i] for i in deck.faces[index]]
        top = [(x, y, z + CURB_HEIGHT) for x, y, z in old]
        for i, point in zip(deck.faces[index], top):
            deck.vertices[i] = point
        deck.hulls.append(top + old)
        for i, first in enumerate(old):
            j = (i + 1) % len(old)
            last = old[j]
            key = tuple(sorted((tuple(round(v, 6) for v in first), tuple(round(v, 6) for v in last))))
            if key in edges:
                del edges[key]
            else:
                edges[key] = [first, last, top[j], top[i]]
    for face in edges.values():
        deck.face(face, SHOULDER)


def png(path, width, height, rows, color_type):
    def chunk(name, data):
        return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))

    header = struct.pack(">2I5B", width, height, 8, color_type, 0, 0, 0)
    data = b"".join(b"\0" + bytes(row) for row in rows)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
                     chunk(b"IDAT", zlib.compress(data, 9)) + chunk(b"IEND", b""))


def lerp(a, b, weight):
    return a + (b - a) * weight


def surface_textures():
    size = 256
    for name, base, spread, seed in (
        ("Shoulder", (134, 137, 133), 8, 33),
    ):
        rng = random.Random(seed)
        coarse = [[rng.uniform(-1, 1) for _ in range(16)] for _ in range(16)]
        rows = []
        for y in range(size):
            row = []
            cell_y, dy = divmod(y, 16)
            for x in range(size):
                cell_x, dx = divmod(x, 16)
                a = lerp(coarse[cell_y][cell_x], coarse[cell_y][(cell_x + 1) % 16], dx / 16)
                b = lerp(coarse[(cell_y + 1) % 16][cell_x], coarse[(cell_y + 1) % 16][(cell_x + 1) % 16], dx / 16)
                variation = (lerp(a, b, dy / 16) * 0.5 + rng.uniform(-0.65, 0.65)) * spread
                row.extend(round(value + variation) for value in base)
            rows.append(row)
        png(DEST / f"T_{PREFIX}_{name}.png", size, size, rows, 2)


def variant_textures():
    """The three asphalts of the flexible roads (same look as Street 32: Fine, Coarse, Light)."""
    size = 1024
    for name, base, grain, mottling, seed in (
        ("Fine", (45, 48, 51), 8, 4, 321),
        ("Coarse", (56, 58, 59), 18, 8, 322),
        ("Light", (89, 90, 86), 11, 6, 323),
    ):
        rng = random.Random(seed)
        grid = [[rng.uniform(-1, 1) for _ in range(32)] for _ in range(32)]
        rows = []
        for y in range(size):
            iy, dy = divmod(y, 32)
            row = bytearray()
            for x in range(size):
                ix, dx = divmod(x, 32)
                a = lerp(grid[iy][ix], grid[iy][(ix + 1) % 32], dx / 32)
                b = lerp(grid[(iy + 1) % 32][ix], grid[(iy + 1) % 32][(ix + 1) % 32], dx / 32)
                variation = lerp(a, b, dy / 32) * mottling + rng.gauss(0, grain / 3)
                row.extend(max(0, min(255, round(value + variation))) for value in base)
            rows.append(row)
        png(DEST / f"T_{PREFIX}_{name}.png", size, size, rows, 2)


def category_icon():
    """A single-lane road in perspective: two curbs, no centre line."""
    size = 128
    rows = []
    for y in range(size):
        row = bytearray()
        for x in range(size):
            covered = 0.0
            for dx in (0.25, 0.75):
                for dy in (0.25, 0.75):
                    u, v = abs(x + dx - 64), y + dy
                    edge = 14 + (v - 18) * 0.26
                    if 18 <= v <= 110:
                        if abs(u - edge) <= 4.0:
                            covered += 1
                        elif u < edge:
                            covered += 0.3
            row.extend((255, 255, 255, round(255 * covered / 4)))
        rows.append(row)
    png(DEST / f"I_{PREFIX}_Category.png", size, size, rows, 6)


def icon(deck, name):
    size = 128
    min_x, max_x = min(v[0] for v in deck.vertices), max(v[0] for v in deck.vertices)
    min_y, max_y = min(v[1] for v in deck.vertices), max(v[1] for v in deck.vertices)
    scale = 106 / max(max_x - min_x, max_y - min_y)
    colors = ((67, 74, 81, 255), (161, 168, 170, 255), (239, 230, 206, 255))
    rows = [bytearray(size * 4) for _ in range(size)]
    # Prima l'asfalto, poi bordi e vernice sopra: le facce si toccano solo sui lati.
    order = sorted(range(len(deck.faces)), key=lambda index: deck.slots[index] != ASPHALT)
    for index in order:
        points, slot = deck.faces[index], deck.slots[index]
        coords = [(deck.vertices[i][0], deck.vertices[i][1]) for i in points]
        signed = sum(ax * by - bx * ay for (ax, ay), (bx, by) in zip(coords, coords[1:] + coords[:1]))
        if signed <= 1e-8:
            continue
        pixels = [(64 + (y - (max_y + min_y) / 2) * scale,
                   64 - (x - (max_x + min_x) / 2) * scale) for x, y in coords]
        for y in range(max(0, math.floor(min(v[1] for v in pixels))), min(size, math.ceil(max(v[1] for v in pixels)))):
            for x in range(max(0, math.floor(min(v[0] for v in pixels))), min(size, math.ceil(max(v[0] for v in pixels)))):
                crosses = [(bx - ax) * (y + 0.5 - ay) - (by - ay) * (x + 0.5 - ax)
                           for (ax, ay), (bx, by) in zip(pixels, pixels[1:] + pixels[:1])]
                if all(value >= -1e-7 for value in crosses):
                    rows[y][4 * x:4 * x + 4] = bytes(colors[slot])
    png(DEST / f"I_{PREFIX}_{name}.png", size, size, rows, 6)


def create_mesh(name, vertices, faces):
    mesh = bpy.data.meshes.new(name)
    # La Y locale di Unreal punta a destra, quella di Blender a sinistra.
    mesh.from_pydata([(x, -y, z) for x, y, z in vertices], [], [tuple(reversed(f)) for f in faces])
    if mesh.validate():
        raise ValueError(f"{name}: invalid mesh topology")
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    obj.select_set(True)
    return obj


def export(name, deck):
    """Write SM_Street16_<name>.fbx with one material slot per surface actually used."""
    bpy.ops.object.select_all(action="DESELECT")
    mesh_name = f"SM_{PREFIX}_{name}"
    road = create_mesh(mesh_name, deck.vertices, deck.faces)
    bpy.context.view_layer.objects.active = road
    used = sorted(set(deck.slots))
    for slot in used:
        material = bpy.data.materials.get(MATERIALS[slot]) or bpy.data.materials.new(MATERIALS[slot])
        material.diffuse_color = COLORS[slot]
        road.data.materials.append(material)
    uv = road.data.uv_layers.new(name="UVMap")
    for polygon, slot in zip(road.data.polygons, deck.slots):
        polygon.material_index = used.index(slot)
        for loop_index in polygon.loop_indices:
            x, y, _ = road.data.vertices[road.data.loops[loop_index].vertex_index].co
            uv.uv[loop_index].vector = (x / 2, y / 2)
    for i, hull in enumerate(deck.hulls):
        create_mesh(f"UCX_{mesh_name}_{i:03d}", hull,
                    [(0, 1, 2, 3), (7, 6, 5, 4),
                     (0, 4, 5, 1), (1, 5, 6, 2), (2, 6, 7, 3), (3, 7, 4, 0)])
    bpy.ops.export_scene.fbx(
        filepath=str(DEST / f"{mesh_name}.fbx"), use_selection=True,
        object_types={"MESH"}, axis_forward="-Y", axis_up="Z",
        apply_unit_scale=True, mesh_smooth_type="FACE", add_leaf_bones=False,
        use_triangles=True, bake_anim=False,
    )
    for obj in list(bpy.context.selected_objects):
        bpy.data.objects.remove(obj, do_unlink=True)
    return [MATERIALS[slot] for slot in used]


def build_pieces():
    """All meshes of the mod: (id, label, cost, group, deck, ports, clearance)."""
    pieces = []
    for name, label, length, turn, rise, junction, cost in PARTS:
        deck, ports, clearance = make_junction(junction) if junction else make_run(length, turn, rise)
        pieces.append((name, label, cost, "curbed", deck, ports, clearance))
    for thickness in (1, 2, 4):
        deck, ports, clearance = make_run(16.0, 0, 0, dense=True, thickness=thickness)
        pieces.append((f"FlexSection{thickness}", "", 0, "section", deck, ports, clearance))
    for name, label, length, start, end, cost in adapters():
        deck, ports, clearance = make_adapter(length, start, end)
        pieces.append((name, label, cost, "adapter", deck, ports, clearance))
    for piece in pieces:
        raise_shoulders(piece[4])
    return pieces


def main():
    DEST.mkdir(exist_ok=True)
    category_icon()
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.context.scene.unit_settings.system = "METRIC"
    bpy.context.scene.unit_settings.scale_length = 1.0
    surface_textures()
    variant_textures()
    assets = []
    for name, label, cost, group, deck, ports, clearance in build_pieces():
        extents = list(zip(*deck.vertices))
        assert all(len(hull) == 8 for hull in deck.hulls)
        assert min(extents[0]) > -1e-8 and max(extents[0]) > 0
        materials = export(name, deck)
        icon(deck, name)
        assets.append({
            "id": name, "label": label, "cost": cost, "group": group, "ports": ports,
            "clearance": clearance, "collision_hulls": len(deck.hulls), "materials": materials,
            "bounds": [cm([min(axis) for axis in extents]), cm([max(axis) for axis in extents])],
        })
    (DEST / "Pieces.json").write_text(json.dumps(assets, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
