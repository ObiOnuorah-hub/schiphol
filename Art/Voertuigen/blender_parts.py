# Gedeelde bouwstenen voor de voertuigen in Blender (vehicles_blender.py, gse_blender.py): x = vooruit, y = links, z = omhoog,
# meter; oorsprong = midden van het voertuig op de grond. Materiaalnamen = de kleuren van import_vehicles.py.
import bpy
import bmesh
import math
import os
import sys
from mathutils import Vector

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
sys.path.insert(0, HERE)
from veh_colors import COLORS   # noqa: E402


def material(name):
    m = bpy.data.materials.get(name) or bpy.data.materials.new(name)
    m.use_nodes = True
    bsdf = m.node_tree.nodes.get('Principled BSDF')
    c, rough, metal, _ = COLORS.get(name, ((0.5, 0.5, 0.5), 0.4, 0.0, 1.0))
    bsdf.inputs['Base Color'].default_value = (c[0], c[1], c[2], 1)
    bsdf.inputs['Roughness'].default_value = rough
    bsdf.inputs['Metallic'].default_value = metal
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
        b.harden_normals = True   # vlakke kanten blijven vlak, alleen de rand is rond: vangt het licht zoals echt plaatwerk
    for p in o.data.polygons:
        p.use_smooth = bevel > 0
    return o


def box(mat, x0, x1, y0, y1, z0, z1, bevel=None, segments=2):
    """Blok; zonder bevel een kleine afronding (max 1,5 cm) zodat geen rand messcherp is."""
    x0, x1, y0, y1, z0, z1 = min(x0, x1), max(x0, x1), min(y0, y1), max(y0, y1), min(z0, z1), max(z0, z1)
    if bevel is None:
        thin = min(x1 - x0, y1 - y0, z1 - z0)
        bevel = min(0.015, 0.2 * thin) if thin > 0.01 else 0.0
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


def lathe(mat, x, y, zc, side, prof, steps=36, smooth=True):
    """Draaivorm om een as dwars door het voertuig (y) door (x, y, zc): prof = [(straal, opzij)], opzij in de richting van side."""
    bm = bmesh.new()
    vs = [bm.verts.new((x, y + side * a, zc + rr)) for rr, a in prof]
    es = [bm.edges.new((p, q)) for p, q in zip(vs, vs[1:])]
    bmesh.ops.spin(bm, geom=vs + es, cent=(x, y, zc), axis=(0, 1, 0), angle=2 * math.pi, steps=steps, use_merge=True)
    bmesh.ops.remove_doubles(bm, verts=bm.verts[:], dist=1e-5)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
    o = obj('wiel', bm, mat)
    for p in o.data.polygons:
        p.use_smooth = smooth
    return o


def wheel(x, y, r, w, rim='Aluminium', nuts=None):
    """Wiel met band (rond profiel, groeven), velg (schotel, handgaten), naaf en wielmoeren; de buitenkant wijst naar de kant van y."""
    s = 1 if y >= 0 else -1
    h = w / 2
    g = 0.012 * r / 0.5   # diepte van een groef
    # band: wang, schouder, loopvlak met drie groeven
    tread = []
    for a in (-0.3, -0.1, 0.1, 0.3):
        tread += [(r, a * w - 0.02 * w), (r - g, a * w - 0.015 * w), (r - g, a * w + 0.015 * w), (r, a * w + 0.02 * w)]
    lathe('Band', x, y, r, s, [(0.6 * r, -h * 0.92), (0.82 * r, -h), (0.93 * r, -h * 0.94), (0.985 * r, -h * 0.8), (r, -h * 0.62)] + tread +
          [(r, h * 0.62), (0.985 * r, h * 0.8), (0.93 * r, h * 0.94), (0.82 * r, h), (0.6 * r, h * 0.92)], 40)
    # velg: rand, schotel naar binnen, vlak bij de naaf
    lathe(rim, x, y, r, s, [(0.58 * r, -h * 0.85), (0.6 * r, h * 0.86), (0.57 * r, h * 0.9), (0.54 * r, h * 0.7), (0.46 * r, h * 0.5),
                            (0.4 * r, h * 0.62), (0.0, h * 0.62)], 32, smooth=False)
    # handgaten in de schotel, naaf en moeren
    n = nuts or (10 if r > 0.42 else 5)
    for i in range(8 if r > 0.42 else 5):
        a = 2 * math.pi * (i + 0.5) / (8 if r > 0.42 else 5)
        disc('Zwart', x + 0.47 * r * math.cos(a), y + s * h * 0.58, r + 0.47 * r * math.sin(a), 0.055 * r, h * 0.1, 'y', 10)
    disc('Grijs', x, y + s * h * 0.68, r, 0.2 * r, h * 0.14, 'y', 20)
    for i in range(n):
        a = 2 * math.pi * i / n
        disc('Chroom', x + 0.3 * r * math.cos(a), y + s * h * 0.66, r + 0.3 * r * math.sin(a), 0.035 * r, h * 0.12, 'y', 6)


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



