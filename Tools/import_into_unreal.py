"""Generate the cooked-build inputs of Street 16 in the SML starter project using Unreal Python."""

import json
from pathlib import Path

import unreal


ROOT = Path(__file__).resolve().parents[1]
ART = ROOT / "Art"
MOUNT = "/Street16"
PREFIX = "Street16"
ASSETS = unreal.EditorAssetLibrary
BLUEPRINTS = unreal.BlueprintEditorLibrary
TOOLS = unreal.AssetToolsHelpers.get_asset_tools()


def required(value, message):
    if value is None or value is False:
        raise RuntimeError(message)
    return value


def set_props(obj, **properties):
    for prop, value in properties.items():
        try:
            obj.set_editor_property(prop, value)
        except Exception as original:
            # Le proprietà native di FactoryGame possono avere il nome originale (mDisplayName...).
            if not prop.startswith("m_") or "Failed to find property" not in str(original):
                raise
            native_name = "m" + "".join(word[:1].upper() + word[1:] for word in prop[2:].split("_"))
            try:
                obj.set_editor_property(native_name, value)
            except Exception:
                raise original


def get_blueprint(path, parent):
    asset = ASSETS.load_asset(path) if ASSETS.does_asset_exist(path) else (
        BLUEPRINTS.create_blueprint_asset_with_parent(path, parent)
    )
    required(asset, f"Blueprint non creato: {path}")
    cls = required(BLUEPRINTS.generated_class(asset), f"Classe assente: {path}")
    return asset, cls, unreal.get_default_object(cls)


def write_blueprint(path, parent, **values):
    asset, cls, defaults = get_blueprint(path, parent)
    set_props(defaults, **values)
    required(ASSETS.save_loaded_asset(asset, only_if_is_dirty=False), f"Salvataggio fallito: {path}")
    return cls


def import_file(filename, folder, options=None, refresh=False):
    """Importa un file; se l'asset esiste lo riusa, oppure lo sovrascrive con refresh=True."""
    path = f"{folder}/{filename.stem}"
    if ASSETS.does_asset_exist(path) and not refresh:
        return required(ASSETS.load_asset(path), f"Risorsa non caricata: {path}")
    task = unreal.AssetImportTask()
    set_props(task, filename=str(filename), destination_path=folder, replace_existing=True,
              destination_name=filename.stem, automated=True, save=True)
    if options:
        set_props(task, factory=unreal.FbxFactory(), options=options)
    TOOLS.import_asset_tasks([task])
    return required(ASSETS.load_asset(path), f"Importazione fallita: {filename.name}")


def make_surface(name, roughness, texture=None):
    folder = f"{MOUNT}/Materials"
    path = f"{folder}/M_{PREFIX}_{name}"
    if ASSETS.does_asset_exist(path):
        material = required(ASSETS.load_asset(path), path)
        if not material.get_editor_property("used_with_spline_meshes"):
            material.set_editor_property("used_with_spline_meshes", True)
            unreal.MaterialEditingLibrary.recompile_material(material)
            required(ASSETS.save_loaded_asset(material, only_if_is_dirty=False), path)
        return material
    material = required(TOOLS.create_asset(f"M_{PREFIX}_{name}", folder,
                                          unreal.Material, unreal.MaterialFactoryNew()), path)
    material.set_editor_property("used_with_spline_meshes", True)
    nodes = unreal.MaterialEditingLibrary
    if texture:
        color = nodes.create_material_expression(material, unreal.MaterialExpressionTextureSample, -420, -100)
        color.set_editor_property("texture", texture)
    else:
        color = nodes.create_material_expression(material, unreal.MaterialExpressionConstant3Vector, -420, -100)
        color.set_editor_property("constant", unreal.LinearColor(0.68, 0.66, 0.59, 1))
    rough = nodes.create_material_expression(material, unreal.MaterialExpressionConstant, -420, 160)
    rough.set_editor_property("r", roughness)
    required(nodes.connect_material_property(color, "", unreal.MaterialProperty.MP_BASE_COLOR), path)
    required(nodes.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS), path)
    nodes.recompile_material(material)
    required(ASSETS.save_loaded_asset(material, only_if_is_dirty=False), path)
    return material


