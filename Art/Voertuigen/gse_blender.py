# Grondafhandeling (GSE) van Schiphol, gemodelleerd in Blender naar foto's (15-12-2026, stap 3 van het grondvoertuigenplan).
# Zelfde afspraken als vehicles_blender.py: x = vooruit, y = links, z = omhoog, meter; oorsprong = midden op de grond;
# materiaalnamen = de kleuren van import_vehicles.py. Per voertuig een rijdend model en, waar het werkt, een werkend model.
#   D:\blender.exe -b --factory-startup --python gse_blender.py -- [naam ...]
# Daarna import_vehicles.py (VEH_ONLY=Tankwagen,TankwagenWerk importeert alleen die). Voorbeelden: Saved/ATC/gse_<naam>_*.png.
# LOD: Unreal bouwt de modellen als Nanite (import_vehicles.py), dat maakt de lagere detailniveaus zelf.
import os
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from blender_parts import *   # noqa: F401,F403


# ---- hydrant-dispenser van KLM (Into-plane fuel services) op een DAF LF, 8 m, naar foto's op Schiphol ---------------------
# Korte KLM-blauwe cabine met de kroon en KLM op de deur; daarachter de bak met het werkplatform (reling, kroon voorop, gele en
# zwarte rand onderaan, gevaarborden); achterop een open blauw buizenframe met filtervaten, pomp en meter en de slanghaspel;
# oranje slangen laag langs de linkerkant; de aanvoerslang gaat bij het tanken naar de hydrantput.
def frame(mat, p0, p1, t=0.07):
    """Vierkante buis van het frame tussen twee punten langs een as."""
    box(mat, min(p0[0], p1[0]) - t / 2, max(p0[0], p1[0]) + t / 2, min(p0[1], p1[1]) - t / 2, max(p0[1], p1[1]) + t / 2,
        min(p0[2], p1[2]) - t / 2, max(p0[2], p1[2]) + t / 2)


def dispenser(working):
    f, b = 4.0, -4.0
    ax_f, ax_r, r = 2.8, -1.5, 0.45
    # wielen en chassis
    for s in (1, -1):
        wheel(ax_f, s * 0.98, r, 0.3)
        wheel(ax_r, s * 1.0, r, 0.26)
        wheel(ax_r, s * 0.73, r, 0.26)
        box('Zwart', b + 0.1, 3.6, s * 0.36, s * 0.48, 0.58, 0.86)          # langsliggers
        box('Zwart', ax_r - 0.62, ax_r + 0.62, s * 0.55, s * 1.17, 0.92, 0.97)   # spatbord achter
        box('Rubber', ax_r - 0.68, ax_r - 0.64, s * 0.58, s * 1.15, 0.16, 0.95)  # spatlap
    for x in (b + 0.3, -0.5, 1.9):
        box('Zwart', x - 0.05, x + 0.05, -0.48, 0.48, 0.62, 0.84)             # dwarsbalken

    day_cab(f, ax_f, 'KLMBlauw', 'Wit')

    # de bak met het werkplatform (achter de cabine)
    k0, k1, kz0, kz1 = -0.2, 2.12, 1.0, 2.05
    box('KLMBlauw', k0, k1, -1.16, 1.16, kz0, kz1)
    for s in (1, -1):
        y = s * 1.16
        for x in (k0, k1):
            frame('KLMBlauw', (x, y, kz0), (x, y, kz1))
        for z in (kz0, kz1):
            frame('KLMBlauw', (k0, y, z), (k1, y, z))
        for x in (0.55, 1.3):
            side_plate('Zwart', x, y, 1.6, 0.012, 0.9, s)                     # naden tussen de luiken
        n = 20
        for i in range(n):   # gele en zwarte schuine strepen onderaan
            x = k0 + (k1 - k0) * i / n
            w = (k1 - k0) / n
            x1 = min(x + w + 0.06, k1 - 0.01)
            side_poly('Geel' if i % 2 == 0 else 'Zwart', [(x, 1.04), (min(x + w, x1), 1.04), (x1, 1.15), (min(x + 0.06, x1 - 0.01), 1.15)], y, s, 0.006)
        side_plate('Zwart', 0.2, y, 1.72, 0.42, 0.32, s)                      # gevaarborden
        side_plate('Oranje', 0.2, y + s * 0.006, 1.72, 0.38, 0.28, s)
        text('Zwart', '30', 0.2, y + s * 0.012, 1.79, 0.09, s, 0.003)
        text('Zwart', '1863', 0.2, y + s * 0.012, 1.65, 0.09, s, 0.003)
        side_plate('Wit', 0.95, y, 1.6, 0.3, 0.3, s, 45)
        side_plate('Rood', 0.95, y + s * 0.006, 1.6, 0.27, 0.27, s, 45)
        text('Wit', '3', 0.95, y + s * 0.012, 1.53, 0.1, s, 0.003)
        side_plate('Wit', 1.6, y, 1.68, 0.34, 0.26, s)
        text('KLMBlauw', 'JET A-1', 1.6, y + s * 0.006, 1.66, 0.07, s, 0.003)
    # gereedschapskisten tussen de assen
    for s in (1, -1):
        box('Grijs', 0.0, 1.9, s * 0.82, s * 1.14, 0.42, 0.95)
        for x in (0.62, 1.26):
            side_plate('Zwart', x, s * 1.14, 0.68, 0.012, 0.45, s)
        cyl('Aluminium', (-0.6, s * 0.86, 0.7), (-0.15, s * 0.86, 0.7), 0.2, 16)   # luchtketels
    # werkplatform: omhoog als hij tankt (schaar eronder), reling met blauwe schoppanelen, kroon voorop
    lift = 1.5 if working else 0.0
    dz = kz1 + lift
    box('Grijs', k0, k1, -1.16, 1.16, dz, dz + 0.06)
    if working:
        for s in (1, -1):
            for xa, xb in ((k0 + 0.3, k1 - 0.3), (k1 - 0.3, k0 + 0.3)):
                cyl('Grijs', (xa, s * 0.95, kz1 + 0.05), (xb, s * 0.95, dz - 0.02), 0.06, 8)
    top = dz + 1.05
    for s in (1, -1):
        y = s * 1.14
        for x in (k0 + 0.03, (k0 + k1) / 2, k1 - 0.03):
            frame('KLMBlauw', (x, y, dz + 0.06), (x, y, top), 0.05)
        for z in (dz + 0.5, top):
            frame('KLMBlauw', (k0 + 0.03, y, z), (k1 - 0.03, y, z), 0.05)
        box('KLMBlauw', k0 + 0.05, k1 - 0.05, y - s * 0.01, y + s * 0.01, dz + 0.06, dz + 0.48, 0.0)   # schoppaneel
    for x in (k0 + 0.03, k1 - 0.03):
        for z in (dz + 0.5, top):
            frame('KLMBlauw', (x, -1.14, z), (x, 1.14, z), 0.05)
        box('KLMBlauw', x - 0.01, x + 0.01, -1.12, 1.12, dz + 0.06, dz + 0.48, 0.0)
    for s in (1, -1):
        logo('KLM', 'Wit', 1.0, s * 1.16, dz + 0.27, 0.34, s)
    disc('Zwart', 0.8, 0.0, dz + 0.22, 0.36, 0.3, 'z', 24)                   # afleverslang op de haspel
    disc('KLMBlauw', 0.8, 0.0, dz + 0.38, 0.4, 0.03, 'z', 24)

    # achterop: open buizenframe met de techniek
    r0, r1 = b + 0.06, k0 - 0.1
    box('Grijs', r0, r1, -1.15, 1.15, 0.98, 1.04)                            # vloer (rooster)
    posts = (r0 + 0.04, -2.7, ax_r + 0.0, r1 - 0.04)
    for s in (1, -1):
        y = s * 1.11
        for x in posts:
            frame('KLMBlauw', (x, y, 1.04), (x, y, 2.0))
        for z in (1.5, 2.0):
            frame('KLMBlauw', (r0 + 0.04, y, z), (r1 - 0.04, y, z))
    for x in (r0 + 0.04, r1 - 0.04):
        frame('KLMBlauw', (x, -1.11, 2.0), (x, 1.11, 2.0))
    disc('Aluminium', -0.85, 0.42, 1.6, 0.36, 1.1, 'z', 28)                   # filter/waterafscheider
    disc('Aluminium', -0.85, 0.42, 2.18, 0.26, 0.08, 'z', 24)
    disc('Aluminium', -0.85, -0.45, 1.5, 0.24, 0.9, 'z', 24)                  # filtermonitor
    box('KLMBlauw', -2.5, -1.7, -1.08, -0.15, 1.04, 1.85)                     # kast met pomp en meter
    box('Grijs', -2.4, -1.8, -1.09, -1.08, 1.3, 1.75, 0.0)
    box('Wit', -2.3, -1.9, -1.1, -1.09, 1.45, 1.68, 0.0)
    for x in (-3.0, -3.7):
        frame('KLMBlauw', (x, -0.75, 1.04), (x, -0.75, 2.45))                  # mast achterop voor de haspel en de slang
        frame('KLMBlauw', (x, 0.75, 1.04), (x, 0.75, 2.45))
        frame('KLMBlauw', (x, -0.75, 2.45), (x, 0.75, 2.45))
    frame('KLMBlauw', (-3.7, 0.0, 2.45), (-3.0, 0.0, 2.45))
    disc('Bruin', -2.1, 0.55, 1.35, 0.28, 0.5, 'x', 20)                       # pomp
    disc('Zwart', -3.35, 0.0, 1.5, 0.42, 1.3, 'y', 28)                        # slanghaspel
    for y in (-0.68, 0.68):
        disc('KLMBlauw', -3.35, y, 1.5, 0.5, 0.04, 'y', 28)
    tube_path('Oranjerood', [(-0.85, 0.42, 1.08), (-1.4, 0.42, 1.08), (-1.75, -0.2, 1.2)], 0.06)
    tube_path('Oranjerood', [(-0.85, -0.45, 1.9), (-0.85, -0.45, 2.05), (-2.9, -0.45, 2.05), (-3.1, -0.2, 1.9)], 0.05)
    tube_path('Oranjerood', [(-2.45, 0.3, 1.2), (-3.0, 0.3, 1.2), (-3.3, 0.3, 1.05)], 0.05)
    # oranje slangen laag langs de linkerkant, op beugels
    for z in (0.8, 0.92):
        cyl('Oranje', (b + 0.15, 1.2, z), (1.9, 1.2, z), 0.055, 12)
    for x in (b + 0.4, -2.3, -0.4, 1.0):
        box('Zwart', x - 0.03, x + 0.03, 1.08, 1.28, 0.72, 1.0, 0.0)
    if working:
        # aanvoerslang van linksachter naar de hydrantput, met het vlaggetje
        tube_path('Oranje', [(b + 0.15, 1.2, 0.86), (b - 0.35, 1.45, 0.7), (b - 0.8, 2.2, 0.25), (b - 1.1, 3.4, 0.1), (b - 1.15, 4.5, 0.1)], 0.08)
        box('Grijs', b - 1.35, b - 0.95, 4.45, 4.85, 0.0, 0.24, 0.02)
        box('Rood', b - 1.8, b - 0.5, 4.0, 5.3, 0.0, 0.01, 0.0)
        box('Wit', b - 1.7, b - 0.6, 4.1, 5.2, 0.0, 0.012, 0.0)
        box('Rood', b - 1.6, b - 0.7, 4.2, 5.1, 0.0, 0.014, 0.0)
        cyl('Zwart', (b - 1.65, 4.1, 0.0), (b - 1.65, 4.1, 1.1), 0.02, 6)
        side_plate('Rood', b - 1.45, 4.1, 0.95, 0.35, 0.3, 1)
    else:
        # de aanvoerarm opgeklapt tegen de achterkant
        tube_path('Oranje', [(b + 0.15, 1.2, 0.86), (b - 0.05, 0.9, 0.95), (b - 0.05, 0.9, 1.9), (b + 0.4, 0.9, 2.05)], 0.07)
    # achterkant: zwarte bumper met lampen en kenteken
    box('Zwart', b - 0.06, b + 0.1, -1.15, 1.15, 0.42, 0.78, 0.03)
    for s in (1, -1):
        box('Rood', b - 0.07, b - 0.05, s * 0.72, s * 1.05, 0.55, 0.7, 0.0)
        box('Oranje', b - 0.07, b - 0.05, s * 0.58, s * 0.71, 0.55, 0.7, 0.0)
    box('Wit', b - 0.075, b - 0.06, -0.26, 0.26, 0.48, 0.6, 0.0)
    text('Zwart', 'KL 614634', b - 0.075, 0.0, 0.54, 0.07, -1, 0.003, 'x')