def cyl(mat, p0, p1, r, segments=12, smooth=True):
    """Buis van p0 naar p1 (slang, reling, as)."""
    p0, p1 = Vector(p0), Vector(p1)
    d = p1 - p0
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=True, segments=segments, radius1=r, radius2=r, depth=d.length)
    rot = d.normalized().to_track_quat('Z', 'Y').to_matrix().to_4x4()
    bmesh.ops.transform(bm, matrix=rot, verts=bm.verts)
    bmesh.ops.translate(bm, vec=(p0 + p1) / 2, verts=bm.verts)
    o = obj('tube', bm, mat)
    if smooth:
        for p in o.data.polygons:
            p.use_smooth = True
    return o


def tube_path(mat, pts, r, segments=10):
    """Slang langs punten: een buis per stuk, met een bol in elke knik."""
    for a, b in zip(pts, pts[1:]):
        cyl(mat, a, b, r, segments)
    for p in pts[1:-1]:
        bm = bmesh.new()
        bmesh.ops.create_uvsphere(bm, u_segments=segments, v_segments=6, radius=r)
        bmesh.ops.translate(bm, vec=Vector(p), verts=bm.verts)
        o = obj('knik', bm, mat)
        for f in o.data.polygons:
            f.use_smooth = True


def disc(mat, x, y, z, r, depth, axis='y', segments=24):
    """Cilinder rond een as door (x, y, z): 'x', 'y' of 'z'."""
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=True, segments=segments, radius1=r, radius2=r, depth=depth)
    for v in bm.verts:
        c = v.co.copy()
        v.co = Vector((x + c.z, y + c.y, z + c.x)) if axis == 'x' else Vector((x + c.x, y + c.z, z + c.y)) if axis == 'y' else Vector((x + c.x, y + c.y, z + c.z))
    o = obj('disc', bm, mat)
    for p in o.data.polygons:
        p.use_smooth = depth > 0.03   # dunne schijf (logo, moer): vlak, anders lijkt het een bol
    return o


def side_plate(mat, x, y, z, w, h, side, angle=0.0, t=0.012):
    """Plaatje tegen een zijkant (y = buitenkant, side 1 = links, -1 = rechts), gedraaid om de as dwars op de zijkant (graden)."""
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    for v in bm.verts:
        v.co = Vector((v.co.x * w, v.co.y * t, v.co.z * h))
    a = math.radians(angle)
    for v in bm.verts:
        v.co = Vector((v.co.x * math.cos(a) - v.co.z * math.sin(a), v.co.y, v.co.x * math.sin(a) + v.co.z * math.cos(a)))
        v.co += Vector((x, y + side * t / 2, z))
    return obj('plate', bm, mat)


def front_plate(mat, x, y, z, w, h, side=1, t=0.012):
    """Plaatje tegen een voor- of achterkant (x = buitenkant, side 1 = voor, -1 = achter)."""
    return box(mat, x, x + side * t, y - w / 2, y + w / 2, z - h / 2, z + h / 2)


def text(mat, body, x, y, z, size, side, depth=0.006, face='y'):
    """Letters (bijvoorbeeld KLM) op een zijkant, leesbaar van buiten: side 1 = links (+y), -1 = rechts; face 'x': op de voorkant (side 1) of achterkant (-1)."""
    curve = bpy.data.curves.new('tekst', type='FONT')
    curve.body = body
    curve.size = size
    curve.extrude = depth
    curve.align_x = 'CENTER'
    curve.align_y = 'CENTER'
    o = bpy.data.objects.new('tekst', curve)
    bpy.context.collection.objects.link(o)
    o.rotation_euler = (math.radians(90), 0, math.radians({('y', 1): 180, ('y', -1): 0, ('x', 1): 90, ('x', -1): -90}[(face, side)]))
    o.location = (x + side * depth, y, z) if face == 'x' else (x, y + side * depth, z)
    bpy.ops.object.select_all(action='DESELECT')
    o.select_set(True)
    bpy.context.view_layer.objects.active = o
    bpy.ops.object.convert(target='MESH')
    o = bpy.context.view_layer.objects.active
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
    o.data.materials.clear()
    o.data.materials.append(material(mat))
    return o


