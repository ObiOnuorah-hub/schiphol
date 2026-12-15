# Voertuigen voor het verkeer op de weg, gemodelleerd in Blender. Zelfde afspraken als vehicles.js:
# x = vooruit, y = links, z = omhoog, meter; oorsprong = midden van het voertuig op de grond. Materiaalnamen = de kleuren van
# import_vehicles.py (Wit, Glas, Zwart, Band, Lamp, ...); "Lak" = de kleur die het spel per auto kiest.
#   D:\blender.exe -b --factory-startup --python vehicles_blender.py      ->  Bestelbus.glb, Auto.glb, AutoKlein.glb, AutoSUV.glb,
#   Vrachtwagen.glb (de platformbus: gse_blender.py)
# Daarna import_vehicles.py. Een voorbeeldplaatje komt in Saved/ATC/voertuigen_blender.png.
import os
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from blender_parts import *   # noqa: F401,F403 (bpy, bmesh, material, box, profile, wheel, ...)


# ---- bestelbus (Sprinter-achtig), 5.9 m -----------------------------------------------------------------------------------
def van():
    L, W = 5.9, 2.0
    b = -L / 2
    profile(['Wit', 'Glas'], [(b, 0.42)] + arch(b + 1.35, 0.42, 0.42, 0.42) + arch(b + L - 0.95, 0.42, 0.42, 0.42) + [(b + L, 0.42), (b + L, 0.95), (b + L - 0.55, 1.15), (b + L - 1.25, 2.05), (b + L - 1.6, 2.5), (b + 0.05, 2.5), (b, 2.42)],
            W, belt=1.18, taper=0.03, bevel=0.07, glass_above=None)
    # ramen: voorruit, zijruiten van de cabine, achterdeuren
    f = b + L
    bm = bmesh.new()
    pts = [(f - 0.62, -0.88, 1.22), (f - 0.62, 0.88, 1.22), (f - 1.5, 0.86, 2.38), (f - 1.5, -0.86, 2.38)]
    vs = [bm.verts.new((x + 0.03, y, z + 0.02)) for x, y, z in pts]
    bm.faces.new(vs)
    obj('screen', bm, 'Glas')
    for s in (1, -1):
        glass_plate(f - 2.35, f - 1.45, s * W / 2 * 0.985, 1.25, 2.2, s)
        glass_plate(b + 2.2, b + 3.25, s * W / 2 * 0.985, 1.45, 2.15, s)   # schuifdeur rechts/links
        box('Zwart', b + 0.3, b + L - 0.4, s * W / 2 - 0.01, s * W / 2 + 0.02, 0.55, 0.7)   # stootstrip
    for s in (1, -1):
        box('Glas', b - 0.012, b + 0.004, s * 0.08, s * 0.88, 1.55, 2.25)
    box('Zwart', f - 0.08, f + 0.06, -0.95, 0.95, 0.38, 0.62, 0.03)   # bumper voor
    box('Zwart', b - 0.06, b + 0.08, -0.95, 0.95, 0.38, 0.6, 0.03)
    box('Grijs', f - 0.02, f + 0.015, -0.55, 0.55, 0.72, 0.92)   # grille
    lights(f - 0.02, b, 0.85, 0.72, 0.3, 0.14)
    for x in (f - 0.95, b + 1.35):
        for s in (1, -1):
            wheel(x, s * 0.86, 0.36, 0.24)
    box('Zwart', b + 0.8, f - 1.0, -0.8, 0.8, 0.3, 0.45)   # onderkant
    beacon(f - 1.75, 0.0, 2.5)


# ---- personenauto, 4.6 m; de lak kiest het spel --------------------------------------------------------------------------
def sills_and_seams(b, f, ax_f, ax_r, W, belt, doors):
    """Zwarte dorpels tussen de wielen en de naden van de deuren (x) op beide zijkanten."""
    for s in (1, -1):
        y = s * W / 2
        box('Zwart', ax_r + 0.42, ax_f - 0.42, y - 0.012 * s, y + 0.018 * s, 0.33, 0.43, 0.01)
        for x in doors:
            side_plate('Zwart', x, y, (0.45 + belt) / 2, 0.012, belt - 0.47, s, 0.0, 0.006)