# ---- kleine tankwagen voor de general aviation op Schiphol-Oost (K-platform), 7,3 m, op een DAF LF (22-12-2026) ------------
# Geen hydrant op Schiphol-Oost: de kleine vliegtuigen tanken uit een wagen met een eigen tank (zo'n 10.000 l). Wit, met een
# band in de kleur van de brandstof: Avgas 100LL wit op rood (de zuigermotoren), Jet A-1 wit op zwart (turboprops, jets en de
# DA42 met zijn dieselmotoren). Achterin de kast met pomp, meter en de slanghaspel; bij het werk de rolluiken open en de slang
# met het vulpistool naar de vleugel (links van de wagen). Geen merk: wie op Schiphol-Oost tankt weten we niet zeker.
def squash(o, zc, k):
    for v in o.data.vertices:
        v.co.z = zc + (v.co.z - zc) * k
    return o


def ga_refueller(avgas, working):
    f, b = 4.0, -3.3
    ax_f, ax_r, r = 2.8, -1.45, 0.45
    band, letters = ('Rood', 'Wit') if avgas else ('Zwart', 'Wit')
    fuel = 'AVGAS 100LL' if avgas else 'JET A-1'
    for s in (1, -1):
        wheel(ax_f, s * 0.98, r, 0.3)
        wheel(ax_r, s * 1.0, r, 0.26)
        wheel(ax_r, s * 0.73, r, 0.26)
        box('Zwart', b + 0.1, 3.6, s * 0.36, s * 0.48, 0.58, 0.86)                 # langsliggers
        box('Zwart', ax_r - 0.62, ax_r + 0.62, s * 0.55, s * 1.17, 0.92, 0.97)     # spatbord achter
        box('Rubber', ax_r - 0.68, ax_r - 0.64, s * 0.58, s * 1.15, 0.16, 0.95)    # spatlap
    for x in (b + 0.3, -0.5, 1.9):
        box('Zwart', x - 0.05, x + 0.05, -0.48, 0.48, 0.62, 0.84)                   # dwarsbalken
    day_cab(f, ax_f, 'Wit', None)
    for s in (1, -1):
        side_plate(band, 3.2, s * 1.15, 1.35, 1.6, 0.16, s)                       # band over de deur
        text(letters, 'AVGAS' if avgas else 'JET A-1', 3.2, s * 1.162, 1.35, 0.11, s, 0.003)

    # de tank: ovaal, gebolde kopse kanten, op twee zadels
    t0, t1, zc, ry, k = -2.3, 2.0, 1.66, 1.1, 0.66
    squash(disc('Wit', (t0 + t1) / 2, 0.0, zc, ry, t1 - t0, 'x', 48), zc, k)
    for x, d in ((t0 - 0.06, -1), (t1 + 0.06, 1)):
        squash(disc('Wit', x, 0.0, zc, ry - 0.06, 0.12, 'x', 48), zc, k)
        squash(disc('Wit', x + d * 0.08, 0.0, zc, ry - 0.3, 0.06, 'x', 40), zc, k)
    for x in (-1.6, 1.2):
        box('Zwart', x - 0.12, x + 0.12, -0.9, 0.9, 0.86, zc - ry * k + 0.12)         # zadels
    for s in (1, -1):
        y = s * ry
        box(band, t0 + 0.15, t1 - 0.15, y - s * 0.012, y + s * 0.006, zc - 0.17, zc + 0.17, 0.0)   # de band van de brandstof
        text(letters, fuel, (t0 + t1) / 2 + 0.2, y + s * 0.006, zc, 0.24, s, 0.004)
        for x in (t0 + 0.3, t1 - 0.3):
            box('Zwart', x - 0.015, x + 0.015, y - s * 0.02, y + s * 0.004, zc - 0.17, zc + 0.17, 0.0)
        # gevaarbord (oranje met de nummers) en het brandbaar-ruitje
        side_plate('Zwart', t1 - 0.5, y - s * 0.06, zc - 0.42, 0.42, 0.32, s)
        side_plate('Oranje', t1 - 0.5, y - s * 0.054, zc - 0.42, 0.38, 0.28, s)
        text('Zwart', '33' if avgas else '30', t1 - 0.5, y - s * 0.048, zc - 0.35, 0.09, s, 0.003)
        text('Zwart', '1203' if avgas else '1863', t1 - 0.5, y - s * 0.048, zc - 0.49, 0.09, s, 0.003)
        side_plate('Wit', t0 + 0.55, y - s * 0.06, zc - 0.42, 0.3, 0.3, s, 45)
        side_plate('Rood', t0 + 0.55, y - s * 0.054, zc - 0.42, 0.27, 0.27, s, 45)
        text('Wit', '3', t0 + 0.55, y - s * 0.048, zc - 0.49, 0.1, s, 0.003)
    # bovenop: mangaten, een loopbrug en een gele klapreling
    top = zc + ry * k
    for x in (-1.25, 0.0, 1.2):
        disc('Aluminium', x, 0.0, top + 0.03, 0.26, 0.1, 'z', 24)
        disc('Grijs', x, 0.0, top + 0.09, 0.2, 0.03, 'z', 20)
    box('Grijs', t0 + 0.2, t1 - 0.2, -0.32, 0.32, top - 0.02, top + 0.02, 0.0)
    for s in (1, -1):
        for x in (t0 + 0.25, -0.15, t1 - 0.25):
            cyl('Geel', (x, s * 0.4, top), (x, s * 0.4, top + 0.42), 0.025, 8)
        cyl('Geel', (t0 + 0.25, s * 0.4, top + 0.42), (t1 - 0.25, s * 0.4, top + 0.42), 0.025, 8)
    for z in (0.95, 1.25, 1.55, 1.85, 2.15):                                          # ladder achter de cabine
        cyl('Aluminium', (2.12, -0.55, z), (2.12, -0.25, z), 0.02, 6)
    for y in (-0.55, -0.25):
        cyl('Aluminium', (2.12, y, 0.9), (2.12, y, top + 0.1), 0.025, 6)

    # achterin: de kast met pomp, meter en haspel; rolluiken aan beide kanten (open als hij tankt, links)
    c0, c1 = b + 0.04, t0 - 0.12
    box('Wit', c0, c1, -1.15, 1.15, 0.95, 2.25)
    box(band, c0 - 0.006, c1 + 0.006, -1.16, 1.16, 2.04, 2.16, 0.0)
    for s in (1, -1):
        y = s * 1.15
        if working and s == 1:
            box('Zwart', c0 + 0.08, c1 - 0.08, y - 0.02, y + 0.004, 1.02, 2.06, 0.0)   # open: het donkere binnenwerk
            disc('Zwart', (c0 + c1) / 2, 0.75, 1.5, 0.42, 0.5, 'y', 28)               # de haspel
            for yy in (0.5, 1.0):
                disc('Grijs', (c0 + c1) / 2, yy, 1.5, 0.48, 0.03, 'y', 28)
            box('Grijs', c0 + 0.1, c0 + 0.35, 0.8, 1.1, 1.75, 2.0, 0.01)              # meter
            box('Wit', c0 + 0.13, c0 + 0.32, 1.1, 1.11, 1.8, 1.95, 0.0)
            box('Grijs', c0 + 0.08, c1 - 0.08, y - 0.02, y + 0.03, 2.0, 2.1, 0.0)     # het opgerolde luik
        else:
            box('Aluminium', c0 + 0.08, c1 - 0.08, y - 0.01, y + s * 0.012, 1.02, 2.06, 0.0)   # rolluik
            for z in (1.2, 1.4, 1.6, 1.8, 2.0):
                side_plate('Grijs', (c0 + c1) / 2, y + s * 0.012, z, c1 - c0 - 0.2, 0.012, s)
    # achterkant: bumper, lampen, kenteken, ladderopstap
    box('Zwart', b - 0.06, b + 0.1, -1.15, 1.15, 0.42, 0.78, 0.03)
    for s in (1, -1):
        box('Rood', b - 0.07, b - 0.05, s * 0.72, s * 1.05, 0.55, 0.7, 0.0)
        box('Oranje', b - 0.07, b - 0.05, s * 0.58, s * 0.71, 0.55, 0.7, 0.0)
    box('Wit', b - 0.075, b - 0.06, -0.26, 0.26, 0.48, 0.6, 0.0)
    text('Zwart', 'BX-284-T', b - 0.075, 0.0, 0.54, 0.07, -1, 0.003, 'x')
    front_plate('Zwart', b + 0.03, 0.0, 1.6, 0.42, 0.32, -1)                         # gevaarbord achterop
    front_plate('Oranje', b + 0.02, 0.0, 1.6, 0.38, 0.28, -1)
    text('Zwart', '33' if avgas else '30', b + 0.005, 0.0, 1.67, 0.09, -1, 0.003, 'x')
    text('Zwart', '1203' if avgas else '1863', b + 0.005, 0.0, 1.53, 0.09, -1, 0.003, 'x')
    if working:
        # de slang van de haspel naar links (de vleugel), met het vulpistool op 1,2 m
        x = (c0 + c1) / 2
        tube_path('Zwart', [(x, 1.15, 1.2), (x + 0.2, 1.6, 0.6), (x + 0.4, 2.4, 0.06), (x + 0.6, 4.0, 0.06), (x + 0.7, 4.8, 0.5), (x + 0.75, 5.2, 1.15)], 0.035)
        box('Grijs', x + 0.65, x + 0.85, 5.15, 5.45, 1.08, 1.22, 0.01)
        cyl('Aluminium', (x + 0.75, 5.4, 1.15), (x + 0.75, 5.6, 1.25), 0.02, 8)
        for dx, dy in ((-3.0, 2.2), (4.8, 2.2)):                                      # pionnen bij het tanken
            disc('Oranje', b + dx if dx < 0 else dx, dy, 0.02, 0.16, 0.04, 'z', 16)
            bm = bmesh.new()
            bmesh.ops.create_cone(bm, cap_ends=True, segments=16, radius1=0.12, radius2=0.03, depth=0.5)
            bmesh.ops.translate(bm, vec=Vector((b + dx if dx < 0 else dx, dy, 0.27)), verts=bm.verts)
            obj('pion', bm, 'Oranje')


