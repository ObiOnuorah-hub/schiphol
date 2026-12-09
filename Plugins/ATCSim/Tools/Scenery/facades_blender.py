# Gevel- en dakplaatjes voor de gebouwen rond Schiphol, gemaakt in Blender (echte ramen met diepte, kozijnen, stenen) en
# gebakken naar textures: kleur (RGB, alpha = muur die de kleur van het gebouw krijgt) en normal map.
#   D:\blender.exe -b --factory-startup --python facades_blender.py
# Schrijft Saved/ATC/Scenery/Facades/<n>_<naam>_albedo.png en _normal.png (1024 x 1024, naadloos herhalend).
# Plaatje n hoort bij laag n van de texture-array in M_Scenery (import_scenery.py).
import bpy, bmesh, math, os, random

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '..', '..', '..', '..', 'Saved', 'ATC', 'Scenery', 'Facades')
os.makedirs(OUT, exist_ok=True)
RES = 1024
random.seed(7)

# Lagen: naam, breedte, hoogte (meter). Moet gelijk blijven aan SLICES in import_scenery.py.
SLICES = [
    ('huis', 7.2, 5.6),        # 0: baksteen, 2 traveeen, 2 verdiepingen (onder een deur)
    ('flat', 10.8, 9.0),       # 1: beton, 4 x 3 ramen
    ('kantoor', 6.4, 10.8),    # 2: vliesgevel, 4 x 3
    ('golfplaat', 4.0, 4.0),   # 3: bedrijfshal
    ('kas', 3.2, 3.2),         # 4: glazen kas
    ('pannen', 3.0, 3.0),      # 5: dakpannen
    ('platdak', 8.0, 8.0),     # 6: grind / bitumen
]


def reset():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    s = bpy.context.scene
    s.render.engine = 'CYCLES'
    s.cycles.device = 'CPU'
    s.cycles.samples = 16
    return s


def mat(name, color, rough=0.8, metal=0.0, bump=None):
    """Principled materiaal; bump = functie(nodes, links, bsdf) die een bump/kleur aansluit."""
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    nt = m.node_tree
    b = nt.nodes['Principled BSDF']
    b.inputs['Base Color'].default_value = (*color, 1)
    b.inputs['Roughness'].default_value = rough
    b.inputs['Metallic'].default_value = metal
    if bump:
        bump(nt.nodes, nt.links, b)
    return m


def coords(nodes):
    """Positie in meter (objectruimte) voor de procedurele textures."""
    t = nodes.new('ShaderNodeTexCoord')
    return t.outputs['Object']


def brick_wall(scale_x, rows, base=0.5):
    # stenen: breedte 0,225 m met voeg, 0,07 m hoog (deelt de plaatbreedte en -hoogte precies: naadloos)
    def f(nodes, links, b):
        br = nodes.new('ShaderNodeTexBrick')
        br.offset = 0.5
        br.inputs['Scale'].default_value = 1.0
        br.inputs['Brick Width'].default_value = 0.225
        br.inputs['Row Height'].default_value = 0.07
        br.inputs['Mortar Size'].default_value = 0.010
        br.inputs['Color1'].default_value = (base * 1.08, base * 1.0, base * 0.96, 1)
        br.inputs['Color2'].default_value = (base * 0.86, base * 0.84, base * 0.82, 1)
        br.inputs['Mortar'].default_value = (base * 1.45, base * 1.42, base * 1.35, 1)
        links.new(coords(nodes), br.inputs['Vector'])
        links.new(br.outputs['Color'], b.inputs['Base Color'])
        bm = nodes.new('ShaderNodeBump')
        bm.inputs['Strength'].default_value = 0.6
        bm.inputs['Distance'].default_value = 0.004
        inv = nodes.new('ShaderNodeMath'); inv.operation = 'SUBTRACT'; inv.inputs[0].default_value = 1.0
        links.new(br.outputs['Fac'], inv.inputs[1])
        links.new(inv.outputs[0], bm.inputs['Height'])
        links.new(bm.outputs['Normal'], b.inputs['Normal'])
    return f


