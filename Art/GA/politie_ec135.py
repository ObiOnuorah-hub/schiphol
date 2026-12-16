# De lak van de politie-EC135 (PH-PXB/PXD; user 16-12-2026: "Dutch Police livery", daarna "Is duits zelfs / Maak het beter").
# Voorbeeld: de foto van PH-PXB op heliradar.nl ("EC135 tegenover AW139"), daaruit gemeten:
# - fel politieblauw (foto ~ #1c3ecd): dak, motorkap, staartboom, vin en fenestron; achter de cabine loopt de grens met een
#   bocht omlaag van de bovenkant van de ramen naar de onderkant van de staartboom;
# - wit: de hele onderkant, ook het achterlijf onder de motor (dat was eerst blauw en maakte hem Duits), de cabine en de neus;
# - de Nederlandse politiestriping onder het voorste raam tot de neus: bovenaan een rij schuine blauwe blokjes, daaronder
#   schuine rode strepen (foto ~ #e13226), wit ertussen, schuin naar voren omhoog (/ met de neus rechts);
# - POLITIE (donkerblauw, klein) op de schuifdeur onder het raam, de Nederlandse vlag op de vin, donkere ski's;
# - de rotorbladen donkergrijs (de FlightGear-bladen zijn turquoise): EC135_Rotor.png.
# FlightGear heeft geen Nederlandse lak, dus dit script schildert hem op de witte textuur van het model, op basis van waar
# iets op de heli zit (niet met de hand op de textuur). De kleuren gaan maal de oude textuur (naden en panelen blijven) en
# worden in een nieuwe textuur gebakken: Saved/Download_Zakenjets/_lakken/EC135_Politie.png. Daarna: ga_flightgear.py -- EC135
# (die gebruikt hem als lak "Politie").
# Draaien: D:\blender.exe -b -P politie_ec135.py
import os
import sys

import bpy
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import ga_flightgear as ga   # noqa: E402