# ---- platformbus van Schiphol: elektrisch, 12 m, wit met donker glas en de blauwe zwaai, naar foto's van bus 206 en 212 --------
# Deuren aan beide kanten (instappen bij het vliegtuig kan links en rechts), accu's op het dak, gele/oranje zwaailamp.
def platformbus():
    L, W, H = 12.0, 2.55, 3.05
    b, f = -L / 2, L / 2
    ax_f, ax_r, r = 3.25, -2.85, 0.5
    side = [(b, 0.36)] + arch(ax_r, 0.64, 0.36, 0.5) + arch(ax_f, 0.64, 0.36, 0.5) + [(f, 0.36), (f + 0.04, 0.9), (f + 0.02, 2.8), (f - 0.12, H), (b + 0.12, H), (b, 2.9)]
    profile(['Wit'], side, W, bevel=0.1, segments=4)
    for cx, half in ((ax_f, 0.82), (ax_r, 0.58)):
        box('Zwart', cx - 0.6, cx + 0.6, -half, half, 0.36, 1.12)   # wielkast dicht tussen de wielen
    for s in (1, -1):
        wheel(ax_f, s * 1.0, r, 0.3, 'Grijs')
        wheel(ax_r, s * 1.0, r, 0.26, 'Grijs')
        wheel(ax_r, s * 0.73, r, 0.26, 'Grijs')
    y_out = W / 2
    doors = ((f - 1.35, 1.2), (0.35, 1.3), (b + 1.55, 1.2))   # midden en breedte, voor naar achter
    for s in (1, -1):
        y = s * y_out
        out = y + s * 0.014
        # donkere ruitenband van voor tot achter, met de deuren erin
        glass_plate(b + 0.25, f - 0.2, y, 1.02, 2.78, s)
        for d, w in doors:
            dy = y + s * 0.02   # voor de blauwe zwaai langs
            glass_plate(d - w / 2, d + w / 2, dy, 0.42, 2.78, s)
            for x0, x1, z0, z1 in ((d - w / 2 - 0.05, d - w / 2, 0.4, 2.8), (d + w / 2, d + w / 2 + 0.05, 0.4, 2.8), (d - 0.025, d + 0.025, 0.4, 2.8),
                                   (d - w / 2, d + w / 2, 2.76, 2.82), (d - w / 2, d + w / 2, 0.4, 0.46), (d - w / 2, d + w / 2, 1.0, 1.04)):
                box('Zwart', x0, x1, dy + s * 0.014 - 0.006, dy + s * 0.014 + 0.008, z0, z1)
            box('Oranje', d - w / 2 + 0.05, d + w / 2 - 0.05, out - 0.004, out + 0.01, 2.83, 2.86)   # lampje boven de deur
        # stijlen tussen de ramen
        edges = [b + 0.25] + [v for d, w in doors for v in (d + w / 2 + 0.05, d - w / 2 - 0.05)][::-1] + [f - 0.2]
        edges = sorted(edges)
        for x0, x1 in zip(edges[0::2], edges[1::2]):
            n = max(1, round((x1 - x0) / 1.5))
            for k in range(1, n):
                x = x0 + (x1 - x0) * k / n
                box('Zwart', x - 0.03, x + 0.03, out - 0.006, out + 0.006, 1.02, 2.78)
        # de blauwe zwaai: laag bij de middendeur, naar achter omhoog tot over de ramen, met de witte ring en de tekst
        side_poly('Blauw', [(1.5, 0.45), (b + 0.2, 0.45), (b + 0.2, 2.45), (b + 1.2, 2.25), (-2.6, 1.75), (-1.2, 1.2), (0.2, 0.75)], y + s * 0.016, s, 0.008)
        side_poly('KLMBlauw', [(1.5, 0.45), (0.2, 0.75), (-1.2, 1.2), (-2.6, 1.75), (b + 1.2, 2.25), (b + 0.2, 2.45), (b + 0.2, 2.3), (b + 1.1, 2.08), (-2.7, 1.6), (-1.3, 1.06), (0.1, 0.62)], y + s * 0.026, s, 0.004)
        disc('Wit', b + 1.35, y + s * 0.028, 1.75, 0.42, 0.006, 'y', 32)
        disc('Blauw', b + 1.35, y + s * 0.032, 1.75, 0.35, 0.006, 'y', 32)
        text('Wit', 'Powered by Dutch windmills', -2.0, y + s * 0.026, 0.75, 0.15, s, 0.004)
        text('Wit', 'Schiphol', f - 2.7, y + s * 0.012, 2.62, 0.2, s, 0.004)
        text('Wit', '212', f - 0.5, y + s * 0.012, 2.62, 0.17, s, 0.004)
        box('Zwart', b + 0.3, f - 0.3, y - 0.01 * s, y + s * 0.006, 0.36, 0.42)   # rubber onderlangs
        box('Oranje', ax_f + 0.75, ax_f + 0.85, out - 0.004, out + 0.01, 0.55, 0.6)
        box('Oranje', ax_r - 0.85, ax_r - 0.75, out - 0.004, out + 0.01, 0.55, 0.6)
    # voorkant: grote voorruit, lichtkrant, lampen, spiegels
    bm = bmesh.new()
    vs = [bm.verts.new(p) for p in ((f + 0.05, -1.17, 1.0), (f + 0.05, 1.17, 1.0), (f + 0.035, 1.15, 2.52), (f + 0.035, -1.15, 2.52))]
    bm.faces.new(vs)
    obj('voorruit', bm, 'Glas')
    box('Zwart', f - 0.02, f + 0.035, -1.2, 1.2, 2.5, 2.86)
    text('Oranje', 'Schiphol', f + 0.04, 0.0, 2.68, 0.2, 1, 0.004, 'x')
    box('Zwart', f - 0.02, f + 0.05, -1.2, 1.2, 0.96, 1.02)
    for s in (1, -1):
        box('Lamp', f + 0.02, f + 0.055, s * 0.82, s * 1.12, 0.62, 0.78)
        box('Oranje', f + 0.02, f + 0.055, s * 1.12, s * 1.2, 0.62, 0.78)
        cyl('Zwart', (f - 0.05, s * 1.15, 2.86), (f + 0.5, s * 1.32, 2.78), 0.025, 8)   # spiegelarm (konijnenoren)
        cyl('Zwart', (f + 0.5, s * 1.32, 2.78), (f + 0.52, s * 1.32, 2.45), 0.025, 8)
        box('Zwart', f + 0.46, f + 0.58, s * 1.22, s * 1.42, 1.95, 2.48, 0.02)
        cyl('Zwart', (f + 0.06, s * 0.05, 1.05), (f + 0.06, s * 0.6, 1.55), 0.012, 6)   # ruitenwissers
    box('Grijs', f - 0.1, f + 0.08, -1.25, 1.25, 0.32, 0.55, 0.04)     # bumper
    box('Wit', f + 0.07, f + 0.09, -0.3, 0.3, 0.42, 0.52)               # nummerbord
    text('Zwart', '212', f + 0.09, 0.0, 0.47, 0.08, 1, 0.003, 'x')
    # achterkant
    box('Glas', b - 0.03, b + 0.01, -1.0, 1.0, 1.9, 2.65)
    box('Zwart', b - 0.04, b + 0.01, -1.1, 1.1, 2.68, 2.85)
    text('Oranje', 'Schiphol', b - 0.04, 0.0, 2.765, 0.12, -1, 0.003, 'x')
    for s in (1, -1):
        box('Rood', b - 0.04, b + 0.01, s * 0.95, s * 1.2, 0.7, 1.25)
        box('Oranje', b - 0.04, b + 0.01, s * 0.95, s * 1.2, 1.28, 1.42)
    box('Grijs', b - 0.08, b + 0.1, -1.25, 1.25, 0.32, 0.55, 0.04)
    box('Zwart', b - 0.02, b + 0.01, -0.8, 0.8, 0.9, 1.5)   # luik naar de techniek
    # dak: lange kap over de accu's met een schuine voorkant, airco achter, zwaailamp
    profile(['Wit'], [(-1.0, H - 0.02), (5.3, H - 0.02), (4.6, H + 0.32), (-0.8, H + 0.32)], 2.2, bevel=0.1, segments=4)
    for x in (0.0, 1.2, 2.4, 3.6):
        box('Grijs', x, x + 0.8, -0.7, 0.7, H + 0.32, H + 0.335, 0.0)   # roosters
    # donker glas om de voorhoeken heen (zoals de echte bus)
    for s in (1, -1):
        box('Glas', f - 0.32, f + 0.03, s * 1.1, s * 1.29, 1.0, 2.84, 0.06)
    box('Wit', -4.9, -2.3, -0.95, 0.95, H - 0.02, H + 0.26, 0.1, 3)
    for x in (-4.4, -3.6, -2.8):
        disc('Zwart', x, 0.0, H + 0.27, 0.28, 0.03, 'z', 20)   # ventilatoren
    beacon(4.9, 0.0, H)


# ---- afhandelaars op Schiphol (2026) -----------------------------------------------------------------------------------------
# Welke maatschappij bij wie hoort kiest GroundServiceSubsystem::LiveryOf (KLM en SkyTeam: KLM Ground Services, Emirates: dnata,
# de rest Swissport, Menzies, Aviapartner of dnata). Achtervoegsel van de modelnaam -> (lak, merk). Merk: ('logo', svg, kleur)
# = het logo van het vliegtuig; ('tekst', woord, kleur, accent); ('vlak', woord, kleur, vlakkleur) = tekst op een gekleurd vlak.
LIVERIES = {
    '': ('KLMBlauw', ('logo', 'KLM', 'Wit')),
    'Wit': ('Wit', ('logo', 'KLM', 'KLMBlauw')),
    'Swissport': ('Wit', ('tekst', 'swissport', 'Zwart', 'Rood')),
    'Menzies': ('Wit', ('vlak', 'menzies', 'Wit', 'Paars')),
    'Aviapartner': ('Wit', ('tekst', 'aviapartner', 'Blauw', 'Rood')),
    'dnata': ('Wit', ('tekst', 'dnata', 'Blauw', None)),
}


def brand(livery, x, y, z, height, side, face='y'):
    """Het merk van de afhandelaar, ongeveer 'height' meter hoog, midden op (x, z) op een zijkant (face 'x': voor/achter)."""
    kind, word, color, extra = (LIVERIES[livery][1] + (None,))[:4]
    if kind == 'logo':
        return logo(word, color, x, y, z, height, side, face)
    size = height * 0.7
    width = 0.55 * size * len(word)
    out = 0.0
    if kind == 'vlak':
        if face == 'x':
            box(extra, x, x + side * 0.012, y - width / 2 - 0.08, y + width / 2 + 0.08, z - height * 0.4, z + height * 0.4, 0.0)
        else:
            side_plate(extra, x, y, z, width + 0.16, height * 0.8, side)
        out = 0.012
    if face == 'x':
        text(color, word, x + side * out, y, z, size, side, 0.004, 'x')
    else:
        text(color, word, x, y + side * out, z, size, side, 0.004)
        if kind == 'tekst' and extra:
            ahead = -1 if side < 0 else 1          # de leesrichting loopt van voor naar achter op de linkerkant
            side_plate(extra, x + ahead * (width / 2 + size * 0.55), y, z, size * 0.6, size * 0.6, side, 45)


# ---- KLM-bagagetrekker met drie karren, naar foto's op Schiphol ------------------------------------------------------------
# Trekker: KLM-blauw, kleine cabine voor met veel glas en een open instap links, plat traanplaatdek achter met de kroon en
# "Baggage Services", zware zwarte bumpers. Karren: grijs stalen frame met een blauw dekzeil, dichte kopse kant met een geel
# label; bij de achterste is het zeil opzij opgerold en zie je de koffers.
def baggage_cart(x, open_side):
    c0, c1 = x - 1.5, x + 1.5
    for s in (1, -1):
        wheel(x - 1.0, s * 0.62, 0.22, 0.16, 'Grijs')
        wheel(x + 1.0, s * 0.62, 0.22, 0.16, 'Grijs')
    box('Grijs', c0, c1, -0.78, 0.78, 0.46, 0.6)                          # bak
    box('Zwart', c1, c1 + 0.62, -0.04, 0.04, 0.44, 0.52)                  # dissel
    disc('Zwart', c1 + 0.62, 0.0, 0.48, 0.06, 0.04, 'z', 10)
    for xx in (c0 + 0.03, c1 - 0.03):
        for s in (1, -1):
            frame('Grijs', (xx, s * 0.75, 0.6), (xx, s * 0.75, 1.75), 0.05)
    box('Grijs', c1 - 0.06, c1, -0.75, 0.75, 0.6, 1.75)                   # kopse kant voor (dicht)
    box('Geel', c1, c1 + 0.01, 0.3, 0.5, 1.38, 1.52, 0.0)                # label
    # dekzeil: dak licht bol, zijkanten tot halverwege of opgerold
    profile(['Zeil'], [(c0 - 0.02, 1.74), (c1 + 0.02, 1.74), (c1 + 0.02, 1.84), (c0 - 0.02, 1.84)], 1.62, bevel=0.06, segments=3)
    box('Zeil', c0 + 0.1, c1 - 0.1, -0.7, 0.7, 1.84, 1.9, 0.04)
    for s in (1, -1):
        if open_side and s < 0:
            cyl('Zeil', (c0, s * 0.8, 1.68), (c1, s * 0.8, 1.68), 0.08, 12)  # opgerold
            bags = ('Zwart', 'Rood', 'Blauw', 'Grijs', 'Bruin', 'Groen')
            for i in range(10):
                bx, bz = c0 + 0.15 + (i % 5) * 0.55, 0.6 + (0.42 if i >= 5 else 0.0)
                box(bags[(i * 7) % 6], bx, bx + 0.48, -0.6 + (i % 2) * 0.1, 0.35 + (i % 3) * 0.1, bz, bz + 0.38, 0.03)
        else:
            box('Zeil', c0, c1, s * 0.78, s * 0.8, 0.72, 1.76, 0.0)
            for xx in (c0 + 0.5, x, c1 - 0.5):
                box('Zeil', xx - 0.02, xx + 0.02, s * 0.79, s * 0.81, 0.72, 1.76, 0.0)   # plooien
        box('Zwart', c0, c1, s * 0.78, s * 0.8, 0.52, 0.58, 0.0)
    box('Zeil', c0 - 0.02, c0, -0.78, 0.78, 0.72, 1.76, 0.0)             # achter: zeil dicht


