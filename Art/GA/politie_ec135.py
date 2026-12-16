# De lak van de politie-EC135 (PH-PXD, user 16-12-2026: "Dutch Police livery"; foto's van planespotters.net/helis.com als
# voorbeeld): FlightGear heeft geen Nederlandse lak, dus dit script schildert hem op de witte textuur van het model, op basis
# van waar iets op de heli zit (niet met de hand op de textuur):
# - blauw (politieblauw) de staartboom, fenestron, vin, het achterlijf en alles boven de deuren (dak en motorkap);
# - wit de cabine en de neus; grijs de ski's;
# - de politiestriping (blauw en oranje schuine banen met wit ertussen) op de onderkant van de neus;
# - POLITIE op de achterdeur en de Nederlandse vlag op de vin.
# De kleuren gaan maal de oude textuur (naden en panelen blijven) en worden in een nieuwe textuur gebakken:
# Saved/Download_Zakenjets/_lakken/EC135_Politie.png. Daarna: ga_flightgear.py -- EC135 (die gebruikt hem als lak "Politie").
# Draaien: D:\blender.exe -b -P politie_ec135.py
import os
import sys

import bpy
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import ga_flightgear as ga   # noqa: E402

BLUE = (0.012, 0.045, 0.32)       # politieblauw (sRGB #1d3fa0 ongeveer)
ORANGE = (0.95, 0.20, 0.02)       # striping-oranje
WHITE = (0.85, 0.85, 0.85)
SKID = (0.30, 0.31, 0.32)
OUT = os.path.join(ga.WORK, 'EC135_Politie.png')


def text_image(text, name, color, width=1024, height=256):
    """Tekst als plaatje met doorzichtige achtergrond (een eigen scène met een tekstobject en een rechte camera)."""
    scene = bpy.data.scenes.new('tekst_' + name)
    curve = bpy.data.curves.new('t', 'FONT')
    curve.body = text
    curve.align_x, curve.align_y = 'CENTER', 'CENTER'
    curve.extrude = 0.0
    ob = bpy.data.objects.new('t', curve)
    scene.collection.objects.link(ob)
    mat = bpy.data.materials.new('tekst_' + name)
    mat.use_nodes = True
    nodes = mat.node_tree.nodes
    nodes.clear()
    em = nodes.new('ShaderNodeEmission')
    em.inputs['Color'].default_value = (*color, 1)
    out = nodes.new('ShaderNodeOutputMaterial')
    mat.node_tree.links.new(em.outputs[0], out.inputs[0])
    curve.materials.append(mat)
    cam_data = bpy.data.cameras.new('c')
    cam_data.type = 'ORTHO'
    bpy.context.view_layer.update()
    cam = bpy.data.objects.new('c', cam_data)
    scene.collection.objects.link(cam)
    # breedte van hoofdletters ongeveer 0,68 per letter bij grootte 1; het plaatje is 4 x zo breed als hoog
    cam_data.ortho_scale = max(0.68 * len(text) * 1.1, 0.8 * width / height)
    cam.location = (0, 0, 5)
    scene.camera = cam
    scene.render.engine = 'CYCLES'
    scene.cycles.samples = 8
    scene.render.film_transparent = True
    scene.render.resolution_x, scene.render.resolution_y = width, height
    scene.render.image_settings.file_format = 'PNG'
    scene.render.image_settings.color_mode = 'RGBA'
    scene.view_settings.view_transform = 'Standard'
    path = os.path.join(ga.WORK, 'EC135_tekst_%s.png' % name)
    scene.render.filepath = path
    bpy.ops.render.render(write_still=True, scene=scene.name)
    return bpy.data.images.load(path, check_existing=False)


