# Kleine vliegtuigen voor Schiphol (16-12-2026): zakenjets en propvliegtuigen op het GA-platform van Schiphol-Oost, een
# helikopter. Eigen Blender-modellen leken niet echt genoeg (user: "pak alsjeblieft echte foto
# als reference want dit is hem niet", "nee ze zien nogsteeds niet goed uit"), dus echte modellen uit FlightGear (gratis,
# GPL v2, geen inlog; zie LICENSE.txt). User: "voeg veel variaties van de livery", "voeg ook prop vliegtuigen en alles dat je
# zou kunnen vinden". Download (user akkoord 16-12-2026) naar Saved/Download_Zakenjets/<zip>/ van
# https://mirrors.ibiblio.org/flightgear/ftp/Aircraft-2020/<zip>.zip, uitpakken.
#
# Dit script leest hun AC3D-modellen (.ac, en de .xml die losse delen met hun plek erbij zet), laat binnenkant, cockpit,
# lampen, schaduw, drijvers en draaiende propellerschijven weg, zet de neus naar +X (y = links, z = omhoog, meter) en de
# oorsprong midden op de grond. Per type: <ICAO>.glb (vorm, materiaalvakken S00, S01, ...; zonder textures) en
# Textures/<ICAO>/*.png; ga.json zegt per vak welke textuur en kleur, en per lak welke textures anders zijn. Lakken: die van
# FlightGear zelf, plus kleurvarianten (de kleur van strepen en staart verschoven; wit en grijs blijven). Plaatjes:
# Saved/ATC/gse_GA_<ICAO>_<lak>_*.png en een overzicht Saved/ATC/gse_GA_lakken.png.
# Draaien: D:\blender.exe -b -P ga_flightgear.py [-- ICAO ...]. Daarna in Unreal: import_ga.py.
import glob
import json
import math
import os
import re
import shutil
import sys
import xml.etree.ElementTree as ET

import bpy
import numpy as np
from mathutils import Matrix, Vector

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
sys.path.insert(0, os.path.join(HERE, '..', 'Voertuigen'))
from blender_parts import clear, render_views   # noqa: E402

DL = os.path.join(ROOT, 'Saved', 'Download_Zakenjets')
TEX = os.path.join(HERE, 'Textures')
WORK = os.path.join(DL, '_lakken')   # de verschoven texturen