# ---- personenauto (sedan), 4.6 m; de lak kiest het spel --------------------------------------------------------------------
def auto():
    L, W = 4.6, 1.82
    b, f = -L / 2, L / 2
    ax_f, ax_r, r = f - 0.88, b + 0.95, 0.33
    pts = [(b, 0.4)] + arch(ax_r, r + 0.05, 0.32, 0.33) + arch(ax_f, r + 0.05, 0.32, 0.33) + \
          [(f - 0.08, 0.32), (f, 0.42), (f + 0.02, 0.64), (f - 0.08, 0.78), (f - 0.5, 0.87), (f - 1.05, 0.98), (f - 1.62, 1.38), (f - 1.85, 1.44),
           (b + 1.2, 1.46), (b + 0.78, 1.3), (b + 0.38, 1.03), (b + 0.06, 0.98), (b - 0.02, 0.8)]
    profile(['Lak', 'Glas'], pts, W, belt=1.0, taper=0.16, bevel=0.09, segments=3, glass_above=1.02)
    box('Lak', b + 1.22, f - 1.88, -W / 2 * 0.86 + 0.02, W / 2 * 0.86 - 0.02, 1.43, 1.475, 0.02)   # dak
    for s in (1, -1):
        box('Lak', -0.08, 0.04, s * (W / 2 * 0.86) - 0.025, s * (W / 2 * 0.86) + 0.025, 1.0, 1.44)   # B-stijl
    sills_and_seams(b, f, ax_f, ax_r, W, 0.98, (f - 1.12, -0.02, ax_r + 0.45))
    box('Zwart', f - 0.12, f + 0.04, -0.85, 0.85, 0.3, 0.46, 0.04)
    box('Zwart', b - 0.04, b + 0.12, -0.85, 0.85, 0.3, 0.46, 0.04)
    box('Zwart', f - 0.005, f + 0.02, -0.5, 0.5, 0.5, 0.64)   # grille
    lights(f - 0.06, b + 0.02, 0.68, 0.66, 0.34, 0.1)
    for x in (ax_f, ax_r):
        for s in (1, -1):
            wheel(x, s * 0.79, r, 0.22)


# ---- kleine auto (hatchback), 4.05 m, en een SUV, 4.75 m: vooral voor de parkeerplaatsen ---------------------------------
def hatch():
    L, W = 4.05, 1.76
    b, f = -L / 2, L / 2
    ax_f, ax_r, r = f - 0.78, b + 0.78, 0.31
    pts = [(b, 0.42)] + arch(ax_r, r + 0.05, 0.31, 0.31) + arch(ax_f, r + 0.05, 0.31, 0.31) + \
          [(f - 0.08, 0.31), (f, 0.42), (f + 0.02, 0.62), (f - 0.08, 0.76), (f - 0.45, 0.87), (f - 0.95, 0.98), (f - 1.5, 1.4), (f - 1.68, 1.47),
           (b + 0.32, 1.48), (b + 0.12, 1.36), (b + 0.03, 1.02), (b - 0.01, 0.7)]
    profile(['Lak', 'Glas'], pts, W, belt=1.0, taper=0.15, bevel=0.09, segments=3, glass_above=1.02)
    box('Lak', b + 0.34, f - 1.7, -W / 2 * 0.86 + 0.02, W / 2 * 0.86 - 0.02, 1.43, 1.48, 0.02)   # dak
    for s in (1, -1):
        box('Lak', -0.16, -0.05, s * (W / 2 * 0.86) - 0.025, s * (W / 2 * 0.86) + 0.025, 1.0, 1.45)   # B-stijl
    sills_and_seams(b, f, ax_f, ax_r, W, 0.98, (f - 1.0, -0.12, ax_r + 0.42))
    box('Zwart', f - 0.12, f + 0.04, -0.83, 0.83, 0.3, 0.46, 0.04)
    box('Zwart', b - 0.04, b + 0.12, -0.83, 0.83, 0.3, 0.46, 0.04)
    box('Zwart', f - 0.005, f + 0.02, -0.45, 0.45, 0.48, 0.6)   # grille
    lights(f - 0.06, b + 0.03, 0.68, 0.62, 0.3, 0.1)
    for x in (ax_f, ax_r):
        for s in (1, -1):
            wheel(x, s * 0.76, r, 0.2)