def baggage(livery=''):
    paint = LIVERIES[livery][0]
    tb, tf = 4.4, 7.2
    for s in (1, -1):
        wheel(4.95, s * 0.64, 0.3, 0.2)
        wheel(6.65, s * 0.64, 0.3, 0.2)
    box('Zwart', tb, tf, -0.76, 0.76, 0.22, 0.5)                           # chassis
    for x0, x1 in ((tb - 0.08, tb + 0.12), (tf - 0.12, tf + 0.08)):
        box('Zwart', x0, x1, -0.8, 0.8, 0.24, 0.56, 0.03)                   # bumpers
    box('Grijs', tb - 0.2, tb - 0.06, -0.06, 0.06, 0.4, 0.5)               # trekhaak
    box(paint, tb, tf, -0.76, 0.76, 0.48, 1.0, 0.05)
    box('Aluminium', tb + 0.02, 5.72, -0.74, 0.74, 1.0, 1.03)              # traanplaat
    for i in range(14):
        for j in range(6):
            box('Aluminium', tb + 0.1 + i * 0.09, tb + 0.15 + i * 0.09, -0.62 + j * 0.24, -0.6 + j * 0.24 + 0.05, 1.03, 1.04, 0.0)
    # cabine voor
    profile([paint], [(5.75, 1.0), (7.08, 1.0), (7.16, 1.08), (6.98, 1.92), (6.9, 2.02), (5.75, 2.02)], 1.5, bevel=0.06, segments=3)
    box(paint, 5.68, 6.98, -0.8, 0.8, 2.02, 2.1, 0.04)                # dak met een randje
    bm = bmesh.new()
    bm.faces.new([bm.verts.new(p) for p in ((7.17, -0.66, 1.15), (7.17, 0.66, 1.15), (7.0, 0.64, 1.88), (7.0, -0.64, 1.88))])
    obj('voorruit', bm, 'Glas')
    box('Glas', 5.73, 5.76, -0.68, 0.68, 1.22, 1.92, 0.0)                  # achterruit
    for s in (1, -1):
        y = s * 0.75
        side_poly('Glas', [(5.82, 1.22), (6.95, 1.22), (7.06, 1.9), (5.82, 1.9)], y, s, 0.008)   # grote zijruit
        if s > 0:
            side_poly('Glas', [(6.02, 1.05), (6.72, 1.05), (6.72, 1.22), (6.02, 1.22)], y, s, 0.008)   # deur tot onderaan
            for x in (5.98, 6.76):
                side_plate('Zwart', x, y + 0.008, 1.47, 0.03, 0.86, s)           # deurstijlen
            box('Grijs', 6.0, 6.75, y - 0.05, y + 0.06, 0.62, 0.68)          # opstap
        brand(livery, 5.0, s * 0.76, 0.79, 0.3, s)
        if livery in ('', 'Wit'):
            text(LIVERIES[livery][1][2], 'Baggage Services', 5.0, s * 0.76, 0.57, 0.075, s, 0.003)
    lights(tf + 0.08, tb - 0.08, 0.66, 0.58, 0.18, 0.09)
    beacon(6.4, 0.0, 2.1)
    for k, x in enumerate((2.4, -1.2, -4.8)):
        baggage_cart(x, k == 2)


# ---- KLM-pushback zonder trekstang (TBL), naar foto's op Schiphol -----------------------------------------------------------
# Lage KLM-blauwe U-vorm: twee armen naar achter met de grote wielen, daartussen de klem voor het neuswiel (zwart, gele
# kussens); voor een brede lage cabine met rondom glas en een dakraam, rood-witte bumperhoeken, oranje zwaailampen op de hoeken.
def shifted(o, dy):
    for v in o.data.vertices:
        v.co.y += dy
    return o


def tug(length, half, livery=''):
    paint = LIVERIES[livery][0]
    b, f = -length / 2, length / 2
    arm = 0.95 if half > 2.0 else 0.8          # breedte van een arm
    r = 0.55 if half > 2.0 else 0.47           # wielen
    xr, xf = b + 0.85, f - 1.15                 # achteras in de armen, vooras onder de cabine
    cab0 = f - 2.6
    top = 1.35 if half > 2.0 else 1.2        # bovenkant van de armen en de voorbak (boven de wielkasten)
    for s in (1, -1):
        yc = s * (half - arm / 2)
        side = [(b, 0.5)] + arch(xr, r + 0.07, 0.3, r) + [(cab0 + 0.2, 0.3), (cab0 + 0.2, top), (b + 0.35, top), (b, top - 0.25)]
        shifted(profile([paint], side, arm, bevel=0.1, segments=4), yc)
        wheel(xr, s * (half - arm / 2), r, 0.42)
        brand(livery, (xr + cab0) / 2 + 0.2, s * half, top / 2 + 0.12, 0.45, s)
        box('Rood', b - 0.02, b + 0.01, yc - 0.3, yc + 0.3, 0.62, 0.74, 0.0)        # achterlicht op de arm
    # de klem voor het neuswiel tussen de armen
    inner = half - arm
    box('Zwart', b + 0.6, cab0 + 0.2, -inner, inner, 0.22, 0.32)
    for s in (1, -1):
        box('Zwart', b + 0.3, cab0, s * (inner - 0.35), s * (inner - 0.05), 0.32, 0.78, 0.03)
        box('Geel', b + 1.2, b + 1.6, s * (inner - 0.38), s * (inner - 0.3), 0.4, 0.75, 0.02)   # kussen
        cyl('Grijs', (b + 1.6, s * (inner - 0.2), 0.7), (cab0 - 0.2, s * (inner - 0.2), 0.95), 0.07, 10)   # cilinder
    box('Zwart', cab0 - 0.3, cab0 + 0.1, -inner, inner, 0.3, 0.95, 0.03)                # schot voor de klem
    # voorkant: lage brede bak met de vooras, cabine met rondom glas
    front = [(cab0, 0.3)] + arch(xf, r + 0.07, 0.3, r) + [(f - 0.1, 0.3), (f, 0.42), (f + 0.02, top), (cab0, top)]
    profile([paint], front, 2 * half, bevel=0.1, segments=4)
    for s in (1, -1):
        wheel(xf, s * (half - arm / 2), r, 0.42)
    box('Zwart', xf - 0.65, xf + 0.65, -(half - arm) + 0.05, (half - arm) - 0.05, 0.3, top - 0.1)   # tussen de voorwielen
    c0, c1, cw = f - 1.75, f - 0.15, half - 0.2
    lift = top - 1.1                                                                   # de cabine staat op de voorbak
    box(paint, c0, c1, -cw, cw, top, top + 0.2, 0.04)                             # onderrand van de cabine
    for s in (1, -1):
        side_poly('Glas', [(c0 + 0.05, (1.3 + lift)), (c1 - 0.05, (1.3 + lift)), (c1 - 0.2, (2.0 + lift)), (c0 + 0.05, (2.0 + lift))], s * cw, s, 0.01)
        for x0, z0, x1, z1 in ((c0, (1.3 + lift), c0, (2.05 + lift)), (c1 - 0.02, (1.3 + lift), c1 - 0.2, (2.02 + lift))):
            cyl(paint, (x0, s * cw, z0), (x1, s * cw, z1), 0.04, 8)                 # stijlen
        beacon(c0 + 0.1, s * (cw - 0.15), (2.07 + lift))
        cyl('Zwart', (c1 - 0.15, s * cw, (1.95 + lift)), (c1 + 0.35, s * (cw + 0.35), (1.9 + lift)), 0.02, 6)   # spiegelarm
        box('Zwart', c1 + 0.3, c1 + 0.4, s * (cw + 0.28), s * (cw + 0.42), (1.5 + lift), (1.92 + lift), 0.02)
    bm = bmesh.new()
    bm.faces.new([bm.verts.new(p) for p in ((c1 + 0.01, -cw + 0.08, (1.32 + lift)), (c1 + 0.01, cw - 0.08, (1.32 + lift)), (c1 - 0.18, cw - 0.1, (1.98 + lift)), (c1 - 0.18, -cw + 0.1, (1.98 + lift)))])
    obj('voorruit', bm, 'Glas')
    box('Glas', c0 - 0.02, c0 + 0.01, -cw + 0.1, cw - 0.1, (1.35 + lift), (1.98 + lift), 0.0)              # achterruit
    box(paint, c0 - 0.05, c1 - 0.12, -cw - 0.05, cw + 0.05, (2.0 + lift), (2.08 + lift), 0.03)       # dak
    box('Glas', c0 + 0.4, c1 - 0.5, -0.5, 0.5, (2.08 + lift), (2.1 + lift), 0.0)                         # dakraam
    # bumper: rood-wit op de hoeken, lampen, geel kenteken
    box('Zwart', f - 0.05, f + 0.12, -half, half, 0.3, 0.6, 0.03)
    for s in (1, -1):
        for i in range(4):
            y0 = s * (half - 0.05 - i * 0.2)
            box('Rood' if i % 2 == 0 else 'Wit', f + 0.12, f + 0.13, min(y0, y0 - s * 0.2), max(y0, y0 - s * 0.2), 0.33, 0.57, 0.0)
        box('Lamp', f + 0.02, f + 0.04, s * (half - 1.25), s * (half - 0.95), 0.75, 0.9, 0.0)
        box('Oranje', f + 0.02, f + 0.04, s * (half - 0.95), s * (half - 0.85), 0.75, 0.9, 0.0)
    box('Geel', f + 0.12, f + 0.135, -0.3, 0.3, 0.38, 0.52, 0.0)
    text('Zwart', 'KL 21 000', f + 0.135, 0.0, 0.45, 0.08, 1, 0.003, 'x')
    brand(livery, f + 0.02, 0.0, 0.85, 0.22, 1, 'x')


# ---- bagageband (transportband) naar het ruim, naar foto's van KLM op Schiphol ----------------------------------------------
# Lage onderwagen met 4 wielen in de lak van de afhandelaar, een lange schuine band (zwarte mat, gele leuningen bovenaan) die
# voor omhoog naar de ruimdeur gaat en achter bijna op de grond ligt, open bestuurdersplek links naast de band.
def tilted_box(mat, x0, x1, y0, y1, z0, z1, px, pz, angle, bevel=None):
    """Blok dat om een as dwars door het voertuig (y) door (px, pz) 'angle' graden omhoog gekanteld is (voorkant omhoog)."""
    o = box(mat, x0, x1, y0, y1, z0, z1, bevel)
    a = math.radians(angle)
    for v in o.data.vertices:
        dx, dz = v.co.x - px, v.co.z - pz
        v.co.x, v.co.z = px + dx * math.cos(a) - dz * math.sin(a), pz + dx * math.sin(a) + dz * math.cos(a)
    return o


