# Voertuigen voor het verkeer op de weg (en de platformbus), gemodelleerd in Blender. Zelfde afspraken als vehicles.js:
# x = vooruit, y = links, z = omhoog, meter; oorsprong = midden van het voertuig op de grond. Materiaalnamen = de kleuren van
# import_vehicles.py (Wit, Glas, Zwart, Band, Lamp, ...); "Lak" = de kleur die het spel per auto kiest.
#   D:\blender.exe -b --factory-startup --python vehicles_blender.py      ->  Bestelbus.glb, Auto.glb, AutoKlein.glb, AutoSUV.glb,
#   Vrachtwagen.glb, Platformbus.glb
# Daarna import_vehicles.py. Een voorbeeldplaatje komt in Saved/ATC/voertuigen_blender.png.
import bpy
import bmesh
import math
import os
from mathutils import Vector

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
PREVIEW = {'Wit': (0.72, 0.73, 0.72), 'Glas': (0.01, 0.013, 0.02), 'Zwart': (0.02, 0.02, 0.022), 'Band': (0.018, 0.018, 0.018),
           'Lamp': (0.9, 0.9, 0.82), 'Grijs': (0.22, 0.23, 0.24), 'Aluminium': (0.55, 0.57, 0.59), 'Oranje': (1.0, 0.28, 0.01),
           'Rood': (0.55, 0.02, 0.02), 'Blauw': (0.02, 0.12, 0.42), 'Lak': (0.05, 0.14, 0.35), 'Geel': (0.85, 0.5, 0.02)}


def material(name):
    m = bpy.data.materials.get(name) or bpy.data.materials.new(name)
    m.use_nodes = True
    bsdf = m.node_tree.nodes.get('Principled BSDF')
    c = PREVIEW.get(name, (0.5, 0.5, 0.5))
    bsdf.inputs['Base Color'].default_value = (c[0], c[1], c[2], 1)
    bsdf.inputs['Roughness'].default_value = 0.08 if name == 'Glas' else 0.35
    if name == 'Lamp':
        bsdf.inputs['Emission Color'].default_value = (1, 1, 0.9, 1)
        bsdf.inputs['Emission Strength'].default_value = 2.0
    return m


def obj(name, bm, mat, bevel=0.0, segments=2):
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    bm.free()
    o = bpy.data.objects.new(name, me)
    bpy.context.collection.objects.link(o)
    if isinstance(mat, str):
        o.data.materials.append(material(mat))
    else:
        for m in mat:
            o.data.materials.append(material(m))
    if bevel > 0:
        b = o.modifiers.new('bevel', 'BEVEL')
        b.width = bevel
        b.segments = segments
        b.limit_method = 'ANGLE'
        b.angle_limit = math.radians(35)
    for p in o.data.polygons:
        p.use_smooth = False
    return o


def box(mat, x0, x1, y0, y1, z0, z1, bevel=0.0, segments=2):
    x0, x1, y0, y1, z0, z1 = min(x0, x1), max(x0, x1), min(y0, y1), max(y0, y1), min(z0, z1), max(z0, z1)
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    for v in bm.verts:
        v.co = Vector(((x0 + x1) / 2 + v.co.x * (x1 - x0), (y0 + y1) / 2 + v.co.y * (y1 - y0), (z0 + z1) / 2 + v.co.z * (z1 - z0)))
    return obj('box', bm, mat, bevel, segments)


def profile(mats, pts, width, belt=None, taper=0.0, bevel=0.06, segments=3, glass_above=None):
    """Zijaanzicht (x, z) uitgetrokken over de breedte; boven 'belt' smaller (taper) en van glas waar het schuin of opzij is."""
    bm = bmesh.new()
    verts = [bm.verts.new((x, -width / 2, z)) for x, z in pts]
    face = bm.faces.new(verts)
    bmesh.ops.recalc_face_normals(bm, faces=[face])
    if face.normal.y > 0:
        face.normal_flip()
    ext = bmesh.ops.extrude_face_region(bm, geom=[face])
    for v in [g for g in ext['geom'] if isinstance(g, bmesh.types.BMVert)]:
        v.co.y += width
    if belt is not None:
        bmesh.ops.bisect_plane(bm, geom=bm.verts[:] + bm.edges[:] + bm.faces[:], plane_co=(0, 0, belt), plane_no=(0, 0, 1))
        for v in bm.verts:
            if v.co.z > belt + 1e-4 and taper:
                v.co.y *= 1.0 - taper * min(1.0, (v.co.z - belt) / 0.45)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
    for f in bm.faces:
        c = f.calc_center_median()
        f.material_index = 0
        if glass_above is not None and c.z > glass_above and f.normal.z < 0.9:
            f.material_index = 1
    return obj('body', bm, mats, bevel, segments)