def noisy(base, amount, scale, bump_strength=0.15):
    def f(nodes, links, b):
        n = nodes.new('ShaderNodeTexNoise')
        n.inputs['Scale'].default_value = scale
        n.inputs['Detail'].default_value = 6
        links.new(coords(nodes), n.inputs['Vector'])
        r = nodes.new('ShaderNodeMapRange')
        r.inputs['To Min'].default_value = base * (1 - amount)
        r.inputs['To Max'].default_value = base * (1 + amount)
        links.new(n.outputs['Fac'], r.inputs['Value'])
        links.new(r.outputs['Result'], b.inputs['Base Color'])
        bm = nodes.new('ShaderNodeBump')
        bm.inputs['Strength'].default_value = bump_strength
        links.new(n.outputs['Fac'], bm.inputs['Height'])
        links.new(bm.outputs['Normal'], b.inputs['Normal'])
    return f


def box(name, x0, y0, z0, x1, y1, z1, material):
    """Blok in meter; de gevel ligt in het XY-vlak (X langs de muur, Y omhoog), Z naar buiten."""
    me = bpy.data.meshes.new(name)
    bm_ = bmesh.new()
    bmesh.ops.create_cube(bm_, size=1.0)
    for v in bm_.verts:
        v.co.x = x0 if v.co.x < 0 else x1
        v.co.y = y0 if v.co.y < 0 else y1
        v.co.z = z0 if v.co.z < 0 else z1
    bm_.to_mesh(me)
    bm_.free()
    o = bpy.data.objects.new(name, me)
    bpy.context.collection.objects.link(o)
    o.data.materials.append(material)
    return o


def wall_with_holes(w, h, holes, material, depth=0.3):
    """Muur (voorkant op z = 0) met gaten [(x0, y0, x1, y1)] die `depth` diep gaan; ook net buiten de plaat, zodat hij naadloos is."""
    wall = box('Muur', -0.5, -0.5, -depth - 0.2, w + 0.5, h + 0.5, 0.0, material)
    for i, (x0, y0, x1, y1) in enumerate(holes):
        for dx in (-w, 0, w):        # ook de buren links en rechts (naadloos)
            for dy in (-h, 0, h):
                cutter = box('Gat%d' % i, x0 + dx, y0 + dy, -depth, x1 + dx, y1 + dy, 0.5, material)
                mod = wall.modifiers.new('cut', 'BOOLEAN')
                mod.operation = 'DIFFERENCE'
                mod.object = cutter
                cutter.hide_render = True
                cutter.hide_viewport = True
    bpy.context.view_layer.objects.active = wall
    for m in list(wall.modifiers):
        bpy.ops.object.modifier_apply(modifier=m.name)
    return wall


def window(x0, y0, x1, y1, frame_mat, glass_mat, depth=0.12, bars=1, transom=None, sill_mat=None):
    """Kozijn met glas, `depth` diep in het gat; bars = staanders; transom = hoogte van een tussenregel."""
    box('Glas', x0, y0, -depth - 0.02, x1, y1, -depth, glass_mat)
    t = 0.06
    box('KozL', x0, y0, -depth, x0 + t, y1, -depth + 0.06, frame_mat)
    box('KozR', x1 - t, y0, -depth, x1, y1, -depth + 0.06, frame_mat)
    box('KozO', x0, y0, -depth, x1, y0 + t, -depth + 0.06, frame_mat)
    box('KozB', x0, y1 - t, -depth, x1, y1, -depth + 0.06, frame_mat)
    for k in range(1, bars + 1):
        x = x0 + (x1 - x0) * k / (bars + 1)
        box('Staander', x - t / 2, y0, -depth, x + t / 2, y1, -depth + 0.05, frame_mat)
    if transom:
        box('Regel', x0, y0 + transom - t / 2, -depth, x1, y0 + transom + t / 2, -depth + 0.05, frame_mat)
    if sill_mat:
        box('Dorpel', x0 - 0.05, y0 - 0.06, -0.02, x1 + 0.05, y0, 0.05, sill_mat)