def belt_loader(livery=''):
    paint = LIVERIES[livery][0]
    b, f = -3.0, 3.0
    for x in (-2.1, 2.1):
        for s in (1, -1):
            wheel(x, s * 0.78, 0.3, 0.2)
    box(paint, b, f, -0.68, 0.68, 0.32, 0.85)                                  # onderwagen
    for x0, x1 in ((b - 0.08, b + 0.1), (f - 0.1, f + 0.08)):
        box('Zwart', x0, x1, -0.72, 0.72, 0.3, 0.55, 0.03)
    for x in (-2.1, 2.1):
        for s in (1, -1):
            box('Zwart', x - 0.4, x + 0.4, s * 0.62, s * 0.92, 0.6, 0.66)       # spatborden
    for s in (1, -1):
        brand(livery, -0.6, s * 0.68, 0.6, 0.3, s)
    lights(f + 0.08, b - 0.08, 0.6, 0.55, 0.16, 0.08)
    # band: van achter (x -4.2, laag) naar voor (x 4.5, hoog), 13 graden
    px, pz, ang = -4.2, 0.55, 13.0
    yb0, yb1 = -0.62, 0.22
    tilted_box(paint, px, 4.5, yb0, yb1, pz - 0.14, pz, px, pz, ang)          # bak van de band
    tilted_box('Rubber', px + 0.05, 4.45, yb0 + 0.08, yb1 - 0.08, pz, pz + 0.02, px, pz, ang, 0.0)   # mat
    for i in range(int((4.45 - px - 0.05) / 0.35)):
        x = px + 0.15 + i * 0.35
        tilted_box('Zwart', x, x + 0.03, yb0 + 0.08, yb1 - 0.08, pz + 0.02, pz + 0.035, px, pz, ang, 0.0)   # nokken
    for y in (yb0 - 0.03, yb1 + 0.03):
        tilted_box(paint, px, 4.5, y - 0.03, y + 0.03, pz - 0.14, pz + 0.12, px, pz, ang)   # zijranden
    disc('Grijs', px, (yb0 + yb1) / 2, pz - 0.05, 0.1, yb1 - yb0, 'y', 12)    # rol achter
    # gele leuningen langs het bovenste deel
    a = math.radians(ang)
    up = lambda x, h: (px + (x - px) * math.cos(a) - h * math.sin(a), 0.0, pz + (x - px) * math.sin(a) + h * math.cos(a))
    for y in (yb0 - 0.05, yb1 + 0.05):
        pts = []
        for x in (0.6, 1.9, 3.2, 4.4):
            p0, p1 = up(x, 0.12), up(x, 0.95)
            cyl('Geel', (p0[0], y, p0[2]), (p1[0], y, p1[2]), 0.025, 8)
            pts.append((p1[0], y, p1[2]))
        cyl('Geel', pts[0], pts[-1], 0.025, 8)
        q0, q1 = up(0.6, 0.55), up(4.4, 0.55)
        cyl('Geel', (q0[0], y, q0[2]), (q1[0], y, q1[2]), 0.02, 8)
    # steunen van de onderwagen naar de band
    for x, h in ((0.2, 0.0), (2.4, 0.0)):
        top = up(x, -0.14)
        for s in (-0.5, 0.1):
            cyl('Grijs', (x - 0.3, s, 0.85), (top[0], s, top[2]), 0.05, 10)
    # bestuurdersplek links naast de band: stoel, stuur, beugel
    box('Zwart', 0.9, 1.4, 0.32, 0.68, 0.85, 1.0, 0.03)
    box('Zwart', 0.85, 0.95, 0.32, 0.68, 1.0, 1.45, 0.03)
    cyl('Zwart', (1.85, 0.5, 0.95), (1.75, 0.5, 1.25), 0.03, 8)
    disc('Zwart', 1.72, 0.5, 1.28, 0.17, 0.03, 'x', 16)
    box(paint, 1.8, 2.3, 0.28, 0.68, 0.85, 1.05, 0.03)                         # dashboard
    for x in (0.75, 2.25):
        cyl(paint, (x, 0.66, 0.85), (x, 0.66, 2.0), 0.03, 8)                  # beugel
    cyl(paint, (0.75, 0.66, 2.0), (2.25, 0.66, 2.0), 0.03, 8)
    beacon(2.25, 0.66, 2.0)


# ---- containerlader (lower deck loader) naar foto's op Schiphol ------------------------------------------------------------
# Lage onderwagen met 4 kleine wielen, achter een groot platform met rollen op een schaar, voor een brugplatform dat tot de
# ruimdeur komt met de cabine aan de rechterkant en een gele leuning links. 'lift': hoeveel beide platforms omhoog staan.
def roller_deck(x0, x1, deck, hw):
    box('Grijs', x0 + 0.05, x1 - 0.05, -hw + 0.08, hw - 0.08, deck - 0.06, deck - 0.03, 0.0)
    x = x0 + 0.15
    while x < x1 - 0.1:
        for y in (-0.78, 0.78):
            cyl('Aluminium', (x, y - 0.68, deck), (x, y + 0.68, deck), 0.035, 8)
        x += 0.3


def loader(lift, livery=''):
    paint = LIVERIES[livery][0]
    deck, hw, zl = 1.0 + lift, 1.65, 0.72
    # onderwagen
    box(paint, -4.4, 4.3, -1.25, 1.25, 0.35, zl)
    for s in (1, -1):
        box(paint, -2.6, 2.1, s * 1.25, s * 1.6, 0.4, 0.74)                       # zijbak tussen de wielen
        brand(livery, -0.25, s * 1.6, 0.57, 0.26, s)
        for x in (-3.2, 2.8):
            wheel(x, s * 1.42, 0.32, 0.24)
    box('Zwart', 4.3, 4.45, -1.3, 1.3, 0.35, 0.6, 0.03)                            # bumpers
    box('Zwart', -4.55, -4.4, -1.3, 1.3, 0.35, 0.6, 0.03)
    lights(4.45, -4.55, 0.45, 1.05, 0.2, 0.08)
    for x in (-4.05, 3.95):                                                        # steunpoten, uit bij het werk
        for s in (1, -1):
            foot = 0.04 if lift else 0.3
            cyl('Zwart', (x, s * 1.1, zl), (x, s * 1.1, foot + 0.04), 0.06, 10)
            disc('Zwart', x, s * 1.1, foot + 0.02, 0.14, 0.04, 'z', 12)
    # achterplatform op een schaar
    box(paint, -4.35, 1.1, -hw, hw, deck - 0.24, deck - 0.03)
    roller_deck(-4.35, 1.1, deck, hw)
    for s in (1, -1):
        box('Geel', -4.35, 1.1, s * (hw - 0.07), s * hw, deck - 0.03, deck + 0.14, 0.01)   # geleiders
    box('Geel', -4.35, -4.25, -hw, hw, deck - 0.03, deck + 0.3, 0.01)                   # aanslag achter
    zh = deck - 0.24
    for s in (1, -1):
        cyl('Zwart', (-3.7, s * 0.95, zl + 0.02), (0.4, s * 0.95, zh - 0.02), 0.06, 8)
        cyl('Zwart', (-3.7, s * 0.95, zh - 0.02), (0.4, s * 0.95, zl + 0.02), 0.06, 8)
    cyl('Grijs', (-2.3, 0.0, zl), (-1.2, 0.0, (zl + zh) / 2), 0.08, 10)                 # hefcilinder
    cyl('Chroom', (-1.2, 0.0, (zl + zh) / 2), (-0.3, 0.0, zh), 0.045, 10)
    # brugplatform voor
    box(paint, 1.25, 4.3, -hw, hw, deck - 0.24, deck - 0.03)
    roller_deck(1.25, 4.3, deck, hw)
    box('Rubber', 4.3, 4.42, -hw + 0.1, hw - 0.1, deck - 0.2, deck + 0.03, 0.02)        # stootrand tegen de romp
    for i in range(int(2 * hw / 0.3)):
        y = -hw + 0.15 + i * 0.3
        box('Geel' if i % 2 else 'Zwart', 4.42, 4.44, y - 0.15, y + 0.15, deck - 0.2, deck - 0.05, 0.0)   # streepjes
    for s in (1, -1):
        cyl('Zwart', (1.5, s * 0.95, zl + 0.02), (4.0, s * 0.95, zh - 0.02), 0.06, 8)
        cyl('Zwart', (1.5, s * 0.95, zh - 0.02), (4.0, s * 0.95, zl + 0.02), 0.06, 8)
    for x in (1.4, 2.75, 4.1):                                                     # gele leuning links op de brug
        cyl('Geel', (x, hw - 0.04, deck), (x, hw - 0.04, deck + 1.0), 0.025, 8)
    for z in (0.5, 1.0):
        cyl('Geel', (1.4, hw - 0.04, deck + z), (4.1, hw - 0.04, deck + z), 0.025, 8)
    # cabine rechts op de brug
    c0, c1, y0, y1 = 2.0, 3.6, -2.25, -1.6
    box(paint, c0, c1, y0, y1, deck - 0.32, deck + 0.85, 0.04)
    box('Glas', c0 + 0.04, c1 - 0.04, y0 + 0.03, y1 - 0.03, deck + 0.85, deck + 1.75, 0.0)
    for x in (c0 + 0.03, c1 - 0.03):
        for y in (y0 + 0.03, y1 - 0.03):
            cyl(paint, (x, y, deck + 0.85), (x, y, deck + 1.75), 0.035, 8)
    box(paint, c0 - 0.03, c1 + 0.03, y0 - 0.03, y1 + 0.03, deck + 1.75, deck + 1.85, 0.03)
    beacon(c0 + 0.25, (y0 + y1) / 2, deck + 1.85)
    brand(livery, (c0 + c1) / 2, y0, deck + 0.42, 0.34, -1)
    if lift:
        # een LD3-container op het achterplatform, met de schuine kant naar buiten
        d = deck + 0.04
        profile(['Aluminium'], [(-3.8, d), (-2.24, d), (-1.79, d + 0.6), (-1.79, d + 1.63), (-3.8, d + 1.63)], 1.53, bevel=0.02, segments=2)
        for s in (1, -1):
            text('Zwart', 'AKE 12408 KL', -2.9, s * 0.766, d + 1.35, 0.09, s, 0.003)


# ---- KLM Catering Services hoogwerker, naar een foto op Schiphol (777 aan de gate) -------------------------------------------
# Blauwe dagcabine, witte bak met het logo en "Catering Services" op een zwarte schaar, voor een platform met gele leuningen
# dat tijdens het rijden opgeklapt tegen de bak staat. 'lift': hoeveel de bak omhoog staat.
def catering(lift):
    f, b, ax_f, ax_r, r = 4.0, -4.1, 2.8, -2.4, 0.45
    floor = 1.25 + lift
    for s in (1, -1):
        wheel(ax_f, s * 0.98, r, 0.3)
        wheel(ax_r, s * 1.0, r, 0.26)
        wheel(ax_r, s * 0.73, r, 0.26)
        box('Zwart', b + 0.1, 3.6, s * 0.36, s * 0.48, 0.58, 0.86)                 # langsliggers
        box('Zwart', ax_r - 0.62, ax_r + 0.62, s * 0.55, s * 1.17, 0.92, 0.97)     # spatbord
        box('Rubber', ax_r - 0.68, ax_r - 0.64, s * 0.58, s * 1.15, 0.16, 0.95)    # spatlap
        for z in (0.42, 0.7):
            box('Aluminium', ax_r + 0.6, ax_f - 0.6, s * 1.08, s * 1.14, z, z + 0.08, 0.01)   # zijbeschermer
        for x in (ax_r + 0.8, 0.3, ax_f - 0.8):
            box('Grijs', x - 0.03, x + 0.03, s * 0.48, s * 1.08, 0.72, 0.78, 0.0)
    day_cab(f, ax_f, 'KLMBlauw', 'Wit')
    box('Zwart', b - 0.05, b + 0.1, -1.1, 1.1, 0.42, 0.6, 0.02)                    # stootbalk achter
    lights(f + 0.1, b - 0.05, 0.62, 0.95, 0.2, 0.1)
    box('Grijs', b, 1.95, -1.1, 1.1, 0.88, 1.05)                                   # onderframe van de schaar
    # schaar
    zt = floor - 0.16
    for s in (1, -1):
        y = s * 0.82
        cyl('Zwart', (b + 0.5, y, 1.08), (1.4, y, zt), 0.09, 8)
        cyl('Zwart', (b + 0.5, y, zt), (1.4, y, 1.08), 0.09, 8)
    cyl('Grijs', (-2.2, 0.0, 1.08), (-1.0, 0.0, (1.08 + zt) / 2), 0.1, 10)          # hefcilinder
    cyl('Chroom', (-1.0, 0.0, (1.08 + zt) / 2), (0.0, 0.0, zt), 0.055, 10)
    if lift:
        for x in (b + 0.25, 1.7):                                                  # steunpoten
            for s in (1, -1):
                cyl('Zwart', (x, s * 1.02, 0.9), (x, s * 1.02, 0.06), 0.06, 10)
                disc('Zwart', x, s * 1.02, 0.03, 0.14, 0.04, 'z', 12)
    # bak
    box('Grijs', b - 0.02, 1.97, -1.24, 1.24, floor - 0.16, floor + 0.12, 0.02)     # onderrand
    box('Wit', b, 1.95, -1.22, 1.22, floor + 0.12, floor + 2.45, 0.04)
    box('Grijs', b - 0.02, 1.97, -1.24, 1.24, floor + 2.42, floor + 2.5, 0.02)      # dakrand
    for s in (1, -1):
        y = s * 1.22
        ahead = 1 if s < 0 else -1                                                # leesrichting op deze kant (in x)
        logo('KLM', 'KLMBlauw', -1.05 - ahead * 1.7, y, floor + 1.45, 0.62, s)
        text('KLMBlauw', 'Catering Services', -1.05 + ahead * 0.45, y, floor + 1.32, 0.24, s, 0.004)
        for x in (b + 0.1, 1.85):
            box('Rubber', x - 0.1, x + 0.1, s * 1.2, s * 1.26, floor - 0.1, floor + 0.35, 0.02)   # stootblokken
    box('Zwart', b - 0.02, b, -0.01, 0.01, floor + 0.2, floor + 2.3, 0.0)          # achterdeuren
    for z in (floor + 0.6, floor + 1.9):
        for s in (1, -1):
            box('Grijs', b - 0.04, b, s * 0.85, s * 1.0, z, z + 0.08, 0.0)         # scharnieren
    logo('KLM', 'KLMBlauw', b - 0.005, 0.0, floor + 1.9, 0.35, -1, 'x')
    beacon(1.6, 0.0, floor + 2.5)
    # platform voor (naar de deur van het toestel)
    if lift:
        box('Zwart', 1.95, 1.97, -0.75, 0.75, floor + 0.05, floor + 2.05, 0.0)    # open deur van de bak
        box('Aluminium', 1.95, 4.45, -1.15, 1.15, floor - 0.12, floor, 0.02)
        box('Rubber', 4.45, 4.55, -1.1, 1.1, floor - 0.12, floor + 0.08, 0.02)
        for s in (1, -1):
            box('KLMBlauw', 1.95, 4.45, s * 1.1, s * 1.15, floor, floor + 0.25, 0.01)   # schoprand
            for x in (2.05, 3.25, 4.4):
                cyl('Geel', (x, s * 1.12, floor + 0.25), (x, s * 1.12, floor + 1.1), 0.028, 8)
            for z in (0.65, 1.1):
                cyl('Geel', (2.05, s * 1.12, floor + z), (4.4, s * 1.12, floor + z), 0.028, 8)
        for s in (1, -1):
            cyl('Zwart', (2.1, s * 0.9, floor - 0.12), (2.3, s * 0.9, 2.86), 0.05, 8)   # steun op de cabine
    else:
        box('Aluminium', 1.96, 2.1, -1.15, 1.15, floor + 0.02, floor + 2.4, 0.02)  # opgeklapt platform
        for z in (floor + 0.6, floor + 1.5):
            box('Geel', 2.1, 2.14, -1.1, 1.1, z, z + 0.05, 0.0)