def wheel(x, y, r, w, rim='Aluminium'):
    for mat, rr, ww, dy in (('Band', r, w, 0.0), (rim, r * 0.62, w + 0.01, 0.0)):
        bm = bmesh.new()
        bmesh.ops.create_cone(bm, cap_ends=True, segments=28, radius1=rr, radius2=rr, depth=ww)
        for v in bm.verts:
            v.co = Vector((x + v.co.x, y + v.co.z + dy, r + v.co.y))
        o = obj('wheel', bm, mat, 0.02 if mat == 'Band' else 0.0, 2)
        for p in o.data.polygons:
            p.use_smooth = True


def lights(xf, xr, z, half, w=0.28, h=0.12, rear='Rood'):
    for s in (1, -1):
        box('Lamp', xf - 0.03, xf + 0.02, s * half - w / 2, s * half + w / 2, z, z + h)
        box(rear, xr - 0.02, xr + 0.03, s * half - w / 2, s * half + w / 2, z, z + h)


def beacon(x, y, z, color='Oranje'):
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=True, segments=16, radius1=0.09, radius2=0.07, depth=0.14)
    for v in bm.verts:
        v.co += Vector((x, y, z + 0.07))
    obj('beacon', bm, color)


def glass_plate(x0, x1, y, z0, z1, side=1, inset=0.0):
    """Ruit tegen een zijkant (y = buitenkant)."""
    box('Glas', x0, x1, y - 0.006 if side > 0 else y - 0.012, y + 0.012 if side > 0 else y + 0.006, z0, z1)


def clear():
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o, do_unlink=True)


def export(name, offset_x):
    bpy.ops.object.select_all(action='DESELECT')
    objs = [o for o in bpy.context.collection.objects if o.type == 'MESH' and not o.get('done')]
    for o in objs:
        o.select_set(True)
    path = os.path.join(HERE, name + '.glb')
    bpy.ops.export_scene.gltf(filepath=path, export_format='GLB', use_selection=True, export_apply=True, export_yup=True)
    tris = sum(len(o.evaluated_get(bpy.context.evaluated_depsgraph_get()).data.polygons) for o in objs)
    print('VEH', name, len(objs), 'delen', tris, 'vlakken', path)
    for o in objs:
        o['done'] = True
        o.location.y += offset_x