def render_views(name, views, size=(1280, 720), samples=64):
    """Voorbeeldplaatjes van wat er nu in de scène staat: views = [(achtervoegsel, oog, doel)], naar Saved/ATC/gse_<naam>_<achtervoegsel>.png."""
    scene = bpy.context.scene
    if not bpy.data.objects.get('grond'):
        bpy.ops.mesh.primitive_plane_add(size=120, location=(0, 0, 0))
        bpy.context.object.name = 'grond'
        bpy.context.object.data.materials.append(material('Grijs'))
        bpy.context.object['done'] = bpy.context.object['stage'] = True
        bpy.ops.object.light_add(type='SUN', location=(0, 0, 10))
        sun = bpy.context.object
        sun.data.energy = 3.5
        sun.rotation_euler = (math.radians(45), 0, math.radians(30))
        sun['done'] = sun['stage'] = True
        world = bpy.data.worlds.new('w')
        world.use_nodes = True
        world.node_tree.nodes['Background'].inputs['Color'].default_value = (0.55, 0.65, 0.8, 1)
        world.node_tree.nodes['Background'].inputs['Strength'].default_value = 0.9
        scene.world = world
        bpy.ops.object.camera_add(location=(10, -10, 5))
        scene.camera = bpy.context.object
        scene.camera['done'] = scene.camera['stage'] = True
    cam = scene.camera
    cam.data.lens = 45
    scene.render.engine = 'CYCLES'
    scene.cycles.device = 'CPU'
    scene.cycles.samples = samples
    scene.render.resolution_x, scene.render.resolution_y = size
    for suffix, eye, target in views:
        cam.location = eye
        cam.rotation_euler = (Vector(target) - Vector(eye)).to_track_quat('-Z', 'Y').to_euler()
        scene.render.filepath = os.path.join(ROOT, 'Saved', 'ATC', 'gse_%s_%s.png' % (name, suffix))
        bpy.ops.render.render(write_still=True)
        print('VEH render', scene.render.filepath)


def remove_done():
    """Weg met de modellen die al geëxporteerd zijn (niet de grond, de zon en de camera)."""
    for o in list(bpy.data.objects):
        if o.get('done') and not o.get('stage'):
            bpy.data.objects.remove(o, do_unlink=True)


def side_poly(mat, pts, y, side, t=0.012):
    """Vlak plaatje met de vorm pts [(x, z)] tegen een zijkant (y = buitenkant, side 1 = links, -1 = rechts), voor strepen en vlakken."""
    bm = bmesh.new()
    face = bm.faces.new([bm.verts.new((x, y, z)) for x, z in pts])
    ext = bmesh.ops.extrude_face_region(bm, geom=[face])
    for v in [g for g in ext['geom'] if isinstance(g, bmesh.types.BMVert)]:
        v.co.y += side * t
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
    return obj('vlak', bm, mat)


def arch(cx, r, z0, zc, n=10):
    """Punten van een wielkast (halve cirkel om (cx, zc)) voor een zijaanzicht, van achter naar voor."""
    return [(cx - r, z0)] + [(cx + r * math.cos(math.pi - math.pi * i / n), zc + r * math.sin(math.pi - math.pi * i / n)) for i in range(n + 1)] + [(cx + r, z0)]


LOGOS = os.path.join(HERE, '..', 'KLM_liveries', 'logos')