def import_mesh(row, surfaces):
    name = f"SM_{PREFIX}_{row['id']}"
    option = unreal.FbxImportUI()
    set_props(option, automated_import_should_detect_type=False,
              mesh_type_to_import=unreal.FBXImportType.FBXIT_STATIC_MESH,
              import_mesh=True, import_as_skeletal=False, import_materials=False, import_textures=False,
              reset_to_fbx_on_material_conflict=True)
    mesh_options = option.get_editor_property("static_mesh_import_data")
    set_props(mesh_options, auto_generate_collision=False, one_convex_hull_per_ucx=True,
              combine_meshes=False, generate_lightmap_u_vs=False, reorder_material_to_fbx_order=True,
              convert_scene=True, convert_scene_unit=True, force_front_x_axis=False)
    # Sempre reimportata: la geometria segue l'FBX di Art/.
    mesh = import_file(ART / f"{name}.fbx", f"{MOUNT}/Meshes", option, refresh=True)
    bounds = mesh.get_bounding_box()
    measured = [(bounds.min.x, bounds.min.y, bounds.min.z), (bounds.max.x, bounds.max.y, bounds.max.z)]
    if any(abs(a - b) > 2.0 for actual, expected in zip(measured, row["bounds"]) for a, b in zip(actual, expected)):
        raise RuntimeError(f"{name}: misure importate {measured}, attese {row['bounds']} in cm.")
    mesh_tools = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
    hull_count = mesh_tools.get_convex_collision_count(mesh)
    if hull_count != row["collision_hulls"]:
        raise RuntimeError(f"{name}: {hull_count} gusci di collisione importati, attesi {row['collision_hulls']}.")
    for slot in row["materials"]:
        index = mesh.get_material_index(slot)
        if index < 0:
            raise RuntimeError(f"{name}: manca il materiale {slot}.")
        mesh.set_material(index, surfaces[slot])
    required(ASSETS.save_loaded_asset(mesh, only_if_is_dirty=False), name)
    return mesh


def native(name):
    path = f"/Script/{PREFIX}.{name}"
    return required(unreal.load_class(None, path), f"Classe nativa non compilata: {path}")


def vanilla(path):
    return required(ASSETS.load_blueprint_class(f"/Game/FactoryGame/{path}"), f"Risorsa del gioco assente: {path}")


def item(cls, amount):
    entry = unreal.ItemAmount()
    set_props(entry, item_class=cls, amount=amount)
    return entry


def port(spec):
    return unreal.Transform(location=unreal.Vector(*spec["location"]), rotation=unreal.Rotator(yaw=spec["yaw"]))


def clearance(spec):
    shape = unreal.Street16Clearance()
    set_props(shape, center=unreal.Vector(*spec["center"]), half_size=unreal.Vector(*spec["half_size"]), yaw=spec["yaw"])
    return shape


# Tutti i testi visibili in gioco sono in inglese.
CURBED_DESCRIPTIONS = {
    "Straight16": "One-lane straight, 16 × 16 m. Handy for short links or to fill a two-foundation gap.",
    "Straight32": "One-lane straight, 32 m long and 16 m wide. Use it to extend a road in four-foundation modules.",
    "Curve45L": "One-lane 45° left turn with a 24 m centre radius. Joins a straight to a diagonal route.",
    "Curve45R": "One-lane 45° right turn with a 24 m centre radius. Joins a straight to a diagonal route.",
    "Curve90L": "One-lane 90° left turn with a 24 m centre radius. Joins two perpendicular roads.",
    "Curve90R": "One-lane 90° right turn with a 24 m centre radius. Joins two perpendicular roads.",
    "RampUp": "Climbs 4 m over 32 m. Both ends are level, so it joins the road on both floors.",
    "RampDown": "Descends 4 m over 32 m. Both ends are level, so it joins the road on both floors.",
    "TJunction": "Three-way junction. Joins a side road to the middle of the main road; pick the end with the mouse wheel.",
    "Crossroads": "Four-way junction. Joins two perpendicular roads, with traffic in both directions.",
}
CURB_NOTE = " 14 m lane with 1 m curbs raised 18 cm."

ALIGN_DETAILS = {
    "Centre": "centred on the road",
    "Left": "along the left lane of Street 32: the left curb runs straight on and the road shifts one foundation (8 m)",
    "Right": "along the right lane of Street 32: the right curb runs straight on and the road shifts one foundation (8 m)",
}


def adapter_description(part):
    narrow = part.startswith("Narrow")
    align = next(name for name in ALIGN_DETAILS if name in part)
    length = 32 if part.endswith("Long") else 16
    if narrow:
        text = (f"Narrows two-lane Street 32 (32 m wide) to one-lane Street 16 over {length} m, "
                f"{ALIGN_DETAILS[align]}.")
    else:
        text = (f"Widens one-lane Street 16 to two-lane Street 32 (32 m wide) over {length} m, "
                f"{ALIGN_DETAILS[align]}.")
    # Si agganciano solo estremità della stessa larghezza; i pezzi di Street 32 non si agganciano a Street 16.
    return text + (" The wide end snaps to Street 32 road ends, the narrow end to Street 16 ones. "
                   "Street 32 pieces do not snap to Street 16 pieces, so lay the Street 32 road first. "
                   "Street 32 is a separate mod.")


