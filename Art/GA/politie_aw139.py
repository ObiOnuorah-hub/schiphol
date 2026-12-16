# De lak van de politie-AW139 (PH-PXX/PXY/PXZ). FlightGear heeft een Nederlandse politielak (dutchpolaw139ext.png), maar
# het blauw daarvan is donker navy (#1c2570). Op de foto's (PH-PXZ op helispot.eu, PH-PXX) is het hetzelfde felle
# politieblauw als de EC135 (user 16-12-2026: "Maak het beter"). Dit script vervangt alleen dat blauw door het blauw van de
# EC135-lak (#0e42c8), met dezelfde schaduw; de lichtblauwe lijn, de vlag, de teksten en de rest blijven.
# Uit: Saved/Download_Zakenjets/_lakken/AW139_Politie.png. Daarna: ga_flightgear.py -- AW139.
# Draaien: D:\blender.exe -b -P politie_aw139.py
import os
import sys

import bpy
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import ga_flightgear as ga   # noqa: E402

SOURCE = np.array([28, 37, 112]) / 255.0     # het navy van FlightGear
TARGET = np.array([14, 66, 200]) / 255.0     # politieblauw, zelfde als de EC135 (#0e42c8)
OUT = os.path.join(ga.WORK, 'AW139_Politie.png')

im = bpy.data.images.load(os.path.join(ga.DL, ga.TYPES['AW139']['dir'], 'Models', 'Liveries', 'dutchpolaw139ext.png'))
w, h = im.size
px = np.empty(w * h * 4, dtype=np.float32)
im.pixels.foreach_get(px)
px = px.reshape(-1, 4)
rgb = px[:, :3]
# navy en zijn schaduwen: dezelfde kleur, alleen lichter of donkerder (de verhouding tussen de kanalen klopt)
lum = rgb.sum(axis=1)
scale = lum / SOURCE.sum()
navy = (np.abs(rgb - SOURCE[None, :] * scale[:, None]).max(axis=1) < 0.04) & (scale > 0.3) & (scale < 1.6)
px[navy, :3] = np.clip(TARGET[None, :] * scale[navy, None], 0, 1)
out = bpy.data.images.new('AW139_Politie', w, h, alpha=True)
out.pixels.foreach_set(px.ravel())
out.filepath_raw = OUT
out.file_format = 'PNG'
out.save()
print('GA AW139 politielak', OUT, int(navy.sum()), 'van', w * h, 'pixels')