# ---- follow-me van Schiphol: VW Amarok dubbele cabine, geel met zwarte blokken, nummer in een blauw rondje, lichtbalk ---------
def followme():
    W, b, f, back = 1.95, -2.62, 2.62, -0.38
    ax_f, ax_r = 1.6, -1.5
    profile(['Geel', 'Glas'], [(back, 0.45), (f, 0.45), (f, 0.95), (f - 0.15, 1.08), (f - 1.05, 1.17), (f - 1.7, 1.78), (back + 0.1, 1.82), (back, 1.74)],
            W, belt=1.12, taper=0.1, bevel=0.08, segments=3, glass_above=1.15)
    box('Geel', back + 0.12, f - 1.73, -W / 2 * 0.9 + 0.02, W / 2 * 0.9 - 0.02, 1.76, 1.83, 0.02)   # dak
    # open laadbak
    box('Zwart', b + 0.05, back, -W / 2 + 0.05, W / 2 - 0.05, 0.45, 0.72)
    box('Zwart', b + 0.06, back, -W / 2 + 0.06, W / 2 - 0.06, 0.72, 0.76, 0.0)                   # bodem
    for s in (1, -1):
        box('Geel', b, back, s * (W / 2 - 0.06), s * W / 2, 0.45, 1.08, 0.02)                    # zijwanden
    box('Geel', b, b + 0.06, -W / 2, W / 2, 0.45, 1.08, 0.02)                                     # klep
    box('Aluminium', back - 0.75, back - 0.02, -W / 2 + 0.07, W / 2 - 0.07, 0.76, 1.22, 0.03)     # kist
    # zwarte blokken op de zijkanten en de klep (twee rijen), niet over de wielkasten
    sq = 0.33
    for s in (1, -1):
        for row, z in enumerate((0.46 + sq / 2, 0.46 + sq * 1.5)):
            col, x = 0, b + sq / 2
            while x < (f - 0.1 if row == 0 else f - 1.2):
                near = min(abs(x - ax_f), abs(x - ax_r)) < 0.55
                if (col + row) % 2 == 0 and not (row == 0 and near):
                    side_plate('Zwart', x, s * W / 2, z, sq, sq, s)
                col, x = col + 1, x + sq
        for ax in (ax_f, ax_r):
            box('Zwart', ax - 0.52, ax + 0.52, s * (W / 2 - 0.02), s * (W / 2 + 0.04), 0.62, 0.8, 0.03)   # wielkastrand
        disc('Blauw', 0.95, s * (W / 2 + 0.016), 0.8, 0.21, 0.01, 'y', 24)                         # nummer op de deur
        text('Wit', 'C5', 0.95, s * (W / 2 + 0.022), 0.73, 0.17, s, 0.004)
    for i in range(int(W / sq)):
        y = -W / 2 + sq / 2 + i * sq + (W - int(W / sq) * sq) / 2
        for row, z in enumerate((0.46 + sq / 2, 0.46 + sq * 1.5)):
            if (i + row) % 2 == 0:
                box('Zwart', b - 0.012, b, y - sq / 2, y + sq / 2, z - sq / 2, z + sq / 2, 0.0)
    # neus en achterkant
    box('Zwart', f - 0.14, f + 0.06, -0.93, 0.93, 0.36, 0.62, 0.04)
    box('Zwart', b - 0.08, b + 0.1, -0.93, 0.93, 0.36, 0.5, 0.04)
    box('Zwart', f - 0.01, f + 0.015, -0.6, 0.6, 0.64, 0.92)                                     # grille
    for z in (0.7, 0.8):
        box('Chroom', f + 0.01, f + 0.02, -0.58, 0.58, z, z + 0.03, 0.0)
    lights(f - 0.06, b - 0.01, 0.88, 0.72, 0.3, 0.1)
    # lichtbalk en bord op het dak
    box('Zwart', 0.15, 0.45, -0.78, 0.78, 1.83, 1.9, 0.02)
    for s in (1, -1):
        box('Oranje', 0.17, 0.43, s * 0.25, s * 0.68, 1.9, 1.97, 0.02)
        beacon(0.3, s * 0.74, 1.9)
    box('Zwart', -0.12, 0.08, -0.55, 0.55, 1.9, 2.18, 0.02)
    text('Geel', 'FOLLOW ME', 0.085, 0.0, 2.04, 0.15, 1, 0.004, 'x')
    text('Geel', 'FOLLOW ME', -0.125, 0.0, 2.04, 0.15, -1, 0.004, 'x')
    for x in (ax_f, ax_r):
        for s in (1, -1):
            wheel(x, s * 0.84, 0.39, 0.26)


# ---- dienstauto's: grote SUV (VW Touareg) met echte wielkasten ----------------------------------------------------------------
def suv_body(paint, W=1.94, L=4.8):
    """Carrosserie en wielen; geeft (b, f, ax_f, ax_r) terug."""
    b, f = -L / 2, L / 2
    ax_f, ax_r, r = f - 0.95, b + 1.0, 0.38
    pts = [(b, 0.45)] + arch(ax_r, r + 0.07, 0.42, 0.42) + arch(ax_f, r + 0.07, 0.42, 0.42) + \
          [(f, 0.45), (f, 0.88), (f - 0.12, 1.02), (f - 1.0, 1.13), (f - 1.75, 1.66), (b + 0.25, 1.72), (b + 0.05, 1.4), (b, 1.1)]
    profile([paint, 'Glas'], pts, W, belt=1.13, taper=0.12, bevel=0.08, segments=3, glass_above=1.15)
    box(paint, b + 0.29, f - 1.78, -W / 2 * 0.88 + 0.02, W / 2 * 0.88 - 0.02, 1.66, 1.74, 0.02)   # dak
    for s in (1, -1):
        box(paint, -0.12, 0.0, s * (W / 2 * 0.88) - 0.025, s * (W / 2 * 0.88) + 0.025, 1.13, 1.68)   # B-stijl
        box('Zwart', ax_r + 0.5, ax_f - 0.5, s * (W / 2) - 0.02, s * (W / 2) + 0.03, 0.42, 0.52)     # dorpel
        for ax in (ax_f, ax_r):
            wheel(ax, s * 0.83, r, 0.25)
    box('Zwart', f - 0.14, f + 0.05, -0.92, 0.92, 0.38, 0.62, 0.04)
    box('Zwart', b - 0.05, b + 0.14, -0.92, 0.92, 0.38, 0.62, 0.04)
    box('Zwart', f - 0.01, f + 0.015, -0.55, 0.55, 0.64, 0.84)     # grille
    for z in (0.7, 0.77):
        box('Chroom', f + 0.01, f + 0.02, -0.53, 0.53, z, z + 0.025, 0.0)
    lights(f - 0.06, b + 0.03, 0.86, 0.7, 0.32, 0.12)
    return b, f, ax_f, ax_r


def roof_rack(x0, x1, z, half):
    for s in (1, -1):
        box('Zwart', x0, x1, s * half - 0.03, s * half + 0.03, z, z + 0.06, 0.01)
    for x in (x0 + 0.1, (x0 + x1) / 2, x1 - 0.1):
        box('Zwart', x - 0.025, x + 0.025, -half, half, z + 0.06, z + 0.1, 0.0)


def havendienst():
    """Airport Authority van Schiphol: gele Touareg, blauw-oranje schuine band, AUTHORITY en P3 op de deur, rek met lampen."""
    W = 1.94
    b, f, ax_f, ax_r = suv_body('Geel', W)
    for s in (1, -1):
        y = s * W / 2
        x, i = ax_r + 0.5, 0
        while x + 0.3 < ax_f - 0.5:
            side_poly('Blauw' if i % 2 == 0 else 'Oranje', [(x, 0.54), (x + 0.15, 0.54), (x + 0.3, 0.82), (x + 0.15, 0.82)], y, s)
            x, i = x + 0.15, i + 1
        text('Blauw', 'AUTHORITY', 0.05, y, 0.96, 0.13, s, 0.004)
        text('Blauw', 'P3', ax_f, y, 0.98, 0.17, s, 0.004)
    roof_rack(b + 0.5, f - 1.9, 1.74, 0.66)
    box('Zwart', f - 2.15, f - 1.95, -0.7, 0.7, 1.84, 1.9, 0.02)                 # lichtbalk
    for s in (1, -1):
        box('Oranje', f - 2.13, f - 1.97, s * 0.2, s * 0.62, 1.9, 1.96, 0.02)
        cyl('Zwart', (b + 0.6, s * 0.4, 1.84), (b + 0.6, s * 0.4, 2.35), 0.008, 6)   # antennes
    beacon(b + 0.8, 0.0, 1.84)


def marechaussee():
    """Koninklijke Marechaussee op Schiphol: donkerblauwe SUV met rood-witte schuine strepen voor, blauwe lichtbalk."""
    W = 1.94
    b, f, ax_f, ax_r = suv_body('Donkerblauw', W)
    for s in (1, -1):
        y = s * W / 2
        x, i = ax_r + 0.45, 0
        while x + 0.55 < ax_f - 0.4:
            side_poly('Wit' if i % 2 == 0 else 'Oranjerood', [(x, 0.54), (x + 0.2, 0.54), (x + 0.55, 1.08), (x + 0.35, 1.08)], y, s)
            x, i = x + 0.2, i + 1
        text('Wit', 'MARECHAUSSEE', ax_r, y, 1.0, 0.1, s, 0.004)
    box('Zwart', f - 2.15, f - 1.9, -0.72, 0.72, 1.74, 1.8, 0.02)                 # lichtbalk
    for s in (1, -1):
        box('Blauwlicht', f - 2.13, f - 1.92, s * 0.15, s * 0.68, 1.8, 1.88, 0.02)
    box('Lamp', f - 2.13, f - 1.92, -0.14, 0.14, 1.8, 1.86, 0.01)
    box('Wit', f + 0.012, f + 0.02, -0.4, 0.4, 0.92, 1.0, 0.0)                    # streep op de neus