# ICAO -> naam, groep, map (in DL), model (.ac of .xml, vanaf die map), wat weg moet (stukjes van namen van delen of
# bestanden), de textuur met de lak, en de lakken: 'fg' = alle lakken van FlightGear (behalve 'not'), plus eigen:
# (naam, {textuur: andere textuur} of {}, verschuiving van de kleurtint 0..1). Helikopters: spin = draaiende delen (rpm: + is
# linksom om de as, rechterhand; van boven gezien draait de AW139 linksom, de EC135 rechtsom), gear = wielen die inklappen,
# prop=True: een propeller (telt mee voor de maten; center = draaipunt in het eigen model, stay = blijft aan de romp),
# pose = de stand van de animaties op de grond, sink = wielen omhoog (m), light = het bestand van het zoeklicht.
TYPES = {
    'PC24': dict(name='Pilatus PC-24', group='Zakenjet', dir='Pilatus-PC-24/Pilatus-PC-24', model='Models/pc24.ac', skip=[], base='texture.png',
                 liveries=[('Blauw', {}, 0), ('Wit', {'texture.png': 'Liveries/2048x2048/White.png'}, 0),
                           ('MarineNationale', {'texture.png': 'Liveries/2048x2048/F-HJAH.png'}, 0),
                           ('Oranje', {}, 0.38), ('Groen', {}, 0.71), ('Geel', {}, 0.5)]),
    # de standaardlak is FlightGear-reclame en de fabriekslak is kaal metaal: die niet
    'FA50': dict(name='Dassault Falcon 50', group='Zakenjet', dir='Falcon-50/Falcon-50', model='Models/falcon50.ac', skip=[], base='texture.png',
                 liveries=[(n, {'texture.png': 'Liveries/2048x2048/%s.png' % f}, 0) for n, f in (
                     ('N116GB', 'N116GB'), ('MVGIN', 'MVGIN'), ('Basic', 'basic'), ('PetroVZ', 'petroVZ'), ('SwissAF', 'SwissAF'),
                     ('PortAF', 'PortAF'), ('SpanishAF', 'SpanishAF'))]),
    # zonder de lichtbundels van de lampen (plaatjes die in FlightGear alleen 's nachts aan gaan)
    'C750': dict(name='Cessna Citation X', group='Zakenjet', dir='CitationX/CitationX', model='Models/CitationX.ac',
                 skip=['Bcn1', 'Bcn2', 'Land1', 'Land2', 'Strb1', 'Strb2', 'Taxi'], base='livery1.png',
                 liveries=[('Paars', {}, 0), ('Blauw', {}, 0.8), ('Groen', {}, 0.5), ('Oranje', {}, 0.25)]),
    # Politie (user 16-12-2026): de AW139 van de Dienst Luchtvaart (PH-PXZ, donkerblauw) met FLIR-camera, zoeklicht,
    # lier, draadsnijders en reddingsvlot, zoals op de foto's. Van GitHub PaoloAmoroso/aw139 (GPL v2), naar
    # Saved/Download_Zakenjets/aw139/. Los: hoofdrotor (5 bladen, linksom van boven), staartrotor en de drie wielen
    # (klappen in na de start); draaipunten en hoeken uit de animaties van AW139.xml.
    # Propvliegtuigen voor het GA-platform (user 16-12-2026: "voeg ook prop vliegtuigen en alles dat je zou kunnen vinden",
    # gekozen: Caravan, PC-12, King Air, DA42, SR22, TBM 930, PA-28, P2006T). Lakken: die van FlightGear (fg) plus
    # kleurvarianten. De HDR-ramen zijn een tweede glas voor FlightGear's HDR-weergave: weg. De draaiende schijven zijn weg; de
    # propellers (bladen + spinner) zijn losse delen (spin, prop=True) die Unreal laat draaien als de motor loopt (22-12-2026).
    'C208': dict(spin=[dict(name='Prop', path='Prop/prop.xml', center=(0.39094, 0.0, -0.00022), axis=(-1, 0, 0), rpm=1900, prop=True, stay=['exhaust'])],
                 name='Cessna 208B Grand Caravan', group='Prop', dir='Cessna-208B/Cessna-208B', model='Models/C208B.xml', base='Default.png',
                 skip=['Floats', 'Cargo-Net', 'Shadow', 'Marker', 'wakes', 'cranking', 'LightSource'], fg=True,
                 keep=['door-crew', 'landing-light-fixture'],
                 props={'sim/multiplay/generic/int[11]': 1}, **{'not': ['Default', 'Painkit', 'Paintkit', 'USAF', 'SAAF']},
                 liveries=[('Wit', {}, 0), ('Blauw', {}, 0.55)]),
    'PC12': dict(spin=[dict(name='Prop', objects=['helice', 'bol'], center=(-6.72862, 0.0, -0.40130), axis=(-1, 0, 0), rpm=1700, prop=True)],
                 name='Pilatus PC-12', group='Prop', dir='Pilatus-PC-12/Pilatus-PC-12', model='Models/pc12.ac', skip=['HDR'], base='texture.png',
                 fg=True, **{'not': ['default']}, liveries=[('Basis', {}, 0)]),
    'B350': dict(spin=[dict(name='PropL', objects=['heliceG', 'bolG'], center=(-5.51786, -2.77464, -0.64180), axis=(-1, 0, 0), rpm=1700, prop=True),
                       dict(name='PropR', objects=['heliceD', 'bolD'], center=(-5.51786, 2.77464, -0.64180), axis=(-1, 0, 0), rpm=1700, prop=True)],
                 name='Beechcraft Super King Air 350', group='Prop', dir='Beechcraft-King-Air/Beechcraft-King-Air', model='Models/kingair.ac', skip=['HDR'],
                 base='texture.png', fg=True, **{'not': ['default', 'RAF45S', 'SwAF3SWingF']}, liveries=[('Basis', {}, 0)]),
    'DA42': dict(spin=[dict(name='PropL', objects=['heliceG', 'bolG'], center=(-2.627, -1.740, 0.021), axis=(-1, 0, 0), rpm=2300, prop=True),
                       dict(name='PropR', objects=['heliceD', 'bolD'], center=(-2.627, 1.740, 0.021), axis=(-1, 0, 0), rpm=2300, prop=True)],
                 name='Diamond DA42 Twin Star', group='Prop', dir='Diamond-Da42/Diamond-Da42', model='Models/da42.ac', skip=['HDR', 'lampe', 'antiicelight'],
                 base='texture.png', fg=True, **{'not': ['default']}, liveries=[('Basis', {}, 0), ('Groen', {}, 0.33)]),
    'SR22': dict(spin=[dict(name='Prop', objects=['helice', 'bol'], center=(-3.58129, 0.0, -0.11527), axis=(-1, 0, 0), rpm=2700, prop=True)],
                 name='Cirrus SR22', group='Prop', dir='Cirrus-SR22/Cirrus-SR22', model='Models/sr22.ac', skip=['HDR', 'lampe'], base='texture.png',
                 fg=True, **{'not': ['default']}, liveries=[('Basis', {}, 0), ('Rood', {}, 0.5), ('Groen', {}, 0.25)]),
    'TBM9': dict(spin=[dict(name='Prop', objects=['helice', 'bol'], center=(-4.87971, 0.0, -0.63992), axis=(-1, 0, 0), rpm=2000, prop=True)],
                 name='Daher TBM 930', group='Prop', dir='TBM-930/TBM-930', model='Models/tbm930.ac', skip=['HDRvitrecrew', 'HDR'], base='texture.png',
                 keep=['portecrew', 'vitrecrew'],
                 fg=True, **{'not': ['default']}, liveries=[('Basis', {}, 0), ('Blauw', {}, 0.6), ('Groen', {}, 0.3)]),
    'P28A': dict(spin=[dict(name='Prop', objects=['helice', 'bol'], center=(-3.38184, 0.0, -0.23387), axis=(-1, 0, 0), rpm=2700, prop=True)],
                 name='Piper PA-28 Cherokee', group='Prop', dir='Piper-PA-28/Piper-PA-28', model='Models/pa28.ac', skip=['HDR', 'lampe', 'projo'],
                 base='texture.png', fg=True, **{'not': ['default', 'Panel']}, liveries=[('Basis', {}, 0)]),
    'P06T': dict(spin=[dict(name='PropL', objects=['heliceG', 'bolG'], center=(-1.76661, -1.60207, 0.27557), axis=(-1, 0, 0), rpm=2388, prop=True),
                       dict(name='PropR', objects=['heliceD', 'bolD'], center=(-1.76661, 1.60207, 0.27557), axis=(-1, 0, 0), rpm=2388, prop=True)],
                 name='Tecnam P2006T', group='Prop', dir='Tecnam-P2006T/Tecnam-P2006T', model='Models/p2006t.ac', skip=['HDR', 'lampes'],
                 base='texture.png', fg=True, **{'not': ['default', 'AMI', 'P2006TMMA', 'SpainGC']}, liveries=[('Basis', {}, 0)]),
    # Geen ATR 72 meer (user 21-12-2026: "just remove the atr plane i dont want it").
    # Politie (user 16-12-2026): de EC135 P2+ van de Dienst Luchtvaart (PH-PXD) met FLIR, zoeklicht (SX-16) en treden, zoals op
    # de foto's. FlightGear ec135 (Heiko Schulz, GPL v2). Geen Nederlandse lak in FlightGear: politie_ec135.py schildert hem
    # (blauw boven, wit onder, striping) op de witte textuur. Los: hoofdrotor (4 bladen, rechtsom van boven, mast 5 graden
    # voorover) en de fenestron.
    'EC135': dict(name='Airbus Helicopters EC135 P2+', group='Helikopter', dir='ec135/ec135', model='Models/ec135.xml', base='WhiteDefault.png',
                  skip=['rotor_disc', 'HEMS', 'particle', 'Rembrandt'], keep=['searchlight', 'sx16', 'flir'], light='searchlight_SX16_left.xml',
                  props={'sim/model/ec135/%s' % k: 1 for k in ('nose', 'FLIR', 'searchlight_left', 'windscreen', 'mirror', 'lowskid', 'standardstep',
                                                                'reardoorR', 'reardoorL', 'reardoor_winR', 'reardoor_winL')},
                  spin=[dict(name='Rotor', path='rotors/rotoranimation.xml', axis=(0, 0, 1), rpm=-395),
                        dict(name='Tail', objects=['Tblade'], center=(8.863155, -0.0975705, 0.8773625), axis=(0, 1, 0), rpm=3500)],
                  liveries=[('Politie', {'WhiteDefault.png': '../../../_lakken/EC135_Politie.png', 'Rotorblade.png': '../../../_lakken/EC135_Rotor.png'}, 0)]),
    'AW139': dict(name='Leonardo AW139', group='Helikopter', dir='aw139/aw139-main', model='Models/AW139.xml', base='defaultaw139ext.png',
                  skip=['Emergency_Floats', 'Floats'], keep=['flir', 'searchlight', 'winch', 'crochet', 'raft', 'wire_cutter'],
                  # op de grond: wielen uit, de veren half ingedrukt door het gewicht (user: "net wat lager ... net als op de foto")
                  pose={'gear/gear[%d]/%s' % (i, p): v for i in range(3) for p, v in (('position-norm', 1.0), ('compression-norm', 0.5))},
                  # op de foto van PH-PXZ (helis.com) zit de buik ~0,5 m boven de grond, de wielen vlak onder de romp
                  sink={'Gear0': 0.26, 'Gear1': 0.18, 'Gear2': 0.18},
                  light='SearchLight.xml',
                  props={'sim/model/aw139/FLIR': 1, 'sim/model/aw139/longnose': 1, 'sim/model/aw139/wirecutter': 1, 'sim/model/aw139/winch': 1,
                         'sim/model/aw139/searchlight_front': 1, 'sim/model/aw139/raft': 1},
                  spin=[dict(name='Rotor', path='main-rotor/mainrotor.xml', axis=(0, 0, 1), rpm=296),
                        dict(name='Tail', path='tailrotor/tailrotor.xml', axis=(0, 1, 0), rpm=1550)],
                  gear=[dict(name='Gear0', objects=['wheelFR', 'Cylinder', 'frntgear-upcyl', 'frntgear-lowercyl', 'lowerstrutf', 'upperstrutf'],
                             center=(-2.771, 0, -1.281), axis=(0, 1, 0), angle=98),
                        dict(name='Gear1', objects=['wheelL', 'lowerstrutl', 'upperstrutl'], center=(1.76, -1.36, -1.124), axis=(-1, 0, 0), angle=-90),
                        dict(name='Gear2', objects=['wheelR', 'lowerstrutr', 'upperstrutr'], center=(1.76, 1.36, -1.124), axis=(-1, 0, 0), angle=90)],
                  liveries=[('Politie', {'defaultaw139ext.png': '../../../_lakken/AW139_Politie.png'}, 0)]),
}
# delen die nooit mee moeten (stukjes van de naam van een deel of een bestand, kleine letters)
SKIP = ['interior', 'cockpit', 'flightdeck', 'panel', 'instrument', 'pilot', 'light', 'shadow', 'effect', 'wake', 'crank', 'hud', 'marker',
        'float', 'cargo-net', 'immat', 'registration', 'crew', 'passenger', 'seat', 'yoke', 'blur', 'disc', 'disk', 'smoke', 'contrail',
        'glow', 'beacon', 'strobe', 'tiedown', 'tie-down', 'chock', 'pitot-cover', 'cover', 'remove-before', 'walker', 'tablet', 'sound',
        'reflect', 'landing-light', 'rembrandt', 'procedural', 'fuel-truck', 'gpu', 'pushback', 'tug', 'damage', 'broken', 'crash', 'fire',
        'flame', 'exhaust-heat', 'heat-haze', 'pedestal', 'overhead', 'glareshield', 'switch', 'knob', 'lever', 'throttle', 'gauge']