def side_decal(nt, pos, image, xc, zc, w, h, both=True):
    """Een plaatje op de zijkant (x, z), op beide zijden leesbaar (links gespiegeld): geeft (kleur, alpha)."""
    n = nt.nodes
    sep = n.new('ShaderNodeSeparateXYZ')
    nt.links.new(pos, sep.inputs[0])
    # u = 0.5 + teken(y) * (xc - x) / w: op de linkerkant (y > 0) leest de tekst van de neus naar achter
    sign = n.new('ShaderNodeMath')
    sign.operation = 'SIGN'
    nt.links.new(sep.outputs['Y'], sign.inputs[0])
    dx = n.new('ShaderNodeMath')
    dx.operation = 'SUBTRACT'
    dx.inputs[0].default_value = xc
    nt.links.new(sep.outputs['X'], dx.inputs[1])
    u = n.new('ShaderNodeMath')
    u.operation = 'MULTIPLY'
    nt.links.new(dx.outputs[0], u.inputs[0])
    nt.links.new(sign.outputs[0], u.inputs[1])
    u2 = n.new('ShaderNodeMath')
    u2.operation = 'MULTIPLY_ADD'
    nt.links.new(u.outputs[0], u2.inputs[0])
    u2.inputs[1].default_value = 1.0 / w
    u2.inputs[2].default_value = 0.5
    v = n.new('ShaderNodeMath')
    v.operation = 'MULTIPLY_ADD'
    nt.links.new(sep.outputs['Z'], v.inputs[0])
    v.inputs[1].default_value = 1.0 / h
    v.inputs[2].default_value = 0.5 - zc / h
    uv = n.new('ShaderNodeCombineXYZ')
    nt.links.new(u2.outputs[0], uv.inputs['X'])
    nt.links.new(v.outputs[0], uv.inputs['Y'])
    tex = n.new('ShaderNodeTexImage')
    tex.image = image
    tex.extension = 'CLIP'
    nt.links.new(uv.outputs[0], tex.inputs['Vector'])
    return tex.outputs['Color'], tex.outputs['Alpha']


def paint(nt, original):
    """De kleur van de lak op een punt van de heli (x vooruit, y links, z omhoog, m; zie de maten van ga_flightgear)."""
    n = nt.nodes
    pos = n.new('ShaderNodeNewGeometry').outputs['Position']
    sep = n.new('ShaderNodeSeparateXYZ')
    nt.links.new(pos, sep.inputs[0])
    X, Y, Z = sep.outputs['X'], sep.outputs['Y'], sep.outputs['Z']

    def math(op, a, b=None, c=None):
        m = n.new('ShaderNodeMath')
        m.operation = op
        for i, v in enumerate((a, b, c)):
            if v is None:
                continue
            if isinstance(v, (int, float)):
                m.inputs[i].default_value = v
            else:
                nt.links.new(v, m.inputs[i])
        return m.outputs[0]

    def mix(fac, a, b):
        m = n.new('ShaderNodeMix')
        m.data_type = 'RGBA'
        for slot, v in ((6, a), (7, b)):
            if isinstance(v, tuple):
                m.inputs[slot].default_value = (*v, 1)
            else:
                nt.links.new(v, m.inputs[slot])
        if isinstance(fac, (int, float)):
            m.inputs['Factor'].default_value = fac
        else:
            nt.links.new(fac, m.inputs['Factor'])
        return m.outputs[2]

    # blauw: achter de cabine (x < 1.0, met een schuine rand naar beneden) of boven de deuren (z > 2.2)
    behind = math('LESS_THAN', math('MULTIPLY_ADD', Z, -0.35, X), 0.55)
    above = math('GREATER_THAN', Z, 2.2)
    blue = math('MAXIMUM', behind, above)
    color = mix(blue, WHITE, BLUE)
    # striping: onder op de neus (x > 3.85, z < 1.3), banen van 0.30 m schuin naar achter omhoog: blauw, wit, oranje, wit
    band = math('FRACT', math('MULTIPLY', math('ADD', X, math('MULTIPLY', Z, 0.75)), 1.0 / 0.60))
    orange = math('LESS_THAN', band, 0.42)
    gap = math('MAXIMUM', math('LESS_THAN', math('ABSOLUTE', math('SUBTRACT', band, 0.46)), 0.04),
               math('GREATER_THAN', band, 0.96))
    stripe_color = mix(orange, BLUE, ORANGE)
    stripe_color = mix(gap, stripe_color, WHITE)
    on_nose = math('MULTIPLY', math('GREATER_THAN', X, 3.85), math('LESS_THAN', Z, 1.3))
    on_nose = math('MULTIPLY', on_nose, math('GREATER_THAN', Z, 0.62))
    color = mix(on_nose, color, stripe_color)
    # ski's en treden grijs
    skid = math('LESS_THAN', Z, 0.55)
    color = mix(skid, color, SKID)
    # teksten en vlag
    c, a = side_decal(nt, pos, TEXTS['politie'], 2.45, 1.15, 1.25, 0.31)
    color = mix(math('MULTIPLY', a, math('LESS_THAN', Z, 2.15)), color, c)
    # (geen registratie: op de motorkap en de staartboom delen links en rechts hetzelfde stuk textuur, dan staat hij er
    # gespiegeld doorheen; op de deuren niet, daar staat POLITIE)
    # vlag op de vin: rood, wit, blauw van boven naar onder
    fin = math('MULTIPLY', math('LESS_THAN', X, -4.75), math('GREATER_THAN', Z, 3.05))
    fin = math('MULTIPLY', fin, math('LESS_THAN', Z, 3.55))
    third = math('MULTIPLY', math('SUBTRACT', Z, 3.05), 1.0 / 0.5 * 3.0)
    flag = mix(math('LESS_THAN', third, 1.0), mix(math('LESS_THAN', third, 2.0), (0.68, 0.02, 0.04), WHITE), (0.02, 0.06, 0.35))
    color = mix(fin, color, flag)
    # maal de helderheid van de oude textuur: naden, panelen en zwarte vlakken blijven, de gekleurde strepen van de
    # standaardlak (rood, lichtblauw) niet
    hsv = n.new('ShaderNodeSeparateColor')
    hsv.mode = 'HSV'
    nt.links.new(original, hsv.inputs[0])
    mul = n.new('ShaderNodeMix')
    mul.data_type = 'RGBA'
    mul.blend_type = 'MULTIPLY'
    mul.inputs['Factor'].default_value = 1.0
    nt.links.new(color, mul.inputs[6])
    bright = n.new('ShaderNodeMath')
    bright.operation = 'MINIMUM'
    bright.inputs[1].default_value = 1.0
    boost = n.new('ShaderNodeMath')
    boost.operation = 'MULTIPLY'
    boost.inputs[1].default_value = 1.18
    nt.links.new(hsv.outputs[2], boost.inputs[0])
    nt.links.new(boost.outputs[0], bright.inputs[0])
    nt.links.new(bright.outputs[0], mul.inputs[7])
    return mul.outputs[2]