# ---- bestelbus (Sprinter-achtig), 5.9 m -----------------------------------------------------------------------------------
def van():
    L, W = 5.9, 2.0
    b = -L / 2
    profile(['Wit', 'Glas'], [(b, 0.42), (b + L, 0.42), (b + L, 0.95), (b + L - 0.55, 1.15), (b + L - 1.25, 2.05), (b + L - 1.6, 2.5), (b + 0.05, 2.5), (b, 2.42)],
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
def auto():
    L, W = 4.6, 1.82
    b, f = -L / 2, L / 2
    profile(['Lak', 'Glas'], [(b, 0.32), (f, 0.32), (f, 0.72), (f - 0.15, 0.86), (f - 1.05, 1.0), (f - 1.85, 1.44), (b + 1.05, 1.46), (b + 0.2, 1.02), (b, 0.95)],
            W, belt=1.0, taper=0.16, bevel=0.09, segments=3, glass_above=1.02)
    # het dak en de stijlen in de lak over het glas heen
    bm = bmesh.new()
    pts = [(f - 1.83, 1.445), (b + 1.07, 1.465)]
    box('Lak', b + 1.1, f - 1.88, -W / 2 * 0.86 + 0.02, W / 2 * 0.86 - 0.02, 1.43, 1.475, 0.02)
    for s in (1, -1):
        box('Lak', -0.08, 0.04, s * (W / 2 * 0.86) - 0.025, s * (W / 2 * 0.86) + 0.025, 1.0, 1.44)   # B-stijl
    bm.free()
    box('Zwart', f - 0.12, f + 0.04, -0.85, 0.85, 0.3, 0.5, 0.04)
    box('Zwart', b - 0.04, b + 0.12, -0.85, 0.85, 0.3, 0.48, 0.04)
    box('Zwart', f - 0.01, f + 0.015, -0.5, 0.5, 0.52, 0.66)   # grille
    lights(f - 0.06, b + 0.02, 0.72, 0.66, 0.34, 0.1)
    for x in (f - 0.88, b + 0.95):
        for s in (1, -1):
            wheel(x, s * 0.8, 0.33, 0.22)


# ---- kleine auto (hatchback), 4.05 m, en een SUV, 4.75 m: vooral voor de parkeerplaatsen ---------------------------------
def hatch():
    L, W = 4.05, 1.76
    b, f = -L / 2, L / 2
    profile(['Lak', 'Glas'], [(b, 0.31), (f, 0.31), (f, 0.7), (f - 0.12, 0.84), (f - 0.95, 0.98), (f - 1.65, 1.45), (b + 0.3, 1.47), (b + 0.06, 1.2), (b, 0.95)],
            W, belt=1.0, taper=0.15, bevel=0.09, segments=3, glass_above=1.02)
    box('Lak', b + 0.34, f - 1.68, -W / 2 * 0.86 + 0.02, W / 2 * 0.86 - 0.02, 1.43, 1.48, 0.02)   # dak
    for s in (1, -1):
        box('Lak', -0.16, -0.05, s * (W / 2 * 0.86) - 0.025, s * (W / 2 * 0.86) + 0.025, 1.0, 1.45)   # B-stijl
    box('Zwart', f - 0.12, f + 0.04, -0.83, 0.83, 0.3, 0.48, 0.04)
    box('Zwart', b - 0.04, b + 0.12, -0.83, 0.83, 0.3, 0.48, 0.04)
    box('Zwart', f - 0.01, f + 0.015, -0.45, 0.45, 0.5, 0.62)   # grille
    lights(f - 0.06, b + 0.03, 0.72, 0.62, 0.3, 0.1)
    for x in (f - 0.78, b + 0.78):
        for s in (1, -1):
            wheel(x, s * 0.77, 0.31, 0.2)


def suv():
    L, W = 4.75, 1.9
    b, f = -L / 2, L / 2
    profile(['Lak', 'Glas'], [(b, 0.42), (f, 0.42), (f, 0.86), (f - 0.12, 1.02), (f - 1.0, 1.13), (f - 1.75, 1.68), (b + 0.25, 1.72), (b + 0.05, 1.4), (b, 1.1)],
            W, belt=1.13, taper=0.12, bevel=0.1, segments=3, glass_above=1.15)
    box('Lak', b + 0.29, f - 1.78, -W / 2 * 0.88 + 0.02, W / 2 * 0.88 - 0.02, 1.66, 1.73, 0.02)   # dak
    for s in (1, -1):
        box('Lak', -0.12, 0.0, s * (W / 2 * 0.88) - 0.025, s * (W / 2 * 0.88) + 0.025, 1.13, 1.68)   # B-stijl
        box('Zwart', b + 0.5, f - 1.9, s * 0.64 - 0.03, s * 0.64 + 0.03, 1.72, 1.78)   # dakrail
        box('Zwart', b + 0.2, f - 0.2, s * (W / 2) - 0.02, s * (W / 2) + 0.03, 0.4, 0.58)   # zwarte rand onderaan
    box('Zwart', f - 0.14, f + 0.05, -0.9, 0.9, 0.38, 0.62, 0.04)
    box('Zwart', b - 0.05, b + 0.14, -0.9, 0.9, 0.38, 0.62, 0.04)
    box('Zwart', f - 0.01, f + 0.015, -0.55, 0.55, 0.62, 0.82)   # grille
    lights(f - 0.06, b + 0.03, 0.86, 0.7, 0.32, 0.12)
    for x in (f - 0.95, b + 0.95):
        for s in (1, -1):
            wheel(x, s * 0.83, 0.37, 0.25)


# ---- bakwagen, 8.5 m ------------------------------------------------------------------------------------------------------
def truck():
    L, W = 8.5, 2.45
    b, f = -L / 2, L / 2
    profile(['Wit', 'Glas'], [(f - 2.1, 0.95), (f, 0.95), (f, 1.55), (f - 0.12, 2.75), (f - 0.35, 3.05), (f - 2.1, 3.05)], W - 0.05, bevel=0.06)
    box('Glas', f - 0.11, f + 0.012, -1.05, 1.05, 1.95, 2.7)   # voorruit
    for s in (1, -1):
        glass_plate(f - 1.25, f - 0.35, s * (W - 0.05) / 2, 1.95, 2.75, s)
    box('Zwart', f - 0.05, f + 0.08, -1.2, 1.2, 0.5, 0.95, 0.03)
    box('Grijs', f, f + 0.015, -0.9, 0.9, 1.1, 1.5)
    box('Wit', b, f - 2.25, -W / 2, W / 2, 1.05, 3.65, 0.05)   # laadbak
    box('Grijs', b - 0.02, b + 0.01, -W / 2 + 0.05, W / 2 - 0.05, 1.1, 3.6)   # achterdeuren
    box('Grijs', b + 0.2, f - 0.3, -0.45, 0.45, 0.55, 0.95)   # chassis
    lights(f - 0.03, b + 0.01, 0.62, 0.95, 0.32, 0.16)
    for s in (1, -1):
        wheel(f - 1.25, s * 1.02, 0.5, 0.32, 'Grijs')
        wheel(b + 1.7, s * 0.85, 0.5, 0.3, 'Grijs')
        wheel(b + 1.7, s * 1.17, 0.5, 0.3, 'Grijs')
        box('Zwart', b + 1.0, b + 2.4, s * 1.18 - 0.05, s * 1.18 + 0.05, 1.0, 1.06)   # spatbord
    beacon(f - 1.2, 0.0, 3.05)


# ---- platformbus (lage vloer, drie dubbele deuren per kant), 13.8 m -------------------------------------------------------
def bus():
    L, W, H = 13.8, 3.0, 2.95
    b, f = -L / 2, L / 2
    profile(['Wit', 'Glas'], [(b, 0.28), (f, 0.28), (f, 0.95), (f - 0.12, 2.75), (f - 0.3, H), (b + 0.2, H), (b, 2.8)], W, bevel=0.14, segments=3)
    box('Glas', f - 0.11, f + 0.015, -1.35, 1.35, 0.98, 2.72, 0.02)   # voorruit
    box('Glas', b - 0.015, b + 0.01, -1.2, 1.2, 1.2, 2.6, 0.02)
    doors = (b + 2.6, 0.0, f - 2.6)   # van achter naar voor
    for s in (1, -1):
        y = s * W / 2
        out = y + s * 0.016
        # ruitenband tussen de deuren, met smalle zwarte stijlen om de 1,4 m
        edges = [b + 0.45] + [v for d in doors for v in (d - 1.12, d + 1.12)] + [f - 0.75]
        for x0, x1 in zip(edges[0::2], edges[1::2]):
            if x1 - x0 < 0.3:
                continue
            glass_plate(x0, x1, y, 1.05, 2.7, s)
            n = max(1, round((x1 - x0) / 1.4))
            for k in range(n + 1):
                x = x0 + (x1 - x0) * k / n
                box('Zwart', x - 0.04, x + 0.04, out - 0.008, out + 0.008, 1.0, 2.75)
            box('Zwart', x0, x1, out - 0.008, out + 0.008, 1.0, 1.06)
        # dubbele deuren: glas met een dunne zwarte lijst en een naad in het midden
        for d in doors:
            glass_plate(d - 1.05, d + 1.05, y, 0.32, 2.7, s)
            for x0, x1, z0, z1 in ((d - 1.1, d - 1.02, 0.3, 2.75), (d + 1.02, d + 1.1, 0.3, 2.75), (d - 0.03, d + 0.03, 0.3, 2.75),
                                   (d - 1.1, d + 1.1, 2.68, 2.75), (d - 1.1, d + 1.1, 1.15, 1.2), (d - 1.1, d + 1.1, 0.3, 0.38)):
                box('Zwart', x0, x1, out - 0.008, out + 0.008, z0, z1)
        box('Blauw', b + 0.3, f - 0.3, y - 0.012, y + 0.012, 0.45, 0.62)   # blauwe band onderlangs
    box('Grijs', b + 0.4, f - 0.5, -1.2, 1.2, H, H + 0.25, 0.08)   # airco op het dak
    box('Zwart', f - 0.06, f + 0.08, -1.45, 1.45, 0.28, 0.6, 0.03)
    box('Zwart', b - 0.08, b + 0.06, -1.45, 1.45, 0.28, 0.6, 0.03)
    lights(f - 0.03, b + 0.01, 0.65, 1.15, 0.3, 0.14)
    for x in (f - 2.0, b + 2.4):
        for s in (1, -1):
            wheel(x, s * 1.25, 0.4, 0.3)
    beacon(f - 1.0, 0.0, H + 0.25)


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
    # dichtbij de auto en de bus
    for name, eye, target in (('auto', (7.5, -3.5, 2.6), (0, 4, 0.8)), ('bus', (14, 6, 4.0), (2, 16, 1.4)), ('personenautos', (9.5, -12.5, 3.2), (0, -2.5, 0.8))):
        cam.location = eye
        cam.rotation_euler = (Vector(target) - cam.location).to_track_quat('-Z', 'Y').to_euler()
        scene.render.filepath = os.path.join(ROOT, 'Saved', 'ATC', 'voertuigen_blender_%s.png' % name)
        bpy.ops.render.render(write_still=True)


clear()
for model, name, spacing in ((van, 'Bestelbus', 0.0), (auto, 'Auto', 4.0), (hatch, 'AutoKlein', -4.0), (suv, 'AutoSUV', -8.5), (truck, 'Vrachtwagen', 8.5),
                             (bus, 'Platformbus', 16.0)):
    model()
    export(name, spacing)
preview()