# AC3D (FlightGear): x = naar achter, y = omhoog, z = links. FlightGear-model: x = naar achter, y = rechts, z = omhoog.
AC_TO_FG = Matrix(((1, 0, 0, 0), (0, 0, -1, 0), (0, 1, 0, 0), (0, 0, 0, 1)))
FG_TO_BLENDER = Matrix(((-1, 0, 0, 0), (0, -1, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1)))


def read_ac(path):
    """Lees een AC3D-bestand: materialen en een boom van objecten (naam, textuur, matrix, punten, vlakken, kinderen)."""
    with open(path, 'r', encoding='latin-1') as f:
        lines = f.read().split('\n')
    pos = [1]
    mats = []

    def nxt():
        while pos[0] < len(lines):
            line = lines[pos[0]].strip()
            pos[0] += 1
            if line:
                return line
        return None

    def read_object(first):
        o = dict(type=first.split()[1], name='', texture=None, rep=(1.0, 1.0), off=(0.0, 0.0), rot=Matrix.Identity(3), loc=Vector(),
                 crease=45.0, verts=[], surfs=[], kids=[])
        while True:
            line = nxt()
            if line is None:
                return o
            word = line.split()[0]
            if word == 'name':
                o['name'] = line[5:].strip().strip('"')
            elif word == 'data':
                n = int(line.split()[1])
                got = 0
                while got < n and pos[0] < len(lines):
                    got += len(lines[pos[0]]) + 1
                    pos[0] += 1
            elif word == 'texture':
                o['texture'] = line[8:].strip().strip('"')
            elif word == 'texrep':
                o['rep'] = tuple(float(v) for v in line.split()[1:3])
            elif word == 'texoff':
                o['off'] = tuple(float(v) for v in line.split()[1:3])
            elif word == 'rot':
                v = [float(x) for x in line.split()[1:10]]
                o['rot'] = Matrix((v[0:3], v[3:6], v[6:9])).transposed()
            elif word == 'loc':
                o['loc'] = Vector([float(x) for x in line.split()[1:4]])
            elif word == 'crease':
                o['crease'] = float(line.split()[1])
            elif word == 'numvert':
                for _ in range(int(line.split()[1])):
                    o['verts'].append(Vector([float(x) for x in nxt().split()[:3]]))
            elif word == 'numsurf':
                for _ in range(int(line.split()[1])):
                    flags, mat, refs = 0, 0, []
                    while True:
                        s = nxt().split()
                        if s[0] == 'SURF':
                            flags = int(s[1], 16)
                        elif s[0] == 'mat':
                            mat = int(s[1])
                        elif s[0] == 'refs':
                            for _ in range(int(s[1])):
                                r = nxt().split()
                                refs.append((int(r[0]), float(r[1]) if len(r) > 1 else 0.0, float(r[2]) if len(r) > 2 else 0.0))
                            break
                    o['surfs'].append((flags, mat, refs))
            elif word == 'kids':
                for _ in range(int(line.split()[1])):
                    o['kids'].append(read_object(nxt()))
                return o

    while True:
        line = nxt()
        if line is None:
            break
        if line.startswith('MATERIAL'):
            parts = line.split('"')
            v = parts[2].split()
            get = lambda key, n: [float(x) for x in v[v.index(key) + 1:v.index(key) + 1 + n]]
            mats.append(dict(name=parts[1], rgb=get('rgb', 3), trans=get('trans', 1)[0]))
        elif line.startswith('OBJECT'):
            return mats, read_object(line)
    return mats, None