def logo(name, mat, x, y, z, height, side, face='y', depth=0.004):
    """Het logo van het vliegtuig (KLM_liveries/logos/<name>.svg, zelfde bestand als de livery) als vlakke vorm op een zijkant,
    'height' meter hoog, midden op (x, z); side 1 = links (+y) of voor (face 'x'), -1 = rechts of achter."""
    if 'io_curve_svg' not in bpy.context.preferences.addons:
        bpy.ops.preferences.addon_enable(module='io_curve_svg')
    before = set(bpy.data.objects)
    bpy.ops.import_curve.svg(filepath=os.path.join(LOGOS, name + '.svg'))
    parts = [o for o in bpy.data.objects if o not in before and o.type == 'CURVE']
    for o in parts:
        o.data.dimensions = '2D'
        o.data.fill_mode = 'BOTH'
        o.data.extrude = depth / 2
    bpy.ops.object.select_all(action='DESELECT')
    for o in parts:
        o.select_set(True)
    bpy.context.view_layer.objects.active = parts[0]
    bpy.ops.object.convert(target='MESH')
    bpy.ops.object.join()
    o = bpy.context.view_layer.objects.active
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
    xs = [v.co.x for v in o.data.vertices]
    ys = [v.co.y for v in o.data.vertices]
    scale = height / (max(ys) - min(ys))
    cx, cy = (max(xs) + min(xs)) / 2, (max(ys) + min(ys)) / 2
    for v in o.data.vertices:
        v.co.x, v.co.y, v.co.z = (v.co.x - cx) * scale, (v.co.y - cy) * scale, v.co.z
    for c in [c for c in bpy.data.collections if c.name.startswith(name)]:
        for child in list(c.objects):
            if child is not o:
                bpy.data.objects.remove(child, do_unlink=True)
    for c in o.users_collection:
        if c is not bpy.context.collection:
            c.objects.unlink(o)
    if o.name not in bpy.context.collection.objects:
        bpy.context.collection.objects.link(o)
    o.rotation_euler = (math.radians(90), 0, math.radians({('y', 1): 180, ('y', -1): 0, ('x', 1): 90, ('x', -1): -90}[(face, side)]))
    o.location = (x + side * depth, y, z) if face == 'x' else (x, y + side * depth, z)
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
    o.data.materials.clear()
    o.data.materials.append(material(mat))
    o.name = 'logo'
    for p in o.data.polygons:
        p.use_smooth = False
    return o


def day_cab(f, ax_f, paint, mark):
    """Dagcabine (DAF LF / Mercedes Atego) voor x = 2.2 .. f, vooras ax_f, met het KLM-logo in kleur mark op de deuren."""
    # cabine: DAF LF-dagcabine, wielkast in de cabine, ronde hoeken
    cab = [(2.2, 0.42)] + arch(ax_f, 0.58, 0.42, 0.45) + [(3.95, 0.42), (f, 0.5), (f + 0.02, 1.45), (f - 0.06, 2.55), (f - 0.14, 2.76), (f - 0.28, 2.86), (2.2, 2.86)]
    profile([paint], cab, 2.3, bevel=0.1, segments=4)
    box('Zwart', ax_f - 0.56, ax_f + 0.56, -0.8, 0.8, 0.42, 1.05)          # wielkast dicht
    bm = bmesh.new()
    bm.faces.new([bm.verts.new(p) for p in ((f + 0.035, -1.04, 1.5), (f + 0.035, 1.04, 1.5), (f - 0.045, 1.0, 2.52), (f - 0.045, -1.0, 2.52))])
    obj('voorruit', bm, 'Glas')
    box('Zwart', f + 0.005, f + 0.04, -0.86, 0.86, 1.0, 1.42)              # grille
    for z in (1.1, 1.2, 1.3):
        box('Grijs', f + 0.03, f + 0.05, -0.8, 0.8, z, z + 0.035, 0.0)
    box('Grijs', f - 0.12, f + 0.1, -1.17, 1.17, 0.36, 0.82, 0.04)          # bumper met de lampen
    for s in (1, -1):
        box('Lamp', f + 0.09, f + 0.11, s * 0.68, s * 1.02, 0.58, 0.74)
        box('Oranje', f + 0.09, f + 0.11, s * 1.02, s * 1.12, 0.58, 0.74)
        box('Oranje', f - 0.3, f - 0.18, s * 1.15, s * 1.16, 1.05, 1.12)      # zijlampje
        y = s * 1.15
        side_poly('Glas', [(2.7, 1.7), (3.45, 1.7), (3.76, 1.5), (3.9, 1.5), (3.83, 2.58), (2.7, 2.58)], y, s, 0.008)   # deurraam
        side_plate('Zwart', 2.58, y, 1.72, 0.012, 1.85, s)                    # naad achter de deur
        side_plate('Zwart', 3.29, y, 2.66, 1.4, 0.012, s)
        if mark:
            logo('KLM', mark, 3.15, y, 1.33, 0.5, s)                              # het logo van het vliegtuig
        cyl('Zwart', (f - 0.15, y, 2.5), (f + 0.2, s * 1.38, 2.45), 0.02, 6)   # spiegel
        box('Zwart', f + 0.12, f + 0.22, s * 1.3, s * 1.44, 1.95, 2.48, 0.02)
        for z in (0.55, 0.8):
            box('Zwart', 2.05, 2.24, s * 0.95, s * 1.16, z, z + 0.05)           # opstap achter de cabine
    box('Grijs', 2.7, 3.4, -0.4, 0.4, 2.85, 2.93, 0.02)                     # dakluik
    beacon(2.45, 0.0, 2.86)
