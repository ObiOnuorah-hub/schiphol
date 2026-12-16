# Een witte ATR 72 voor het verkeer op Schiphol (16-12-2026): de FlightGear-ATR heeft alleen lakken van American Eagle,
# Air New Zealand Link en FedEx Feeder (die vliegen niet op Schiphol). Dit script haalt de namen, logo's, vlag en registratie
# van de American Eagle-textuur weg (per rij verlopen van links naar rechts, zodat de schaduw blijft); de strepen blijven.
# ga_flightgear.py maakt er daarna kleurvarianten van. Uit: Saved/Download_Zakenjets/_lakken/AT75_Wit.png.
# Draaien: D:\blender.exe -b -P atr_wit.py
import os

import bpy
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
DL = os.path.abspath(os.path.join(HERE, '..', '..', 'Saved', 'Download_Zakenjets'))
SRC = os.path.join(DL, 'ATR-72-500', 'ATR-72-500', 'Models', 'EXK.png')
OUT = os.path.join(DL, '_lakken', 'AT75_Wit.png')

# (x0, y0, x1, y1) in pixels van de textuur (2048 x 2048, y van boven): rechterkant boven, linkerkant onder
BOXES = [(100, 90, 215, 315), (244, 236, 378, 328), (1482, 322, 1798, 393), (1843, 428, 1902, 458),
         (1845, 612, 1948, 832), (1684, 756, 1806, 852), (252, 852, 562, 919), (152, 957, 202, 989)]

img = bpy.data.images.load(SRC)
w, h = img.size
px = np.empty(w * h * 4, dtype=np.float32)
img.pixels.foreach_get(px)
px = px.reshape(h, w, 4)[::-1].copy()   # rij 0 = boven
for x0, y0, x1, y1 in BOXES:
    x0, y0, x1, y1 = [int(round(v * w / 2048.0)) for v in (x0, y0, x1, y1)]
    left = px[y0:y1, x0 - 2:x0].mean(axis=1)
    right = px[y0:y1, x1:x1 + 2].mean(axis=1)
    t = np.linspace(0.0, 1.0, x1 - x0)[None, :, None]
    px[y0:y1, x0:x1] = left[:, None, :] * (1.0 - t) + right[:, None, :] * t
os.makedirs(os.path.dirname(OUT), exist_ok=True)
new = bpy.data.images.new('AT75_Wit', w, h, alpha=True)
new.pixels.foreach_set(px[::-1].ravel())
new.filepath_raw = OUT
new.file_format = 'PNG'
new.save()
print('GA witte ATR', OUT)