def wrap(fn, w, h):
    """Zet de stukken die over de rand steken ook aan de andere kant (naadloos): roept fn(dx, dy) voor de buren."""
    for dx in (-w, 0, w):
        for dy in (-h, 0, h):
            fn(dx, dy)


def bake(name, w, h, index, mask_mats):
    """Bakt het laag-poly vlak (w x h, voorkant +Z) vanaf alles erboven: kleur, normal en masker (mask_mats = muur)."""
    me = bpy.data.meshes.new('Laag')
    bm_ = bmesh.new()
    v = [bm_.verts.new(p) for p in ((0, 0, 0.6), (w, 0, 0.6), (w, h, 0.6), (0, h, 0.6))]
    f = bm_.faces.new(v)
    uv = bm_.loops.layers.uv.new()
    for loop, c in zip(f.loops, ((0, 0), (1, 0), (1, 1), (0, 1))):
        loop[uv].uv = c
    bm_.to_mesh(me)
    bm_.free()
    low = bpy.data.objects.new('Laag', me)
    bpy.context.collection.objects.link(low)
    s = bpy.context.scene

    def target(kind):
        img = bpy.data.images.new('%s_%s' % (name, kind), RES, RES, alpha=True, float_buffer=False)
        if kind == 'normal':
            img.colorspace_settings.name = 'Non-Color'
        m = bpy.data.materials.new('Bake_' + kind)
        m.use_nodes = True
        node = m.node_tree.nodes.new('ShaderNodeTexImage')
        node.image = img
        m.node_tree.nodes.active = node
        low.data.materials.clear()
        low.data.materials.append(m)
        return img

    def run(kind, bake_type, **kw):
        img = target(kind)
        for o in bpy.context.scene.objects:
            o.select_set(o.type == 'MESH' and not o.hide_render)
        low.select_set(True)
        bpy.context.view_layer.objects.active = low
        s.render.bake.use_selected_to_active = True
        s.render.bake.cage_extrusion = 0.0
        s.render.bake.max_ray_distance = 2.0
        s.render.bake.margin = 0
        bpy.ops.object.bake(type=bake_type, **kw)
        return img

    # het laag vlak ligt 0,6 m voor de gevel en kijkt erop terug: stralen gaan naar -Z
    low.rotation_euler = (0, 0, 0)
    albedo = run('albedo', 'DIFFUSE', pass_filter={'COLOR'})
    normal = run('normal', 'NORMAL', normal_space='TANGENT')
    # masker: muur wit, de rest zwart (de kleur van het materiaal tijdelijk vervangen)
    saved = {}
    for m in bpy.data.materials:
        if not m.use_nodes or m.name.startswith('Bake_'):
            continue
        b = m.node_tree.nodes.get('Principled BSDF')
        if not b:
            continue
        saved[m.name] = [(l.from_socket, l.to_socket) for l in m.node_tree.links if l.to_socket == b.inputs['Base Color']]
        for l in list(m.node_tree.links):
            if l.to_socket == b.inputs['Base Color']:
                m.node_tree.links.remove(l)
        white = m.name in mask_mats
        b.inputs['Base Color'].default_value = (1, 1, 1, 1) if white else (0, 0, 0, 1)
    mask = run('mask', 'DIFFUSE', pass_filter={'COLOR'})
    # alpha van de kleur = masker
    px = list(albedo.pixels)
    mp = list(mask.pixels)
    for i in range(0, len(px), 4):
        px[i + 3] = 1.0 if mp[i] > 0.5 else 0.0
    albedo.pixels = px
    for img, kind in ((albedo, 'albedo'), (normal, 'normal')):
        img.filepath_raw = os.path.join(OUT, '%d_%s_%s.png' % (index, name, kind))
        img.file_format = 'PNG'
        img.save()
    print('FACADE', index, name, 'klaar')