BLUE = (0.0044, 0.0545, 0.578)    # politieblauw (lineair; sRGB #0e42c8: foto #1c3ecd, iets minder rood omdat Unreal het paarsiger maakt)
RED = (0.78, 0.035, 0.018)        # striping-rood (foto #e13226)
WHITE = (0.85, 0.85, 0.85)
TEXT = (0.004, 0.012, 0.12)       # POLITIE: donkerblauw
SKID = (0.05, 0.05, 0.055)
OUT = os.path.join(ga.WORK, 'EC135_Politie.png')
ROTOR = os.path.join(ga.WORK, 'EC135_Rotor.png')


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
    geo = n.new('ShaderNodeNewGeometry')
    pos = geo.outputs['Position']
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

    def ramp(v, a, b, lo, hi):
        """lo bij v <= a, hi bij v >= b, met een zachte S-bocht ertussen."""
        m = n.new('ShaderNodeMapRange')
        m.interpolation_type = 'SMOOTHSTEP'
        m.clamp = True
        nt.links.new(v, m.inputs['Value'])
        for key, val in (('From Min', a), ('From Max', b), ('To Min', lo), ('To Max', hi)):
            m.inputs[key].default_value = val
        return m.outputs['Result']

    def between(v, lo, hi):
        return math('MULTIPLY', math('GREATER_THAN', v, lo), math('LESS_THAN', v, hi))

    # blauw boven een grens: op de cabine de bovenkant van de ramen (z 2.18); achter de cabine een bocht omlaag naar de
    # onderkant van de staartboom (z 1.75 bij x 0); de boom, vin en fenestron (x < -0.6) helemaal. Daaronder wit.
    blue = math('MAXIMUM', math('GREATER_THAN', Z, ramp(X, 0.0, 1.5, 1.75, 2.18)), math('LESS_THAN', X, -0.6))
    color = mix(blue, WHITE, BLUE)
    # striping onder het voorste raam tot de neus. s loopt dwars over de schuine strepen (/ met de neus rechts:
    # x - 0.6 z), t is de diepte onder de onderkant van het raam (z 1.24, naar de neus toe iets lager).
    # Bovenaan een rij blauwe blokjes (t 0.02-0.27), daaronder rode strepen (t 0.19-0.62) die een halve baan verschoven
    # staan, zodat ze in het midden tussen de blauwe blokjes vallen; om de 0.30 m, wit ertussen.
    t = math('SUBTRACT', ramp(X, 4.0, 4.9, 1.24, 1.14), Z)
    s = math('SUBTRACT', math('MULTIPLY_ADD', Z, -0.6, X), 2.51)
    phase = math('FRACT', math('MULTIPLY', s, 1.0 / 0.30))
    # alleen op de zijkanten (niet over de voorkant van de neus en onder de buik door)
    ny = n.new('ShaderNodeSeparateXYZ')
    nt.links.new(geo.outputs['Normal'], ny.inputs[0])
    side = math('GREATER_THAN', math('ABSOLUTE', ny.outputs['Y']), 0.3)
    band = math('MULTIPLY', math('MULTIPLY', math('GREATER_THAN', s, 0.0), math('LESS_THAN', X, 4.65)), side)
    blue_block = math('MULTIPLY', between(t, 0.02, 0.27), math('LESS_THAN', phase, 0.5))
    red_stripe = math('MULTIPLY', between(t, 0.19, 0.62), between(phase, 0.55, 0.97))
    color = mix(math('MULTIPLY', band, math('MULTIPLY', red_stripe, math('GREATER_THAN', Z, 0.6))), color, RED)
    color = mix(math('MULTIPLY', band, blue_block), color, BLUE)
    # ski's en treden donker
    skid = math('LESS_THAN', Z, 0.55)
    color = mix(skid, color, SKID)
    # POLITIE klein op de schuifdeur, net onder het raam (achter de striping)
    c, a = side_decal(nt, pos, TEXTS['politie'], 2.62, 1.08, 0.78, 0.195)
    color = mix(math('MULTIPLY', a, math('LESS_THAN', Z, 2.15)), color, c)
    # (geen registratie: op de motorkap en de staartboom delen links en rechts hetzelfde stuk textuur, dan staat hij er
    # gespiegeld doorheen; op de deuren niet, daar staat POLITIE)
    # vlag op de vin: rood, wit, blauw van boven naar onder
    fin = math('MULTIPLY', math('LESS_THAN', X, -4.75), math('GREATER_THAN', Z, 3.05))
    fin = math('MULTIPLY', fin, math('LESS_THAN', Z, 3.55))
    third = math('MULTIPLY', math('SUBTRACT', Z, 3.05), 1.0 / 0.5 * 3.0)
    flag = mix(math('LESS_THAN', third, 1.0), mix(math('LESS_THAN', third, 2.0), (0.68, 0.02, 0.04), WHITE), (0.02, 0.06, 0.35))
    color = mix(fin, color, flag)
    # maal de helderheid van de oude textuur: naden, panelen en zwarte vlakken blijven, de gekleurde golven van de
    # standaardlak (rood, turquoise) niet: gekleurd (verzadigd) telt als wit
    hsv = n.new('ShaderNodeSeparateColor')
    hsv.mode = 'HSV'
    nt.links.new(original, hsv.inputs[0])
    mul = n.new('ShaderNodeMix')
    mul.data_type = 'RGBA'
    mul.blend_type = 'MULTIPLY'
    mul.inputs['Factor'].default_value = 1.0
    nt.links.new(color, mul.inputs[6])
    bright = math('MINIMUM', math('MULTIPLY_ADD', hsv.outputs[2], 1.18, math('MULTIPLY', hsv.outputs[1], 1.2)), 1.0)
    nt.links.new(bright, mul.inputs[7])
    return mul.outputs[2]


ga.clear()
TEXTS = {'politie': text_image('POLITIE', 'politie', TEXT)}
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

# de rotorbladen: het turquoise van de FlightGear-bladen wordt donkergrijs (alleen de bladen, bovenste deel van de textuur;
# de gele tippen en de kleurvakjes van de naaf blijven)
blade = bpy.data.images.load(os.path.join(ga.DL, ga.TYPES['EC135']['dir'], 'Models', 'rotors', 'Rotorblade.png'))
bw, bh = blade.size
bp = np.empty(bw * bh * 4, dtype=np.float32)
blade.pixels.foreach_get(bp)
bp = bp.reshape(bh, bw, 4)
top = bp[int(bh * 0.55):]                                  # de rijen tellen van onder naar boven
teal = (top[..., 1] - top[..., 0] > 0.08) & (top[..., 2] - top[..., 0] > 0.08)
grey = top[..., :3].mean(axis=2) * 0.45
for k, f in enumerate((1.0, 1.0, 1.05)):
    top[..., k] = np.where(teal, grey * f, top[..., k])
rotor = bpy.data.images.new('EC135_Rotor', bw, bh, alpha=True)
rotor.pixels.foreach_set(bp.ravel())
rotor.filepath_raw = ROTOR
rotor.file_format = 'PNG'
rotor.save()
print('GA rotorbladen', ROTOR, int(teal.sum()), 'pixels grijs')