def onderhoud():
    """Onderhoudsbus (KLM Engineering & Maintenance): witte bestelbus met het blauwe logo, zwaailicht."""
    L, W = 5.9, 2.0
    b, f = -L / 2, L / 2
    ax_f, ax_r, r = f - 0.95, b + 1.35, 0.36
    pts = [(b, 0.42)] + arch(ax_r, r + 0.07, 0.42, 0.42) + arch(ax_f, r + 0.07, 0.42, 0.42) + \
          [(f, 0.42), (f, 0.95), (f - 0.55, 1.15), (f - 1.25, 2.05), (f - 1.6, 2.5), (b + 0.05, 2.5), (b, 2.42)]
    profile(['Wit', 'Glas'], pts, W, belt=1.18, taper=0.03, bevel=0.07, glass_above=None)
    bm = bmesh.new()
    vs = [bm.verts.new((x + 0.03, y, z + 0.02)) for x, y, z in ((f - 0.62, -0.88, 1.22), (f - 0.62, 0.88, 1.22), (f - 1.5, 0.86, 2.38), (f - 1.5, -0.86, 2.38))]
    bm.faces.new(vs)
    obj('voorruit', bm, 'Glas')
    for s in (1, -1):
        y = s * W / 2
        glass_plate(f - 2.35, f - 1.45, y * 0.985, 1.25, 2.2, s)
        box('Zwart', ax_r + 0.5, ax_f - 0.5, y - 0.01, y + 0.02 * s, 0.55, 0.68)       # stootstrip
        box('Zwart', b + 2.9, b + 2.92, y - 0.01, y + 0.012 * s, 0.6, 2.3, 0.0)        # schuifdeur
        logo('KLM', 'KLMBlauw', -0.6, y, 1.75, 0.55, s)
        text('KLMBlauw', 'Engineering & Maintenance', -0.6, y, 1.2, 0.13, s, 0.004)
        for x in (ax_f, ax_r):
            wheel(x, s * 0.86, r, 0.24)
    box('Glas', b - 0.012, b + 0.004, -0.88, 0.88, 1.55, 2.25)
    box('Zwart', b - 0.013, b - 0.008, -0.01, 0.01, 0.55, 2.35, 0.0)               # achterdeuren
    box('Zwart', f - 0.08, f + 0.06, -0.97, 0.97, 0.38, 0.62, 0.03)
    box('Zwart', b - 0.06, b + 0.08, -0.97, 0.97, 0.38, 0.6, 0.03)
    box('Zwart', f - 0.02, f + 0.015, -0.55, 0.55, 0.72, 0.92)
    lights(f - 0.02, b, 0.85, 0.72, 0.3, 0.14)
    roof_rack(b + 0.4, f - 1.9, 2.5, 0.8)
    beacon(f - 1.75, 0.0, 2.5)


# ---- de-icing op Schiphol: lichtgele vrachtwagen, tank, knikarm met een gesloten gele cabine ---------------------------------
def deicer(working):
    f, b, ax_f, ax_r, r = 4.0, -4.4, 2.8, -2.2, 0.45
    for s in (1, -1):
        wheel(ax_f, s * 0.98, r, 0.3)
        wheel(ax_r, s * 1.0, r, 0.26)
        wheel(ax_r, s * 0.73, r, 0.26)
        box('Zwart', b + 0.1, 3.6, s * 0.36, s * 0.48, 0.58, 0.86)
        box('Zwart', ax_r - 0.62, ax_r + 0.62, s * 0.55, s * 1.17, 0.92, 0.97)
        box('Rubber', ax_r - 0.68, ax_r - 0.64, s * 0.58, s * 1.15, 0.16, 0.95)
    day_cab(f, ax_f, 'Lichtgeel', None)
    # tank met afgeronde hoeken, typeplaatjes van de vloeistof
    box('Lichtgeel', b, 1.95, -1.2, 1.2, 1.0, 2.65, 0.15, 4)
    box('Zwart', b, 1.95, -1.21, 1.21, 0.95, 1.05, 0.02)
    for s in (1, -1):
        y = s * 1.2
        side_plate('Oranje', -0.4, y, 1.85, 0.7, 0.3, s)
        text('Zwart', 'TYPE I', -0.4, y + s * 0.012, 1.8, 0.14, s, 0.003)
        side_plate('Groen', 0.6, y, 1.85, 0.7, 0.3, s)
        text('Wit', 'TYPE IV', 0.6, y + s * 0.012, 1.8, 0.14, s, 0.003)
        text('Zwart', 'DE-ICING', -2.4, y, 1.75, 0.3, s, 0.004)
        box('Grijs', -3.8, -2.9, s * 1.2, s * 1.26, 1.15, 1.6, 0.02)                    # kastje voor de handspuit
    for i in range(8):                                                                 # gestreepte achterkant
        y = -1.2 + 0.15 + i * 0.3
        box('Rood' if i % 2 else 'Wit', b - 0.02, b, y - 0.15, y + 0.15, 1.0, 1.3, 0.0)
    for z in (1.4, 1.75, 2.1, 2.45):
        box('Grijs', b - 0.12, b - 0.08, 0.7, 1.0, z, z + 0.04, 0.0)                    # ladder
    for y in (0.7, 1.0):
        box('Grijs', b - 0.12, b - 0.08, y - 0.02, y + 0.02, 1.3, 2.7, 0.0)
    lights(f + 0.1, b - 0.03, 0.62, 0.95, 0.2, 0.1)
    # draaikrans met de knikarm
    tx, tz = -3.3, 2.65
    disc('Grijs', tx, 0.0, tz + 0.12, 0.6, 0.24, 'z', 24)
    box('Lichtgeel', tx - 0.45, tx + 0.45, -0.4, 0.4, tz + 0.24, tz + 0.75, 0.06)
    p0 = (tx, 0.0, tz + 0.6)
    if working:
        p1 = (tx + 2.6, 0.0, tz + 4.8)
        p2 = (tx + 7.6, 0.0, tz + 6.2)
    else:
        p1 = (tx + 3.0, 0.0, tz + 0.45)
        p2 = (tx + 3.7, 0.0, tz + 0.75)
    cyl('Wit', p0, p1, 0.17, 8)
    cyl('Wit', p1, p2, 0.13, 8)
    disc('Grijs', p1[0], 0.0, p1[2], 0.22, 0.5, 'y', 16)                               # knik
    mid = ((p0[0] + p1[0]) / 2, 0.0, (p0[2] + p1[2]) / 2)
    cyl('Grijs', (tx + 0.4, 0.0, tz + 0.7), (mid[0], -0.22, mid[2]), 0.08, 8)          # hefcilinder
    # cabine aan het eind
    cx, cz = p2[0], p2[2]
    box('Geel', cx, cx + 1.3, -0.6, 0.6, cz - 0.55, cz, 0.04)
    box('Glas', cx + 0.03, cx + 1.33, -0.62, 0.62, cz, cz + 0.75, 0.0)
    for x in (cx + 0.04, cx + 1.26):
        for y in (-0.58, 0.58):
            cyl('Geel', (x, y, cz), (x, y, cz + 0.75), 0.03, 6)
    box('Geel', cx - 0.02, cx + 1.35, -0.64, 0.64, cz + 0.75, cz + 0.85, 0.03)
    beacon(cx + 0.3, 0.0, cz + 0.85)
    cyl('Zwart', (cx + 1.3, 0.3, cz - 0.3), (cx + 1.75, 0.3, cz - 0.45), 0.05, 8)     # spuitmond
    box('Lamp', cx + 1.3, cx + 1.33, -0.5, -0.3, cz - 0.2, cz - 0.1, 0.0)


# ---- grondstroomkar (GPU) en pion ----------------------------------------------------------------------------------------------
def gpu():
    box('Wit', -1.15, 1.15, -0.68, 0.68, 0.45, 1.55, 0.05)
    box('Zwart', -1.2, 1.2, -0.72, 0.72, 0.38, 0.48, 0.02)
    for s in (1, -1):
        for x in (-0.65, 0.65):
            for i in range(6):
                box('Grijs', x - 0.35, x + 0.35, s * 0.68, s * 0.69, 0.85 + i * 0.1, 0.89 + i * 0.1, 0.0)   # roosters
        text('KLMBlauw', '400 Hz', 0.0, s * 0.68, 1.4, 0.1, s, 0.003)
    disc('Zwart', -1.25, 0.0, 1.05, 0.35, 0.18, 'x', 20)                         # kabelhaspel
    disc('Grijs', -1.25, 0.0, 1.05, 0.12, 0.22, 'x', 12)
    cyl('Zwart', (-1.3, 0.0, 0.7), (-1.6, 0.25, 0.1), 0.03, 6)
    box('Geel', 1.15, 1.17, -0.4, 0.4, 1.2, 1.45, 0.0)                           # bedieningspaneel
    cyl('Zwart', (1.15, 0.0, 0.45), (2.2, 0.0, 0.42), 0.035, 8)                   # dissel
    disc('Zwart', 2.2, 0.0, 0.42, 0.08, 0.03, 'z', 12)
    for x in (-0.75, 0.75):
        for s in (1, -1):
            wheel(x, s * 0.6, 0.24, 0.16)
    beacon(0.9, 0.5, 1.55)


def cone():
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=True, segments=20, radius1=0.17, radius2=0.03, depth=0.68)
    for v in bm.verts:
        v.co.z += 0.36
    obj('pion', bm, 'Oranjerood', 0.0)
    for z0, z1, r0, r1 in ((0.38, 0.48, 0.105, 0.087), (0.56, 0.64, 0.074, 0.06)):
        bm = bmesh.new()
        bmesh.ops.create_cone(bm, cap_ends=False, segments=20, radius1=r0 + 0.004, radius2=r1 + 0.004, depth=z1 - z0)
        for v in bm.verts:
            v.co.z += (z0 + z1) / 2
        obj('band', bm, 'Wit', 0.0)
    box('Zwart', -0.21, 0.21, -0.21, 0.21, 0.0, 0.04, 0.01)


# ---- LVNL (luchtverkeersleiding): gele elektrische SUV (VW ID.4 / Skoda Enyaq), zwarte onderrand, het LVNL-logo (drie bogen en
# de letters) op de voordeur, het nummer (L28) op de achterdeur, lichtbalk met zwaailicht op het dak (foto's van de gebruiker);
# rijdt langs de radars en de toren bij de Polderbaan
def lvnl():
    W = 1.88
    b, f, ax_f, ax_r = suv_body('Geel', W, 4.6)
    for s in (1, -1):
        y = s * W / 2
        for x0, x1 in ((b + 0.1, ax_r - 0.52), (ax_r + 0.52, ax_f - 0.52), (ax_f + 0.52, f - 0.15)):   # zwarte onderrand, niet over de wielen
            side_poly('Zwart', [(x0, 0.45), (x1, 0.45), (x1, 0.56), (x0, 0.56)], y, s)
        for ax in (ax_f, ax_r):                                                       # zwarte wielkastrand, in stukjes
            for i in range(10):
                a0, a1 = math.pi * (1 - i / 10), math.pi * (1 - (i + 1) / 10)
                side_poly('Zwart', [(ax + 0.52 * math.cos(a0), 0.42 + 0.52 * math.sin(a0)), (ax + 0.52 * math.cos(a1), 0.42 + 0.52 * math.sin(a1)),
                                     (ax + 0.45 * math.cos(a1), 0.42 + 0.45 * math.sin(a1)), (ax + 0.45 * math.cos(a0), 0.42 + 0.45 * math.sin(a0))], y, s)
        ahead = 1 if s < 0 else -1          # leesrichting: van achter naar voor op de rechterkant
        logo_x = 0.55
        for i in range(3):                  # het logo: drie bogen
            x0 = logo_x - ahead * (0.55 - i * 0.07)
            side_poly('Donkerblauw', [(x0, 0.86 - i * 0.02), (x0 + 0.04 * ahead, 0.86 - i * 0.02), (x0 + 0.22 * ahead, 1.0), (x0 + 0.18 * ahead, 1.0)], y, s)
        text('Donkerblauw', 'LVNL', logo_x, y, 0.86, 0.2, s, 0.005)
        text('Donkerblauw', 'L28', -0.75, y, 0.86, 0.2, s, 0.005)
    # lichtbalk met zwaailicht en een geel bordje achter op het dak
    roof_rack(b + 0.45, f - 1.9, 1.74, 0.66)
    box('Zwart', -0.35, 0.05, -0.45, 0.45, 1.84, 1.9, 0.02)
    box('Rood', -0.22, -0.08, -0.12, 0.12, 1.9, 1.98, 0.02)
    beacon(-0.15, 0.0, 1.98, 'Oranje')
    for s in (1, -1):
        box('Lamp', -0.33, 0.03, s * 0.2, s * 0.42, 1.9, 1.95, 0.01)
    box('Geel', b + 0.5, b + 0.56, -0.2, 0.2, 1.84, 2.0, 0.01)
    text('Zwart', 'LVNL', b + 0.495, 0.0, 1.92, 0.07, -1, 0.003, 'x')