def read_xml(path):
    """Een XML-bestand uit de download (geen vertrouwde bron): zonder DOCTYPE/ENTITY, anders overslaan."""
    try:
        text = open(path, 'r', encoding='utf-8', errors='replace').read()
        if '<!DOCTYPE' in text or '<!ENTITY' in text:
            return None
        return ET.fromstring(text)
    except ET.ParseError:
        return None


def resolve(path, here, aircraft):
    """Een pad uit een FlightGear-bestand: 'Aircraft/<map>/...' (vanaf de vliegtuigmap) of ten opzichte van het bestand."""
    p = path.strip().lstrip('/')
    if p.startswith('Aircraft/'):
        return os.path.normpath(os.path.join(aircraft, *p.split('/')[2:]))
    # naast het bestand, en anders vanaf de map van het vliegtuig (zo zoekt FlightGear ook)
    near = os.path.normpath(os.path.join(here, p))
    return near if os.path.exists(near) else os.path.normpath(os.path.join(aircraft, p))


def truth(e, props):
    """Een <condition> van FlightGear met de instellingen van dit toestel (props: pad -> waarde; wat er niet in staat is 0)."""
    tag = e.tag
    kids = list(e)
    if tag in ('condition', 'and'):
        return all(truth(k, props) for k in kids)
    if tag == 'or':
        return any(truth(k, props) for k in kids)
    if tag == 'not':
        return not truth(kids[0], props) if kids else True
    if tag == 'property':
        return bool(props.get((e.text or '').strip().lstrip('/'), 0))
    if tag in ('equals', 'less-than', 'greater-than', 'less-than-equals', 'greater-than-equals'):
        a = props.get((e.findtext('property') or '').strip().lstrip('/'), 0)
        b = (e.findtext('value') or '').strip()
        try:
            a, b = float(a), float(b)
        except (TypeError, ValueError):
            a, b = str(a), b
            return a == b if tag == 'equals' else False
        return {'equals': a == b, 'less-than': a < b, 'greater-than': a > b, 'less-than-equals': a <= b, 'greater-than-equals': a >= b}[tag]
    return True


def hidden_in(root, props):
    """Namen (delen en groepen) die bij deze instellingen niet te zien zijn: <animation><type>select</type> met een voorwaarde."""
    groups, hidden = {}, set()
    for a in root.findall('animation'):
        names = [(n.text or '').strip() for n in a.findall('object-name')]
        if a.findtext('name') and not a.findtext('type'):
            groups[a.findtext('name').strip()] = names
    for a in root.findall('animation'):
        if (a.findtext('type') or '').strip() != 'select':
            continue
        c = a.find('condition')
        if c is not None and not truth(c, props):
            for n in [(n.text or '').strip() for n in a.findall('object-name')]:
                hidden.add(n)
                hidden.update(groups.get(n, []))
    return hidden


def lookup(table, x):
    """Een <interpolation> van FlightGear: rechte lijnen tussen de punten, buiten de tabel het eerste of laatste punt."""
    pts = sorted(table)
    if x <= pts[0][0]:
        return pts[0][1]
    for (x0, y0), (x1, y1) in zip(pts, pts[1:]):
        if x <= x1:
            return y0 + (y1 - y0) * (x - x0) / max(x1 - x0, 1e-9)
    return pts[-1][1]


