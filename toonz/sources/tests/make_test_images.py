"""Writes the test images of imageio_test, like Krita exports them: RGB,
uncompressed, one strip. ref8.tif is display encoded (sRGB); u16.tif,
half.tif and float.tif hold the same colors in linear light with Krita's
linear profile (sRGB-elle-V2-g10.icc, Elle Stone, CC BY-SA 3.0).
Usage: make_test_images.py <output folder>"""
import os
import sys

import numpy as np
import tifffile

out = sys.argv[1]
os.makedirs(out, exist_ok=True)
here = os.path.dirname(os.path.abspath(__file__))
icc = open(os.path.join(here, "sRGB-elle-V2-g10.icc"), "rb").read()

w, h = 320, 200
x = np.linspace(0, 1, w)[None, :].repeat(h, 0)
y = np.linspace(0, 1, h)[:, None].repeat(w, 1)
img = np.stack([x, y, 1 - x * y], -1)
img[40:80, 40:120] = (1.0, 0.1, 0.0)
img[120:160, 200:280] = (0.0, 0.0, 0.0)
v8 = np.round(img * 255).astype(np.uint8)
srgb = v8 / 255.0
lin = np.where(srgb <= 0.04045, srgb / 12.92, ((srgb + 0.055) / 1.055) ** 2.4)

kw = dict(photometric="rgb", rowsperstrip=h, compression=None,
          resolution=(192, 192), resolutionunit="INCH")
icc_tag = [(34675, 7, len(icc), icc, True)]
tifffile.imwrite(os.path.join(out, "ref8.tif"), v8, **kw)
tifffile.imwrite(os.path.join(out, "u16.tif"),
                 np.round(lin * 65535).astype(np.uint16), extratags=icc_tag,
                 **kw)
tifffile.imwrite(os.path.join(out, "half.tif"), lin.astype(np.float16),
                 extratags=icc_tag, **kw)
tifffile.imwrite(os.path.join(out, "float.tif"), lin.astype(np.float32),
                 extratags=icc_tag, **kw)