def make(index, name, w, h):
    reset()
    grey = 0.5    # muren in grijs: in Unreal krijgen ze de kleur van het gebouw (alpha 1)
    frame = mat('Kozijn', (0.82, 0.82, 0.80), 0.5)
    dark_frame = mat('Kozijn donker', (0.10, 0.10, 0.11), 0.5)
    glass = mat('Glas', (0.025, 0.033, 0.045), 0.05)
    curtain = mat('Gordijn', (0.42, 0.40, 0.36), 0.9)
    sill = mat('Dorpel', (0.55, 0.55, 0.53), 0.7)
    mask = []
    if name == 'huis':
        wallm = mat('Muur', (grey,) * 3, 0.85, bump=brick_wall(w, h))
        mask = ['Muur']
        holes = [(0.9, 0.0, 1.9, 2.2), (2.5, 0.9, 4.3, 2.3),      # deur + raam beneden
                 (4.5, 0.9, 6.5, 2.3),
                 (0.7, 3.6, 2.7, 5.0), (4.5, 3.6, 6.5, 5.0)]     # boven
        wall_with_holes(w, h, holes, wallm, depth=0.2)
        door = mat('Deur', (0.12, 0.16, 0.14), 0.6)
        box('Deur', 0.9, 0.0, -0.14, 1.9, 2.2, -0.10, door)
        box('Bovenlicht', 0.95, 1.85, -0.10, 1.85, 2.15, -0.08, glass)
        for (x0, y0, x1, y1) in holes[1:]:
            window(x0, y0, x1, y1, frame, glass, depth=0.12, bars=1, transom=(y1 - y0) * 0.72, sill_mat=sill)
        box('Gordijn', 4.6, 3.7, -0.125, 5.4, 4.9, -0.115, curtain)
    elif name == 'flat':
        wallm = mat('Muur', (grey,) * 3, 0.9, bump=noisy(grey, 0.06, 3.0, 0.08))
        band = mat('Band', (grey * 1.25,) * 3, 0.85)
        mask = ['Muur', 'Band']
        holes = []
        for f_ in range(3):
            for b_ in range(4):
                x0 = b_ * 2.7 + 0.45
                holes.append((x0, f_ * 3.0 + 0.9, x0 + 1.8, f_ * 3.0 + 2.5))
        wall_with_holes(w, h, holes, wallm, depth=0.25)
        for (x0, y0, x1, y1) in holes:
            window(x0, y0, x1, y1, dark_frame if random.random() < 0.5 else frame, glass, depth=0.15, bars=1, sill_mat=sill)
            if random.random() < 0.3:
                box('Gordijn', x0 + 0.1, y0 + 0.1, -0.16, x0 + 0.8, y1 - 0.1, -0.155, curtain)
        def slab(dx, dy):
            for f_ in range(3):
                box('Vloerrand', -0.5 + dx, f_ * 3.0 + dy, 0.0, w + 0.5 + dx, f_ * 3.0 + 0.25 + dy, 0.04, band)
        wrap(slab, w, h)
    elif name == 'kantoor':
        spandrel = mat('Borstwering', (grey,) * 3, 0.5, 0.3)
        mullion = mat('Stijl', (grey * 0.9,) * 3, 0.4, 0.6)
        mask = ['Borstwering', 'Stijl']
        blinds = mat('Lamellen', (0.30, 0.31, 0.32), 0.6)
        box('Glas', -0.5, -0.5, -0.06, w + 0.5, h + 0.5, -0.04, glass)
        def grid(dx, dy):
            for f_ in range(3):
                box('Borst', -0.5 + dx, f_ * 3.6 + dy, -0.04, w + 0.5 + dx, f_ * 3.6 + 0.9 + dy, 0.0, spandrel)
            for b_ in range(4):
                box('Stijl', b_ * 1.6 - 0.04 + dx, -0.5 + dy, -0.04, b_ * 1.6 + 0.04 + dx, h + 0.5 + dy, 0.10, mullion)
        wrap(grid, w, h)
        for f_ in range(3):
            for b_ in range(4):
                if random.random() < 0.35:
                    box('Lamel', b_ * 1.6 + 0.05, f_ * 3.6 + 0.9 + random.uniform(0.8, 2.4), -0.07, b_ * 1.6 + 1.55, f_ * 3.6 + 3.55, -0.065, blinds)
    elif name == 'golfplaat':
        sheet = mat('Plaat', (grey,) * 3, 0.55, 0.4, bump=noisy(grey, 0.05, 1.5, 0.05))
        mask = ['Plaat']
        # trapeziumprofiel om de 0,2 m (20 per plaat: naadloos)
        me = bpy.data.meshes.new('Golf')
        bm_ = bmesh.new()
        prof = []
        n = 20
        for k in range(n + 1):
            x = k * 0.2
            prof += [(x, 0.0), (x + 0.04, 0.035), (x + 0.10, 0.035), (x + 0.14, 0.0)]
        verts = []
        for (x, z) in prof:
            verts.append((bm_.verts.new((x - 0.2, -0.5, z)), bm_.verts.new((x - 0.2, h + 0.5, z))))
        for i in range(len(verts) - 1):
            bm_.faces.new((verts[i][0], verts[i + 1][0], verts[i + 1][1], verts[i][1]))
        bm_.to_mesh(me)
        bm_.free()
        o = bpy.data.objects.new('Golf', me)
        bpy.context.collection.objects.link(o)
        o.data.materials.append(sheet)
    elif name == 'kas':
        alu = mat('Alu', (0.75, 0.76, 0.76), 0.35, 1.0)
        kasglas = mat('Kasglas', (0.55, 0.62, 0.60), 0.08)
        box('Glas', -0.5, -0.5, -0.03, w + 0.5, h + 0.5, -0.02, kasglas)
        def frames(dx, dy):
            for k in range(5):
                box('V', k * 0.8 - 0.02 + dx, -0.5 + dy, -0.02, k * 0.8 + 0.02 + dx, h + 0.5 + dy, 0.03, alu)
                box('H', -0.5 + dx, k * 0.8 - 0.02 + dy, -0.02, w + 0.5 + dx, k * 0.8 + 0.02 + dy, 0.03, alu)
        wrap(frames, w, h)
    elif name == 'pannen':
        tile = mat('Pan', (grey,) * 3, 0.75, bump=noisy(grey, 0.08, 8.0, 0.1))
        mask = ['Pan']
        # rijen van 0,333 m, pannen van 0,25 m breed (9 x 12: naadloos); elke pan een schuin plaatje met een bolling
        def tiles(dx, dy):
            for r in range(9):
                for c in range(12):
                    x0 = c * 0.25 + (0.125 if r % 2 else 0) + dx
                    y0 = r * 0.3333 + dy
                    me = bpy.data.meshes.new('Pan')
                    bm_ = bmesh.new()
                    vs = []
                    for k in range(7):
                        u = k / 6
                        z = 0.03 * math.sin(u * math.pi) + 0.02
                        vs.append((bm_.verts.new((x0 + u * 0.25, y0 - 0.02, z + 0.035)), bm_.verts.new((x0 + u * 0.25, y0 + 0.36, z))))
                    for i in range(6):
                        bm_.faces.new((vs[i][0], vs[i + 1][0], vs[i + 1][1], vs[i][1]))
                    bm_.to_mesh(me)
                    bm_.free()
                    o = bpy.data.objects.new('Pan', me)
                    bpy.context.collection.objects.link(o)
                    o.data.materials.append(tile)
        wrap(tiles, w, h)
        box('Onder', -0.5, -0.5, -0.05, w + 0.5, h + 0.5, 0.0, mat('Onderlaag', (0.05, 0.05, 0.05), 0.9))
    elif name == 'platdak':
        roof = mat('Dak', (grey,) * 3, 0.9, bump=noisy(grey, 0.15, 40.0, 0.3))
        mask = ['Dak', 'Opstand']
        box('Dak', -0.5, -0.5, -0.1, w + 0.5, h + 0.5, 0.0, roof)
        up = mat('Opstand', (grey * 0.8,) * 3, 0.8)
        unit = mat('Installatie', (0.62, 0.63, 0.64), 0.4, 0.8)
        box('Kast', 2.0, 5.0, 0.0, 3.2, 5.8, 0.6, unit)
        box('Luik', 6.0, 1.5, 0.0, 6.8, 2.3, 0.25, up)
    bake(name, w, h, index, mask)


for i, (name, w, h) in enumerate(SLICES):
    make(i, name, w, h)
print('FACADE done')