def poses_in(root, pose):
    """De draai- en schuifanimaties van een model in de stand van T['pose'] (eigenschap -> waarde; andere animaties blijven
    zoals ze zijn): [(namen, matrix in de assen van het model)], in de volgorde van het bestand (de latere werkt erna)."""
    groups = {}
    for a in root.findall('animation'):
        if a.findtext('name') and not a.findtext('type'):
            groups[a.findtext('name').strip()] = [(n.text or '').strip() for n in a.findall('object-name')]
    out = []
    for a in root.findall('animation'):
        kind = (a.findtext('type') or '').strip()
        prop = (a.findtext('property') or '').strip().lstrip('/')
        if kind not in ('rotate', 'translate') or prop not in pose:
            continue
        x = pose[prop]
        table = [(float(e.findtext('ind')), float(e.findtext('dep'))) for e in a.findall('interpolation/entry')]
        value = lookup(table, x) if table else x * float(a.findtext('factor') or 1) + float(a.findtext('offset-deg') or a.findtext('offset-m') or 0)
        c = a.find('center')
        center = Vector([float(c.findtext(k) or 0) for k in ('x-m', 'y-m', 'z-m')]) if c is not None else Vector()
        ax = a.find('axis')
        axis = Vector([float(ax.findtext(k) or 0) for k in ('x', 'y', 'z')]) if ax is not None else Vector((0, 0, 1))
        if axis.length < 1e-9:
            continue
        if kind == 'rotate':
            m = Matrix.Translation(center) @ Matrix.Rotation(math.radians(value), 4, axis.normalized()) @ Matrix.Translation(-center)
        else:
            m = Matrix.Translation(axis.normalized() * value)
        names = set()
        for n in [(n.text or '').strip() for n in a.findall('object-name')]:
            names.add(n)
            names.update(groups.get(n, []))
        out.append((names, m))
    return out


def parts_of(model, aircraft, T, fg=Matrix.Identity(4), part='Body', kept=False, hidden=frozenset(), stack=()):
    """Alle .ac-bestanden van een model (.ac of .xml met <model>-delen): [dict(path, fg = matrix in FlightGear-assen,
    part = welk los deel (Body, of een draaiend deel uit T['spin']), kept, hidden = namen die weg moeten, pivots)]."""
    low = model.lower().replace('\\', '/').split('/models/')[-1]
    keep = any(k in low for k in T.get('keep', []))
    if (not keep and any(k in low for k in SKIP + [s.lower() for s in T['skip']])) or model in stack or not os.path.isfile(model):
        return []
    for p in T.get('spin', []):
        if p.get('path') and p['path'] in model.replace('\\', '/'):
            part = p['name']
            PIVOTS[part] = fg.copy()
    if T.get('light') and T['light'] in model.replace('\\', '/'):
        PIVOTS['Searchlight'] = fg.copy()
    if model.lower().endswith('.ac'):
        return [dict(path=model, fg=fg, part=part, kept=kept or keep, hidden=hidden, poses=POSES.get(model, []))]
    root = read_xml(model)
    if root is None:
        return []
    here, out = os.path.dirname(model), []
    top = root.find('offsets')
    own = fg @ offset_matrix(top) if top is not None else fg
    mine = hidden_in(root, T.get('props', {}))
    if root.findtext('path'):
        POSES[resolve(root.findtext('path'), here, aircraft)] = poses_in(root, T.get('pose', {}))
        out += parts_of(resolve(root.findtext('path'), here, aircraft), aircraft, T, own, part, kept or keep, frozenset(mine), stack + (model,))
    for m in root.findall('model'):
        name = (m.findtext('name') or '').strip()
        low = name.lower()
        if name in mine or not m.findtext('path'):
            continue
        if m.find('condition') is not None and not truth(m.find('condition'), T.get('props', {})):
            continue
        if not any(k in low for k in T.get('keep', [])) and any(k in low for k in SKIP + [s.lower() for s in T['skip']]):
            continue
        o = m.find('offsets')
        out += parts_of(resolve(m.findtext('path'), here, aircraft), aircraft, T, own @ offset_matrix(o) if o is not None else own, part, kept or keep,
                        frozenset(), stack + (model,))
    return out


POSES = {}    # .ac-bestand -> zijn animaties in de stand van T['pose']
PIVOTS = {}   # draaiend deel -> matrix (FlightGear-assen) van zijn model: daar zit de as


def offset_matrix(o):
    """<offsets> van FlightGear: eerst pitch (om y), dan roll (om x), dan heading (om z), dan verschuiven."""
    f = lambda k: float(o.findtext(k) or 0)
    return (Matrix.Translation((f('x-m'), f('y-m'), f('z-m'))) @ Matrix.Rotation(math.radians(f('heading-deg')), 4, 'Z')
            @ Matrix.Rotation(math.radians(f('roll-deg')), 4, 'X') @ Matrix.Rotation(math.radians(f('pitch-deg')), 4, 'Y'))


def find_texture(name, here, aircraft):
    if not name:
        return None
    for p in (os.path.join(here, name), os.path.join(here, os.path.basename(name))):
        if os.path.isfile(p):
            return os.path.normpath(p)
    hits = glob.glob(os.path.join(aircraft, '**', os.path.basename(name)), recursive=True)
    return os.path.normpath(hits[0]) if hits else None