# ---- kleine sleper voor de kleine propvliegtuigen (22-12-2026: "the small prop planes use a very small tug") ---------------
# Een compacte trekker met trekstang, zoals op de GA-platforms: lage gele bak, open stoel met rolbeugel en een klein dak,
# zwaailicht. De trekstang gaat van de haak achter naar het neuswiel; het oog van de stang ligt op x = -3.2 m (daar zit het
# neuswiel, UGroundServiceSubsystem::BringHangarTug).
def ga_tug():
    r = 0.27
    L0, L1, hw = -1.15, 1.15, 0.62
    for s in (1, -1):
        for x in (L0 + 0.38, L1 - 0.4):
            wheel(x, s * (hw - 0.08), r, 0.2)
    # de bak: laag, met wielkasten
    side = [(L0, 0.2)] + arch(L0 + 0.38, r + 0.05, 0.2, r) + arch(L1 - 0.4, r + 0.05, 0.2, r) + [(L1, 0.2), (L1 + 0.03, 0.62), (L1 - 0.15, 0.72), (L0, 0.72)]
    profile(['Geel'], side, 2 * hw, bevel=0.05, segments=3)
    box('Geel', 0.2, L1 - 0.1, -hw + 0.06, hw - 0.06, 0.72, 0.95, 0.05)                 # motorkap voor
    box('Zwart', L1 - 0.02, L1 + 0.1, -hw, hw, 0.25, 0.48, 0.02)                         # bumper voor
    box('Zwart', L0 - 0.1, L0 + 0.02, -hw, hw, 0.25, 0.45, 0.02)                         # bumper achter
    for s in (1, -1):
        box('Lamp', L1 + 0.0, L1 + 0.02, s * (hw - 0.22), s * (hw - 0.08), 0.78, 0.88, 0.0)
        box('Rood', L0 - 0.02, L0 + 0.0, s * (hw - 0.2), s * (hw - 0.08), 0.5, 0.6, 0.0)
    # stoel, stuur en rolbeugel met dak
    box('Zwart', -0.75, -0.25, -0.3, 0.3, 0.72, 0.85, 0.04)                               # zitting
    box('Zwart', -0.85, -0.75, -0.3, 0.3, 0.85, 1.35, 0.04)                               # rugleuning
    cyl('Zwart', (0.25, 0.0, 0.9), (0.05, 0.0, 1.2), 0.03, 8)                                # stuurkolom
    disc('Zwart', 0.04, 0.0, 1.22, 0.17, 0.03, 'x')                                      # stuur
    for x in (-0.95, 0.25):
        for s in (1, -1):
            cyl('Grijs', (x, s * (hw - 0.07), 0.72), (x, s * (hw - 0.07), 1.95), 0.03, 8)
    box('Geel', -1.05, 0.35, -hw, hw, 1.95, 2.0, 0.02)                                       # dakje
    beacon(-0.4, 0.0, 2.0)
    # haak achter en de trekstang (A-vorm) naar het neuswiel
    box('Grijs', L0 - 0.25, L0 - 0.1, -0.08, 0.08, 0.35, 0.45, 0.01)
    for s in (1, -1):
        cyl('Geel', (L0 - 0.2, 0.0, 0.4), (-2.75, s * 0.28, 0.32), 0.035, 8)
        wheel(-2.0, s * 0.33, 0.1, 0.06)                                                    # wieltjes onder de stang
    cyl('Geel', (-2.75, -0.28, 0.32), (-2.75, 0.28, 0.32), 0.035, 8)
    cyl('Grijs', (-2.75, 0.0, 0.32), (-3.2, 0.0, 0.3), 0.04, 8)                              # het oog naar het neuswiel
    text('Zwart', 'GA', L1 + 0.105, 0.0, 0.36, 0.12, 1, 0.003, 'x')


# ---- sleeprobot (22-12-2026: "some use those small robots"): een op afstand bestuurde elektrische sleper (zoals een
# Mototok) die laag onder de neus rijdt en het neuswiel tussen zijn klauwen klemt; iemand loopt ernaast met de bediening.
# Plat donkergrijs blok met een oranje kap, geel-zwarte randen en een lichtstrip; de klem aan de achterkant (-x), het neuswiel
# op x = -0.55 m.
def tow_robot():
    L0, L1, hw, h = -0.95, 0.95, 0.55, 0.42
    for s in (1, -1):
        for x in (L0 + 0.3, L1 - 0.25):
            wheel(x, s * (hw - 0.06), 0.13, 0.1)
    box('Grijs', -0.35, L1, -hw, hw, 0.08, h, 0.04)                                           # het blok
    box('Oranje', -0.3, L1 - 0.05, -hw + 0.05, hw - 0.05, h, h + 0.06, 0.03)                   # kap
    for s in (1, -1):
        box('Grijs', L0, -0.35, s * (hw - 0.17), s * hw, 0.08, h - 0.05, 0.03)                  # klauwen langs het neuswiel
        box('Zwart', L0 + 0.05, -0.4, s * (hw - 0.2), s * (hw - 0.17), 0.12, 0.3, 0.01)          # klemkussen
        for i in range(5):
            x0 = -0.3 + i * 0.25
            box('Geel' if i % 2 == 0 else 'Zwart', x0, x0 + 0.25, s * hw, s * (hw + 0.01), 0.1, 0.18, 0.0)   # rand
    box('Zwart', L0 + 0.02, -0.3, -hw + 0.17, hw - 0.17, 0.06, 0.12, 0.01)                    # plaat onder het wiel
    box('Lamp', L1, L1 + 0.015, -hw + 0.1, hw - 0.1, h - 0.1, h - 0.04, 0.0)                     # lichtstrip voor
    box('Oranje', L1 - 0.2, L1 - 0.1, -0.06, 0.06, h + 0.06, h + 0.12, 0.01)                   # knipperlicht
    text('Zwart', 'TOW', 0.3, hw + 0.012, 0.28, 0.1, 1, 0.003)
    text('Zwart', 'TOW', 0.3, -hw - 0.012, 0.28, 0.1, -1, 0.003)

VIEWS = {
    'Tankwagen': [('voor', (10.5, 8.0, 4.2), (0, 0, 1.5)), ('achter', (-10.5, -7.5, 4.6), (-0.5, 0, 1.3)), ('zij', (1.0, 13.0, 4.5), (0.3, 0, 1.4))],
    'TankwagenWerk': [('werk', (-14.5, 13.0, 8.0), (-1.8, 1.8, 1.5))],
    'Bagage': [('voor', (12.0, -9.0, 4.5), (3.0, 0, 1.0)), ('trekker', (9.5, 4.5, 2.6), (5.8, 0, 1.1))],
    'Pushback': [('voor', (12.0, -8.0, 5.0), (0.5, 0, 0.8)), ('achter', (-11.0, 7.0, 6.0), (0, 0, 0.6))],
    'PushbackKlein': [('voor', (10.0, -7.0, 4.2), (0.5, 0, 0.8))],
    'PushbackGA': [('voor', (4.0, -3.5, 2.2), (-0.8, 0, 0.6)), ('achter', (-5.5, 3.0, 2.0), (-1.2, 0, 0.5))],
    'PushbackRobot': [('voor', (2.6, -2.2, 1.4), (0, 0, 0.25)), ('achter', (-2.4, 1.8, 1.2), (-0.4, 0, 0.2))],
    'Transportband': [('voor', (9.0, -8.0, 4.0), (0.3, 0, 1.2)), ('links', (-6.0, 8.5, 4.0), (0.3, 0, 1.2))],
    'Containerlader': [('voor', (10.0, -9.0, 4.5), (0, 0, 1.0))],
    'ContainerladerHoog': [('voor', (10.0, -9.0, 5.5), (0, 0, 2.0)), ('links', (-7.0, 10.0, 5.5), (0, 0, 2.0))],
    'Catering': [('voor', (11.0, -9.0, 5.0), (0, 0, 1.6))],
    'CateringHoog': [('voor', (11.0, -10.0, 6.5), (0, 0, 2.8)), ('links', (-8.0, 11.0, 6.0), (0, 0, 2.8))],
    'FollowMe': [('voor', (7.0, -5.5, 3.2), (0, 0, 0.9)), ('achter', (-7.0, 5.5, 3.5), (0, 0, 0.9))],
    'Havendienst': [('voor', (6.5, -5.5, 3.0), (0, 0, 0.9))],
    'Marechaussee': [('voor', (6.5, -5.5, 3.0), (0, 0, 0.9))],
    'Onderhoud': [('voor', (7.5, -6.5, 3.5), (0, 0, 1.2))],
    'Deicing': [('voor', (11.0, -9.0, 5.0), (0, 0, 1.6))],
    'DeicingWerk': [('voor', (14.0, -14.0, 7.0), (1.0, 0, 4.0))],
    'Grondstroom': [('voor', (4.0, -3.5, 2.2), (0.3, 0, 0.8))],
    'Pion': [('voor', (1.2, -1.0, 0.8), (0, 0, 0.35))],
    'LVNL': [('voor', (6.0, -5.0, 2.6), (0, 0, 0.9)), ('zij', (0.0, -7.5, 1.6), (0, 0, 0.9))],
    'TankwagenGAAvgas': [('voor', (9.5, -7.5, 4.0), (0, 0, 1.4)), ('achter', (-9.0, 7.0, 4.2), (-0.5, 0, 1.3))],
    'TankwagenGAAvgasWerk': [('werk', (-6.0, 11.0, 6.0), (-1.0, 2.0, 1.0))],
    'TankwagenGAJet': [('voor', (9.5, -7.5, 4.0), (0, 0, 1.4))],
    'TankwagenGAJetWerk': [('werk', (-6.0, 11.0, 6.0), (-1.0, 2.0, 1.0))],
    'Platformbus': [('voor', (14.0, -11.0, 4.5), (0.5, 0, 1.5)), ('links', (-9.0, 14.0, 5.0), (0.5, 0, 1.4))],
}
MODELS = {'Tankwagen': lambda: dispenser(False), 'TankwagenWerk': lambda: dispenser(True),
          'TankwagenGAAvgas': lambda: ga_refueller(True, False), 'TankwagenGAAvgasWerk': lambda: ga_refueller(True, True),
          'TankwagenGAJet': lambda: ga_refueller(False, False), 'TankwagenGAJetWerk': lambda: ga_refueller(False, True), 'Platformbus': platformbus, 'Bagage': baggage,
          'Pushback': lambda: tug(8.2, 2.1), 'PushbackKlein': lambda: tug(6.6, 1.75), 'PushbackGA': ga_tug, 'PushbackRobot': tow_robot, 'Transportband': belt_loader,
          'FollowMe': followme, 'Havendienst': havendienst, 'Marechaussee': marechaussee, 'Onderhoud': onderhoud,
          'Deicing': lambda: deicer(False), 'DeicingWerk': lambda: deicer(True), 'Grondstroom': gpu, 'Pion': cone, 'LVNL': lvnl, 'Catering': lambda: catering(0.0), 'CateringHoog': lambda: catering(2.6),
          'Containerlader': lambda: loader(0.0), 'ContainerladerHoog': lambda: loader(1.9)}

BASE = {}   # variant -> het model waar het een lak van is (voor het voorbeeldplaatje)
for suffix in [k for k in LIVERIES if k]:
    for name, make in (('Pushback', lambda s: tug(8.2, 2.1, s)), ('PushbackKlein', lambda s: tug(6.6, 1.75, s)), ('Bagage', baggage), ('Transportband', belt_loader),
                       ('Containerlader', lambda s: loader(0.0, s)), ('ContainerladerHoog', lambda s: loader(1.9, s))):
        MODELS[name + suffix] = (lambda make=make, s=suffix: make(s))
        BASE[name + suffix] = name

wanted = sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else list(MODELS)
clear()
for name in wanted:
    MODELS[name]()
    render_views(name, VIEWS.get(name) or VIEWS[BASE[name]][:1], (960, 540) if name in BASE else (1280, 720), 32 if name in BASE else 64)
    export(name, 0.0)
    remove_done()