def suv():
    L, W = 4.75, 1.9
    b, f = -L / 2, L / 2
    ax_f, ax_r, r = f - 0.95, b + 0.95, 0.37
    pts = [(b, 0.45)] + arch(ax_r, r + 0.06, 0.42, 0.42) + arch(ax_f, r + 0.06, 0.42, 0.42) + \
          [(f, 0.45), (f + 0.02, 0.86), (f - 0.1, 1.0), (f - 1.0, 1.12), (f - 1.72, 1.66), (b + 0.3, 1.72), (b + 0.07, 1.42), (b, 1.1)]
    profile(['Lak', 'Glas'], pts, W, belt=1.13, taper=0.12, bevel=0.1, segments=3, glass_above=1.15)
    box('Lak', b + 0.32, f - 1.76, -W / 2 * 0.88 + 0.02, W / 2 * 0.88 - 0.02, 1.66, 1.73, 0.02)   # dak
    for s in (1, -1):
        box('Lak', -0.12, 0.0, s * (W / 2 * 0.88) - 0.025, s * (W / 2 * 0.88) + 0.025, 1.13, 1.68)   # B-stijl
        box('Zwart', b + 0.5, f - 1.9, s * 0.64 - 0.03, s * 0.64 + 0.03, 1.72, 1.78)   # dakrail
        for ax in (ax_f, ax_r):                                                       # zwarte wielkastrand
            for i in range(10):
                a0, a1 = math.pi * (1 - i / 10), math.pi * (1 - (i + 1) / 10)
                side_poly('Zwart', [(ax + 0.5 * math.cos(a0), 0.42 + 0.5 * math.sin(a0)), (ax + 0.5 * math.cos(a1), 0.42 + 0.5 * math.sin(a1)),
                                    (ax + 0.43 * math.cos(a1), 0.42 + 0.43 * math.sin(a1)), (ax + 0.43 * math.cos(a0), 0.42 + 0.43 * math.sin(a0))], s * W / 2, s)
    sills_and_seams(b, f, ax_f, ax_r, W, 1.1, (f - 1.2, -0.06, ax_r + 0.5))
    box('Zwart', f - 0.14, f + 0.05, -0.9, 0.9, 0.38, 0.62, 0.04)
    box('Zwart', b - 0.05, b + 0.14, -0.9, 0.9, 0.38, 0.62, 0.04)
    box('Zwart', f + 0.005, f + 0.03, -0.55, 0.55, 0.64, 0.84)   # grille
    lights(f - 0.04, b + 0.03, 0.88, 0.7, 0.32, 0.12)
    for x in (ax_f, ax_r):
        for s in (1, -1):
            wheel(x, s * 0.83, r, 0.25)


