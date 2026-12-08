# Street 16

Source of **Street 16**, an original Satisfactory mod that adds a modular 16 m industrial road: one 14 m truck lane between **18 cm raised curbs**, snapping prefabs, 12 flexible spline roads (three asphalts, with lamps and/or pillars that reach down to the ground) and **adapters to Street 32**, the two-lane 32 m road of the separate mod [Street 32](https://ficsit.app/mod/Strada32).

- Game: Satisfactory 1.2.5.2 (CL 523335) or later
- Requires: Satisfactory Mod Loader (SML) 3.12.1 or later
- Install: through Satisfactory Mod Manager / [ficsit.app](https://ficsit.app/mod/Street16)
- Street 32 is **not** required. Install it too if you want to use the adapters.

![Flexible road with the game's street lights and pillars](images/street16-lamps-pillars.jpg)

## Pieces

The road is two foundations wide: a 14 m lane and 1 m curbs raised 18 cm, with no centre line.

The **Street 16** milestone is set for HUB tier 2 (100 Concrete). Once it is unlocked, open the Build Gun and pick **Street 16** in the left column.

**Curbed Roads**: ten prefabs that snap to each other's ends. To join a piece, aim at an end and use the mouse wheel to choose the connection.

| Pieces | Size |
|---|---|
| Two straights | 16 m and 32 m |
| Four curves | 45° and 90° both ways, 24 m centre radius |
| Two ramps | 32 m long with a 4 m rise, level at both ends |
| Two junctions | T junction and crossroads, 8 m arms |

**Flexible Roads**: twelve spline roads, three asphalts (**Fine**, **Coarse**, **Light**), each one plain, with **lamps**, with **pillars**, or with **lamps and pillars**. Placement takes four clicks, like conveyor poles: click the start on the ground, a foundation or the end of a Street 16 road (or the narrow end of an adapter); raise it by moving your aim up (0–300 m above the clicked point, in 1 m steps) and click; click the end; raise it the same way and click to build. On road ends the height is already given and that step is skipped. The mouse wheel rotates the start before the end is chosen and the exit afterwards; the cancel key steps back. Each placement needs at least 8 m horizontally and allows up to 1 km between the ends, a 16 m minimum centre radius and a 40 % maximum grade at the steepest point. The build mode picks the deck thickness: **1, 2 or 4 m**.

- **Lamps**: the game's own street lights, on alternate curbs, one every 48 m or less, with the arm over the lane. They light up only at night. The back of each lamp sticks out about 1.5 m past the curb, 7 to 10 m above the road: leave that room next to walls or a road alongside.
- **Pillars**: every 40 m or less. The columns **reach down to the ground** (up to 600 m) and stand on a plinth. The ground is measured when the road is placed and saved with it, so the server and every player see the same columns.

**Street 32 Adapters**: twelve flat pieces between a Street 32 end (two 15 m lanes) and a Street 16 end, with smooth curbs that meet both roads without steps:

| Adapter | Pieces |
|---|---|
| **32 to 16** (narrowing) | Centre, Left, Right; each **Long** (32 m) or **Short** (16 m) |
| **16 to 32** (widening) | Centre, Left, Right; each **Long** (32 m) or **Short** (16 m) |

*Centre* keeps the road centred. *Left* and *Right* keep Street 16 along one lane of Street 32: that curb runs straight on and the road shifts by one foundation (8 m), so both roads stay on the foundation grid. Ends snap only to ends of the same width: the adapter's wide end snaps to the ends of Street 32 pieces (prefabs and flexible roads), and its narrow end, like every other Street 16 piece, snaps only to 16 m ends. So the road always changes width through an adapter, never with a step. Street 32 does not know Street 16, so its own pieces do not snap to Street 16 pieces: place the Street 32 road first, then the adapter.

## Building

1. Set up the [SML v3.12.1 Starter Project](https://github.com/satisfactorymodding/SatisfactoryModLoader/tree/v3.12.1) with [Unreal Engine CSS 5.6.1 and Wwise](https://docs.ficsit.app/satisfactory-modding/latest/Development/BeginnersGuide/dependencies.html).
2. Put the `Street16` folder into the Starter Project's `Mods` folder, so that `Mods/Street16/Street16.uplugin` exists. Build the `FactoryEditor` target in `Win64 Development`.
3. Run `Tools/import_into_unreal.py` with Python in the CSS editor opened on the Starter Project (**Tools → Execute Python Script**), or headless with `UnrealEditor-Cmd -ExecutePythonScript`. The script creates materials, meshes, Blueprints, recipes and the milestone.
4. Package with [Alpakit](https://docs.ficsit.app/satisfactory-modding/latest/Development/BeginnersGuide/project_setup.html) for the Windows and WindowsServer targets.

To change geometry, run `Tools/export_roads.py` in Blender 5.2 (`blender --background --python Tools/export_roads.py`): it writes the FBX meshes, prefab and adapter icons, textures and `Pieces.json`. The flexible road icons are drawn by `Tools/make_icons.py` (Python 3 with Pillow).

## Layout

| Path | Content |
|---|---|
| `Street16.uplugin` | Plugin manifest |
| `Source/Street16` | C++ module: fixed pieces and adapters, flexible road placement, lamps, pillars, recipe unlocks, snapping to Street 32 ends |
| `Art` | FBX meshes, icons, textures and `Pieces.json` |
| `Resources/Icon128.png` | Mod icon shown in the game's Mods menu (the mod page logo at 128 px) |
| `Config/PluginSettings.ini` | Staging setting that puts `Resources` into the packaged mod |
| `Tools/export_roads.py` | Blender 5.2 script: meshes, prefab and adapter icons, textures and metadata |
| `Tools/make_icons.py` | Python + Pillow script that draws the flexible road icons |
| `Tools/import_into_unreal.py` | Unreal editor script that builds materials, meshes, Blueprints, recipes and the milestone |
| `images` | Renders for the mod page, made in Blender with the mod's own meshes and textures and the game's own street light model (the adapter renders also use Street 32's) |

Street 16 shares its design and much of its code with Street 32 by the same author, with its own class names so the two mods can be installed together. The code, build scripts and texts were written with the help of AI coding assistants, under the author's direction and testing in game.