ASPHALT_DETAILS = {
    "Fine": "Dark, fine-grained asphalt with an even surface.",
    "Coarse": "Dark grey asphalt with a coarser grain.",
    "Light": "Light grey asphalt that stands out next to the dark ones.",
}
LAMP_DETAILS = ("The game's street lights on alternate curbs, one every 48 m or less, with the arm over the lane. "
                "They light up at night.")
PIER_DETAILS = ("Pillars under the road every 40 m or less. The columns reach down to the ground, "
                "up to 600 m, and stand on a plinth.")

# 12 varianti flessibili: tre asfalti per quattro allestimenti.
# Asset, nome in gioco (al massimo 22 caratteri, due righe nel menu), asfalto, lampioni, piloni, costo in calcestruzzo.
FLEXIBLE_VARIANTS = (
    ("FineRoad", "Fine Road", "Fine", False, False, 4),
    ("FineRoadLamps", "Fine Road + Lamps", "Fine", True, False, 6),
    ("FineRoadPillars", "Fine Road + Pillars", "Fine", False, True, 8),
    ("FineLampsPillars", "Fine Lamps + Pillars", "Fine", True, True, 10),
    ("CoarseRoad", "Coarse Road", "Coarse", False, False, 4),
    ("CoarseRoadLamps", "Coarse Road + Lamps", "Coarse", True, False, 6),
    ("CoarseRoadPillars", "Coarse Road + Pillars", "Coarse", False, True, 8),
    ("CoarseLampsPillars", "Coarse Lamps + Pillars", "Coarse", True, True, 10),
    ("LightRoad", "Light Road", "Light", False, False, 4),
    ("LightRoadLamps", "Light Road + Lamps", "Light", True, False, 6),
    ("LightRoadPillars", "Light Road + Pillars", "Light", False, True, 8),
    ("LightLampsPillars", "Light Lamps + Pillars", "Light", True, True, 10),
)