ga.clear()
TEXTS = {'politie': text_image('POLITIE', 'politie', BLUE)}
pieces, pivots, size, slots = ga.build('EC135')
target = bpy.data.images.new('EC135_Politie', 2048, 1024, alpha=True)
target.filepath_raw = OUT
target.file_format = 'PNG'
baked = []
done = set()
for piece in pieces.values():
    for mat in piece.data.materials:
        nt = mat.node_tree
        tex = next((x for x in nt.nodes if x.type == 'TEX_IMAGE' and x.image and os.path.basename(x.image.filepath) == 'WhiteDefault.png'), None)
        if not tex or mat.name in done:
            continue
        done.add(mat.name)
        out = next(x for x in nt.nodes if x.type == 'OUTPUT_MATERIAL')
        em = nt.nodes.new('ShaderNodeEmission')
        nt.links.new(paint(nt, tex.outputs['Color']), em.inputs['Color'])
        nt.links.new(em.outputs[0], out.inputs['Surface'])
        bake = nt.nodes.new('ShaderNodeTexImage')
        bake.image = target
        nt.nodes.active = bake
        if piece not in baked:
            baked.append(piece)
scene = bpy.context.scene
scene.render.engine = 'CYCLES'
scene.cycles.samples = 1
scene.cycles.device = 'CPU'
bpy.ops.object.select_all(action='DESELECT')
for piece in baked:
    piece.select_set(True)
bpy.context.view_layer.objects.active = baked[0]
# Onder de lak de witte textuur zelf (wat geen enkel vlak raakt blijft zoals het was)
white = bpy.data.images.load(os.path.join(ga.DL, ga.TYPES['EC135']['dir'], 'Models', 'WhiteDefault.png'))
px = np.ones(2048 * 1024 * 4, dtype=np.float32)
if tuple(white.size) == (2048, 1024):
    white.pixels.foreach_get(px)
target.pixels.foreach_set(px)
bpy.ops.object.bake(type='EMIT', margin=6, use_clear=False)
target.save()
print('GA politielak', OUT, [p.name for p in baked])