# ---- bakwagen, 8.5 m: DAF LF-dagcabine (zoals de tankwagen) met een witte laadbak ----------------------------------------
def truck():
    f, b, ax_f, ax_r, r = 4.0, -4.5, 2.8, -2.4, 0.45
    day_cab(f, ax_f, 'Wit', None)
    for s in (1, -1):
        wheel(ax_f, s * 0.98, r, 0.3)
        wheel(ax_r, s * 1.0, r, 0.26)
        wheel(ax_r, s * 0.73, r, 0.26)
        box('Zwart', b + 0.1, 3.6, s * 0.36, s * 0.48, 0.58, 0.86)                 # langsliggers
        box('Zwart', ax_r - 0.62, ax_r + 0.62, s * 0.55, s * 1.17, 0.92, 0.97)     # spatbord
        box('Rubber', ax_r - 0.68, ax_r - 0.64, s * 0.58, s * 1.15, 0.16, 0.95)    # spatlap
        for z in (0.45, 0.72):
            box('Grijs', ax_r + 0.65, ax_f - 0.6, s * 1.1, s * 1.15, z, z + 0.08, 0.01)   # zijbeschermer
        for x in (ax_r + 0.9, 0.0, 1.2):
            box('Grijs', x - 0.03, x + 0.03, s * 0.48, s * 1.1, 0.74, 0.8, 0.0)
        for x in (b + 1.6, b + 3.4, b + 5.2):
            side_plate('Grijs', x, s * 1.24, 2.35, 0.012, 2.4, s, 0.0, 0.006)     # naden van de bak
    box('Wit', b, 2.05, -1.24, 1.24, 1.05, 3.65, 0.04)                             # laadbak
    box('Grijs', b - 0.02, 2.07, -1.26, 1.26, 1.0, 1.12, 0.02)                     # onderrand
    box('Grijs', b - 0.02, 2.07, -1.26, 1.26, 3.6, 3.68, 0.02)                     # dakrand
    box('Zwart', b - 0.025, b - 0.015, -0.01, 0.01, 1.15, 3.55, 0.0)               # achterdeuren
    for z in (1.5, 2.4, 3.2):
        for s in (1, -1):
            box('Grijs', b - 0.05, b, s * 1.0, s * 1.18, z, z + 0.08, 0.0)         # scharnieren
    box('Zwart', b - 0.05, b + 0.1, -1.1, 1.1, 0.42, 0.6, 0.02)                    # stootbalk
    lights(f + 0.1, b - 0.05, 0.62, 0.95, 0.2, 0.1)


def preview():
    bpy.ops.object.select_all(action='DESELECT')
    bpy.ops.mesh.primitive_plane_add(size=80, location=(0, 0, 0))
    bpy.context.object.data.materials.append(material('Grijs'))
    bpy.ops.object.light_add(type='SUN', location=(0, 0, 10))
    sun = bpy.context.object
    sun.data.energy = 3.5
    sun.rotation_euler = (math.radians(50), 0, math.radians(35))
    world = bpy.data.worlds.new('w')
    world.use_nodes = True
    world.node_tree.nodes['Background'].inputs['Color'].default_value = (0.55, 0.65, 0.8, 1)
    world.node_tree.nodes['Background'].inputs['Strength'].default_value = 0.8
    bpy.context.scene.world = world
    bpy.ops.object.camera_add(location=(30, -24, 9.5))
    cam = bpy.context.object
    cam.data.lens = 50
    direction = Vector((0, 8, 1.2)) - cam.location
    cam.rotation_euler = direction.to_track_quat('-Z', 'Y').to_euler()
    scene = bpy.context.scene
    scene.camera = cam
    scene.render.engine = 'CYCLES'
    scene.cycles.device = 'CPU'
    scene.cycles.samples = 48
    scene.render.resolution_x = 1600
    scene.render.resolution_y = 700
    scene.render.filepath = os.path.join(ROOT, 'Saved', 'ATC', 'voertuigen_blender.png')
    bpy.ops.render.render(write_still=True)
    print('VEH preview', scene.render.filepath)
    # dichtbij de auto
    for name, eye, target in (('auto', (7.5, -3.5, 2.6), (0, 4, 0.8)), ('personenautos', (9.5, -12.5, 3.2), (0, -2.5, 0.8))):
        cam.location = eye
        cam.rotation_euler = (Vector(target) - cam.location).to_track_quat('-Z', 'Y').to_euler()
        scene.render.filepath = os.path.join(ROOT, 'Saved', 'ATC', 'voertuigen_blender_%s.png' % name)
        bpy.ops.render.render(write_still=True)


clear()
for model, name, spacing in ((van, 'Bestelbus', 0.0), (auto, 'Auto', 4.0), (hatch, 'AutoKlein', -4.0), (suv, 'AutoSUV', -8.5), (truck, 'Vrachtwagen', 8.5)):
    model()
    export(name, spacing)
preview()