def main():
    pieces = json.loads((ART / "Pieces.json").read_text(encoding="utf-8"))
    segment_base, descriptor_base, recipe_base, schematic_base, module_base = (
        native(f"{PREFIX}{name}") for name in ("Segment", "Descriptor", "Recipe", "Schematic", "WorldModule")
    )
    cement = vanilla("Resource/Parts/Cement/Desc_Cement")
    flexible_base = native(f"{PREFIX}Flexible")
    build_gun = vanilla("Equipment/BuildGun/BP_BuildGun")
    icon_size = unreal.DeprecateSlateVector2D()
    set_props(icon_size, x=128, y=128)
    category_icon = import_file(ART / f"I_{PREFIX}_Category.png", f"{MOUNT}/Icons", refresh=True)
    category_brush = unreal.SlateBrush(resource_object=category_icon, draw_as=unreal.SlateBrushDrawType.IMAGE,
                                       image_size=icon_size)
    category = write_blueprint(f"{MOUNT}/Build/BC_{PREFIX}", unreal.FGBuildCategory,
                               m_display_name="Street 16", m_menu_priority=951.0, m_category_icon=category_brush)
    asphalt_types = {
        name: make_surface(name, roughness, import_file(ART / f"T_{PREFIX}_{name}.png", f"{MOUNT}/Textures", refresh=True))
        for name, roughness in (("Fine", 0.86), ("Coarse", 0.93), ("Light", 0.84))
    }
    surfaces = {
        "Asphalt": asphalt_types["Fine"],
        "Shoulder": make_surface("Shoulder", 0.78, import_file(ART / f"T_{PREFIX}_Shoulder.png", f"{MOUNT}/Textures",
                                                               refresh=True)),
        "Paint": make_surface("Paint", 0.71),
    }
    groups = {
        "curbed": write_blueprint(f"{MOUNT}/Build/SC_CurbedRoads", unreal.FGBuildSubCategory,
                                  m_display_name="Curbed Roads", m_menu_priority=0.0),
        "flexible": write_blueprint(f"{MOUNT}/Build/SC_FlexibleRoads", unreal.FGBuildSubCategory,
                                    m_display_name="Flexible Roads", m_menu_priority=10.0),
        "adapter": write_blueprint(f"{MOUNT}/Build/SC_Adapters", unreal.FGBuildSubCategory,
                                   m_display_name="Street 32 Adapters", m_menu_priority=20.0),
    }

    def add_piece(part, label, cost, base, group, icon, description, **geometry):
        location = f"{MOUNT}/Build/{part}"
        segment = write_blueprint(f"{location}/Build_{PREFIX}_{part}", base, **geometry,
                                  m_display_name=label, m_description=description)
        descriptor = write_blueprint(f"{location}/Desc_{PREFIX}_{part}", descriptor_base, m_buildable_class=segment,
                                     m_category=category, m_sub_categories=[group], m_small_icon=icon,
                                     m_persistent_big_icon=icon, m_menu_priority=float(len(recipes)))
        recipes.append(write_blueprint(f"{location}/Recipe_{PREFIX}_{part}", recipe_base,
                                       m_product=[item(descriptor, 1)], m_ingredients=[item(cement, cost)],
                                       m_produced_in=[build_gun]))

    recipes = []
    title_icon = None
    section_meshes = {}
    for row in pieces:
        part = row["id"]
        mesh = import_mesh(row, surfaces)
        icon = import_file(ART / f"I_{PREFIX}_{part}.png", f"{MOUNT}/Icons", refresh=True)
        if part == "Straight32":
            title_icon = icon
        if row["group"] == "section":
            section_meshes[part] = mesh
            continue
        if row["group"] == "curbed":
            description = CURBED_DESCRIPTIONS[part] + CURB_NOTE
        else:
            description = adapter_description(part)
        add_piece(part, row["label"], row["cost"], segment_base, groups[row["group"]], icon, description,
                  road_mesh=mesh, ports=[port(spec) for spec in row["ports"]],
                  port_widths=[float(spec["width"]) for spec in row["ports"]],
                  deck_clearance=[clearance(spec) for spec in row["clearance"]])

    modes = [
        write_blueprint(f"{MOUNT}/Build/BM_Thickness{depth}", unreal.FGHologramBuildModeDescriptor,
                        m_display_name=f"Thickness {depth} m")
        for depth in (1, 2, 4)
    ]
    variant_hologram = write_blueprint(f"{MOUNT}/Build/Holo_{PREFIX}_Flexible", native(f"{PREFIX}FlexibleHologram"),
                                       m_default_build_mode=modes[0])
    furniture_mesh = required(ASSETS.load_asset("/Engine/BasicShapes/Cube"), "Mesh arredi assente")
    # Lampioni: dalla 0.1.1 la mesh del lampione del gioco (Street Light), come Street Rail 0.2.1. Nel progetto
    # starter è un cubo segnaposto; in partita è il lampione vero, misurato dal codice con i suoi limiti.
    street_light = required(unreal.load_asset("/Game/FactoryGame/Buildable/Factory/StreetLight/Mesh/StreetLight_static"),
                            "Risorsa del gioco assente: StreetLight_static")
    for part, label, style, lamps, piers, cost in FLEXIBLE_VARIANTS:
        details = [ASPHALT_DETAILS[style]] + [LAMP_DETAILS] * lamps + [PIER_DETAILS] * piers
        description = " ".join(details + [
            "Click the ground, a foundation or a Street 16 road end. On the ground or a foundation, raise the point "
            "with your aim (up to 300 m) and click. Do the same for the end. Up to 1 km between the ends, grades up to 40 %. "
            "16 m wide: one 14 m lane, 18 cm curbs. Deck thickness 1, 2 or 4 m."])
        # Ogni variante ha la sua icona (Tools/make_icons.py); si reimporta sempre per seguire il PNG.
        icon = import_file(ART / f"I_{PREFIX}_{part}.png", f"{MOUNT}/Icons", refresh=True)
        add_piece(part, label, cost, flexible_base, groups["flexible"], icon, description,
                  m_hologram_class=variant_hologram, spline_section=section_meshes["FlexSection1"],
                  thickness_modes=modes, thickness_sections=[section_meshes[f"FlexSection{n}"] for n in (1, 2, 4)],
                  asphalt_override=asphalt_types[style], furniture_mesh=furniture_mesh if lamps or piers else None,
                  furniture_material=surfaces["Shoulder"] if lamps or piers else None,
                  lamp_mesh=street_light if lamps else None,
                  has_lamps=lamps, has_piers=piers)

    brush = unreal.SlateBrush(resource_object=required(title_icon, "Icona HUB assente"),
                             draw_as=unreal.SlateBrushDrawType.IMAGE, image_size=icon_size)
    schematic = write_blueprint(f"{MOUNT}/Progression/Milestone_{PREFIX}", schematic_base, road_recipes=recipes,
                                retired_recipes=[],
                                m_display_name="Street 16",
                                m_description="Unlocks modular one-lane roads with raised curbs, flexible roads "
                                              "and adapters to Street 32.",
                                m_cost=[item(cement, 100)], m_schematic_icon=brush, m_small_schematic_icon=title_icon)
    write_blueprint(f"{MOUNT}/Init_{PREFIX}", module_base, m_schematics=[schematic])
    unreal.log(f"Street 16: {len(recipes)} moduli pronti per Alpakit.")


if __name__ == "__main__":
    main()