def build(kind):
    """Het model van een type als een object, oorsprong midden op de grond; geeft (object, maten, vakken)."""
    T = TYPES[kind]
    aircraft = os.path.join(DL, T['dir'])
    made, slots = [], {}   # slots: (textuurbestand of None, kleur, glas) -> materiaal

    def material(texfile, m):
        glass = m['trans'] > 0.2
        rgb = tuple(round(c, 3) for c in m['rgb'])
        key = (None if glass else texfile, (0.012, 0.016, 0.022) if glass else rgb, glass)
        if key not in slots:
            mat = bpy.data.materials.new('S%02d' % len(slots))
            mat.use_nodes = True
            bsdf = mat.node_tree.nodes['Principled BSDF']
            bsdf.inputs['Base Color'].default_value = (*key[1], 1)
            bsdf.inputs['Roughness'].default_value = 0.05 if glass else 0.35
            if key[0]:
                tex = mat.node_tree.nodes.new('ShaderNodeTexImage')
                tex.image = bpy.data.images.load(key[0], check_existing=True)
                if min(rgb) < 0.98:
                    mix = mat.node_tree.nodes.new('ShaderNodeMix')
                    mix.data_type, mix.blend_type = 'RGBA', 'MULTIPLY'
                    mix.inputs['Factor'].default_value = 1.0
                    mix.inputs[7].default_value = (*rgb, 1)
                    mat.node_tree.links.new(tex.outputs['Color'], mix.inputs[6])
                    mat.node_tree.links.new(mix.outputs[2], bsdf.inputs['Base Color'])
                else:
                    mat.node_tree.links.new(tex.outputs['Color'], bsdf.inputs['Base Color'])
            slots[key] = mat
        return slots[key]

    PIVOTS.clear()
    POSES.clear()
    files = parts_of(os.path.join(aircraft, T['model']), aircraft, T)
    gear_of = {n: g['name'] for g in T.get('gear', []) + [p for p in T.get('spin', []) if p.get('objects')] for n in g['objects']}
    gear_of.update({n: 'Body' for p in T.get('spin', []) for n in p.get('stay', [])})
    for entry in files:
        path, fg = entry['path'], entry['fg']
        mats, root = read_ac(path)
        if not root or not mats:
            continue
        here = os.path.dirname(path)

        def walk(o, parent, part, moved=frozenset()):
            low = o['name'].lower()
            # weg: precies die naam, of een stukje uit skip van het type of uit SKIP; behalve wat een woord uit keep heeft
            kept = any(k.lower() in low for k in T.get('keep', []))
            if o['name'] in T['skip'] or o['name'] in entry['hidden'] or (not kept and (any(k.lower() in low for k in T['skip'])
                                                                                        or (not entry['kept'] and any(k in low for k in SKIP)))):
                return
            part = gear_of.get(o['name'], part)
            world = parent @ Matrix.Translation(o['loc']) @ o['rot'].to_4x4()
            moved = moved | {i for i, (names, _) in enumerate(entry['poses']) if o['name'] in names}
            pose = Matrix.Identity(4)
            for i in sorted(moved):
                pose = entry['poses'][i][1] @ pose
            if o['verts'] and o['surfs']:
                to_b = FG_TO_BLENDER @ fg @ pose @ AC_TO_FG @ world
                verts = [to_b @ v for v in o['verts']]
                texfile = find_texture(o['texture'], here, aircraft)
                faces, uvs, mat_of, smooth, local = [], [], [], [], []
                for flags, mi, refs in o['surfs']:
                    idx = [r[0] for r in refs]
                    if flags & 0x0F or len(refs) < 3 or len(set(idx)) < 3 or max(idx) >= len(verts):
                        continue
                    mat = material(texfile, mats[min(mi, len(mats) - 1)])
                    if mat not in local:
                        local.append(mat)
                    faces.append(idx)
                    uvs.append([(r[1] * o['rep'][0] + o['off'][0], r[2] * o['rep'][1] + o['off'][1]) for r in refs])
                    mat_of.append(local.index(mat))
                    smooth.append(bool(flags & 0x10))
                if faces:
                    me = bpy.data.meshes.new(o['name'] or 'deel')
                    me.vertices.add(len(verts))
                    me.vertices.foreach_set('co', [c for v in verts for c in v])
                    me.loops.add(sum(len(f) for f in faces))
                    me.loops.foreach_set('vertex_index', [i for f in faces for i in f])
                    me.polygons.add(len(faces))
                    starts, s = [], 0
                    for f in faces:
                        starts.append(s)
                        s += len(f)
                    me.polygons.foreach_set('loop_start', starts)
                    me.polygons.foreach_set('material_index', mat_of)
                    me.polygons.foreach_set('use_smooth', smooth)
                    me.uv_layers.new(name='UVMap').data.foreach_set('uv', [c for f in uvs for p in f for c in p])
                    me.update(calc_edges=True)
                    for mat in local:
                        me.materials.append(mat)
                    if hasattr(me, 'set_sharp_from_angle'):
                        me.set_sharp_from_angle(angle=math.radians(max(1.0, min(89.0, o['crease']))))
                    ob = bpy.data.objects.new(o['name'] or 'deel', me)
                    ob['part'] = part
                    bpy.context.collection.objects.link(ob)
                    made.append(ob)
            for k in o['kids']:
                walk(k, world, part, moved)

        walk(root, Matrix.Identity(4), entry['part'])
    # Ingezakt op de veren: de wielen een stukje omhoog in de romp (T['sink'] per wiel, meter), dus romp en rotor lager
    for ob in made:
        up = T.get('sink', {}).get(ob['part'], 0.0)
        if up:
            ob.data.transform(Matrix.Translation((0, 0, up)))
    # De oorsprong midden onder het toestel (zonder de draaiende rotors; propellers tellen wel mee), op de grond
    still = [ob for ob in made if ob['part'] not in [p['name'] for p in T.get('spin', []) if not p.get('prop')]]
    co = np.array([v.co[:] for ob in still for v in ob.data.vertices])
    lo, hi = co.min(axis=0), co.max(axis=0)
    shift = Vector(((lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, lo[2]))
    for ob in made:
        ob.data.transform(Matrix.Translation(-shift))
    # Per los deel een object; zijn draaipunt en as in Blender-assen (meter, x vooruit, y links, z omhoog)
    pieces, pivots = {}, {}
    B3 = FG_TO_BLENDER.to_3x3()
    for p in T.get('spin', []):
        if p.get('objects'):
            # een draaiend deel binnen het hoofdmodel (de fenestron): draaipunt en as uit zijn animatie
            pivots[p['name']] = dict(kind='spin', rpm=p['rpm'], pivot=list(B3 @ Vector(p['center']) - shift), axis=list((B3 @ Vector(p['axis'])).normalized()))
        elif p['name'] in PIVOTS:
            m = PIVOTS[p['name']]
            pivots[p['name']] = dict(kind='spin', rpm=p['rpm'], pivot=list(B3 @ (m @ Vector(p.get('center', (0, 0, 0)))) - shift),
                                     axis=list((B3 @ (m.to_3x3() @ Vector(p['axis']))).normalized()))
    if 'Searchlight' in PIVOTS:
        # het zoeklicht: een socket waar de lamp zit, schuin naar voren omlaag (Unreal richt hem op wat de politie zoekt)
        pivots['Searchlight'] = dict(kind='light', pivot=list(B3 @ PIVOTS['Searchlight'].translation - shift), axis=list(Vector((0.5, 0, -0.87))))
    for g in T.get('gear', []):
        pivots[g['name']] = dict(kind='gear', angle=g['angle'], pivot=list(B3 @ Vector(g['center']) + Vector((0, 0, T.get('sink', {}).get(g['name'], 0.0))) - shift),
                                 axis=list((B3 @ Vector(g['axis'])).normalized()))
    count = len(made)
    if os.environ.get('GA_DEBUG'):
        for ob in made:
            c = np.array([v.co[:] for v in ob.data.vertices])
            print('GA deel %-28s %-6s x %6.2f..%6.2f  y %6.2f..%6.2f  z %6.2f..%6.2f' % (ob.name, ob['part'], *[v for d in range(3) for v in (c[:, d].min(), c[:, d].max())]))
    groups = {}
    for ob in made:
        groups.setdefault(ob['part'], []).append(ob)
    for name, group in sorted(groups.items()):
        bpy.ops.object.select_all(action='DESELECT')
        for ob in group:
            ob.select_set(True)
        bpy.context.view_layer.objects.active = group[0]
        if len(group) > 1:
            bpy.ops.object.join()
        piece = bpy.context.view_layer.objects.active
        piece.name = kind if name == 'Body' else '%s_%s' % (kind, name)
        piece['part'] = name
        pieces[name] = piece
    size = Vector(hi - lo)
    print('GA %s: %d delen uit %d bestanden, %d vlakken, %d vakken, lengte %.1f m, spanwijdte %.1f m, hoogte %.1f m, losse delen %s' % (
        kind, count, len(files), sum(len(p.data.polygons) for p in pieces.values()), len(slots), size.x, size.y, size.z,
        {k: [round(c, 2) for c in v['pivot']] for k, v in pivots.items()}))
    return pieces, pivots, size, slots


def fg_liveries(T, aircraft, textures):
    """De lakken van FlightGear: Models/Liveries/*.xml; <texture> = de hoofdtextuur, <iets-texture> = de textuur met 'iets' in de naam."""
    out = []
    for x in sorted(glob.glob(os.path.join(aircraft, 'Models', 'Liveries', '*.xml'))):
        name = re.sub(r'[^A-Za-z0-9]', '', os.path.splitext(os.path.basename(x))[0])
        if name.lower() in [n.lower() for n in T.get('not', [])]:
            continue
        root = read_xml(x)
        if root is None:
            continue
        swap = {}
        first = True
        for e in root.iter():
            if e.tag.endswith('texture') and e.text and e.text.strip().lower().endswith(('.png', '.rgb', '.jpg', '.dds')):
                file = find_texture(e.text.strip(), os.path.join(aircraft, 'Models'), aircraft)
                if e.tag == 'texture':
                    # de eerste <texture> is de romp (de PA-28 noemt daarna nog die van het paneel)
                    target = T['base'] if first else None
                    first = False
                else:
                    word = e.tag[:-len('-texture')].lower()
                    target = next((t for t in textures if word in t.lower()), None)
                if file and target and os.path.basename(file) != target:
                    swap[target] = os.path.relpath(file, os.path.join(aircraft, 'Models')).replace('\\', '/')
        # dezelfde textures als een eerdere lak (lakken die alleen binnen verschillen): niet nog eens
        if swap and all(swap != s for _, s, _ in out):
            out.append((name, swap, 0))
    return out


def shift_hue(src, dh, out):
    """Kopie van een textuur met de kleurtint verschoven: alleen gekleurde pixels (wit, grijs en zwart blijven)."""
    img = bpy.data.images.load(src, check_existing=True)
    w, h = img.size
    px = np.empty(w * h * 4, dtype=np.float32)
    img.pixels.foreach_get(px)
    px = px.reshape(-1, 4)
    r, g, b = px[:, 0], px[:, 1], px[:, 2]
    mx, mn = np.maximum(np.maximum(r, g), b), np.minimum(np.minimum(r, g), b)
    d = mx - mn
    sat = np.where(mx > 0, d / np.maximum(mx, 1e-6), 0)
    safe = np.maximum(d, 1e-6)
    hue = np.where(mx == r, ((g - b) / safe) % 6, np.where(mx == g, (b - r) / safe + 2, (r - g) / safe + 4)) / 6.0
    hue = (hue + dh) % 1.0
    k = lambda n: (n + hue * 6) % 6
    f = lambda n: mx - d * np.clip(np.minimum(k(n), 4 - k(n)), 0, 1)
    color = sat > 0.12
    for c, n in ((0, 5), (1, 3), (2, 1)):
        px[:, c] = np.where(color, f(n), px[:, c])
    save_png(px.ravel(), w, h, out)
    return out


def save_png(px, w, h, out):
    new = bpy.data.images.new(os.path.basename(out)[:-4], w, h, alpha=True)
    new.pixels.foreach_set(px)
    new.filepath_raw = out
    new.file_format = 'PNG'
    new.save()


def keep_texture(src, dst):
    """Een textuur naar Textures/: png en jpg zoals ze zijn, de rest (FlightGear .rgb, .dds) als png."""
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if src.lower().endswith(('.png', '.jpg', '.jpeg')) and os.path.splitext(src)[1].lower() == os.path.splitext(dst)[1].lower():
        shutil.copyfile(src, dst)
        return
    img = bpy.data.images.load(src, check_existing=True)
    px = np.empty(img.size[0] * img.size[1] * 4, dtype=np.float32)
    img.pixels.foreach_get(px)
    save_png(px, img.size[0], img.size[1], dst)


def png_name(path):
    return re.sub(r'[^A-Za-z0-9_.-]', '_', os.path.splitext(os.path.basename(path))[0]) + '.png'


def main():
    wanted = sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else list(TYPES)
    os.makedirs(WORK, exist_ok=True)
    info_file = os.path.join(HERE, 'ga.json')
    info = json.load(open(info_file)) if os.path.isfile(info_file) else {}
    sheet = []
    for kind in wanted:
        T = TYPES[kind]
        aircraft = os.path.join(DL, T['dir'])
        clear()
        for block in (bpy.data.meshes, bpy.data.materials, bpy.data.images):
            for b in list(block):
                if b.users == 0:
                    block.remove(b)
        pieces, pivots, size, slots = build(kind)
        jet = pieces['Body']
        # vakken en hun textures (een keer per type in Textures/<ICAO>/)
        if os.path.isdir(os.path.join(TEX, kind)):
            shutil.rmtree(os.path.join(TEX, kind))
        entry = dict(name=T['name'], group=T['group'], length=round(size.x, 2), span=round(size.y, 2), height=round(size.z, 2), slots={}, liveries={},
                     parts={k: dict(v, pivot=[round(c, 4) for c in v['pivot']], axis=[round(c, 5) for c in v['axis']]) for k, v in pivots.items()})
        used = {}
        for (texfile, rgb, glass), mat in slots.items():
            tex = None
            if texfile:
                tex = png_name(texfile)
                used[os.path.basename(texfile)] = tex
                keep_texture(texfile, os.path.join(TEX, kind, tex))
            entry['slots'][mat.name] = dict(tex=tex, rgb=list(rgb), glass=glass)
        liveries = list(T['liveries']) + (fg_liveries(T, aircraft, list(used)) if T.get('fg') else [])
        nodes = list({n for p in pieces.values() for m in p.data.materials for n in m.node_tree.nodes if n.type == 'TEX_IMAGE' and n.image})
        originals = {n: n.image for n in nodes}
        L = size.x
        for i, (livery, swap, dh) in enumerate(liveries):
            changed = {}
            for n in nodes:
                n.image = originals[n]
                base = os.path.basename(n.image.filepath)
                src = os.path.join(aircraft, 'Models', swap[base]) if base in swap else None
                if dh and base == T['base']:
                    src = shift_hue(src or bpy.path.abspath(n.image.filepath), dh, os.path.join(WORK, '%s_%s.png' % (kind, livery)))
                if src:
                    n.image = bpy.data.images.load(src, check_existing=True)
                    if base in used:
                        out = '%s__%s' % (livery, used[base])
                        if out not in changed.values():
                            keep_texture(src, os.path.join(TEX, kind, out))
                        changed[used[base]] = out
            entry['liveries'][livery] = changed
            name = 'GA_%s_%s' % (kind, livery)
            views = [('voor', (0.75 * L, -0.8 * L, 0.2 * L), (0, 0, 0.12 * L))]
            if i == 0:
                views += [('zij', (0.0, 1.3 * L, 0.12 * L), (0, 0, 0.12 * L)), ('achter', (-0.8 * L, 0.7 * L, 0.3 * L), (0, 0, 0.1 * L))]
            render_views(name, views, (640, 360), 32)
            if i == 0 and any(v['kind'] == 'gear' for v in pivots.values()):
                # wielen ingeklapt: zo draaien ze in Unreal na de start (ook om de draairichting te controleren)
                fold = lambda sign: [pieces[k].data.transform(Matrix.Translation(Vector(v['pivot'])) @ Matrix.Rotation(math.radians(sign * v['angle']), 4, Vector(v['axis']))
                                                              @ Matrix.Translation(-Vector(v['pivot']))) for k, v in pivots.items() if v['kind'] == 'gear' and k in pieces]
                fold(1)
                render_views(name + '_in', [('zij', (0.0, 1.3 * L, 0.0), (0, 0, 0.12 * L)), ('onder', (0.3 * L, 0.5 * L, -0.25 * L), (0, 0, 0.1 * L))], (640, 360), 32)
                fold(-1)
            sheet.append(os.path.join(ROOT, 'Saved', 'ATC', 'gse_%s_voor.png' % name))
            print('GA lak', name, changed)
        for n in nodes:
            n.image = originals[n]
        # Elk los deel een eigen glb met zijn draaipunt als oorsprong; de romp <ICAO>.glb
        for old in glob.glob(os.path.join(HERE, kind + '_*.glb')):
            os.remove(old)
        for part, piece in pieces.items():
            at = Vector(pivots[part]['pivot']) if part in pivots else Vector()
            piece.data.transform(Matrix.Translation(-at))
            bpy.ops.object.select_all(action='DESELECT')
            piece.select_set(True)
            out = os.path.join(HERE, (kind if part == 'Body' else '%s_%s' % (kind, part)) + '.glb')
            bpy.ops.export_scene.gltf(filepath=out, export_format='GLB', use_selection=True, export_apply=True, export_yup=True, export_image_format='NONE')
            piece.data.transform(Matrix.Translation(at))
        info[kind] = entry
        json.dump(info, open(info_file, 'w'), indent=1)
        print('GA', kind, out, len(entry['liveries']), 'lakken')

    # overzicht: alle lakken van deze ronde naast elkaar, 4 per rij
    cols, tw, th = 4, 640, 360
    rows = max(1, (len(sheet) + cols - 1) // cols)
    canvas = np.zeros((rows * th, cols * tw, 4), dtype=np.float32)
    for i, p in enumerate(sheet):
        img = bpy.data.images.load(p)
        px = np.empty(tw * th * 4, dtype=np.float32)
        img.pixels.foreach_get(px)
        r, c = rows - 1 - i // cols, i % cols
        canvas[r * th:(r + 1) * th, c * tw:(c + 1) * tw] = px.reshape(th, tw, 4)
    save_png(canvas.ravel(), cols * tw, rows * th, os.path.join(ROOT, 'Saved', 'ATC', 'gse_GA_lakken.png'))
    print('GA overzicht', len(sheet), 'lakken')


if __name__ == '__main__':
    main()
