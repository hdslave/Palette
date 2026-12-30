"""Make art/plate.rgb565, the panel's 780x285 picture: museum.png at full height on the right, its green marble wall carried on to the left.
The soft shadow of the control window is part of the picture, so the panel never has to blend them.  plate.py [preview.png]"""
import sys
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

ART = Path(__file__).resolve().parent.parent / 'art'
W, H = 780, 285
WINDOW = (8, 8, 332, 269)                                                      # frameBox in src/panel.cpp
S = 3                                                                          # work at three times the size

rng = np.random.default_rng(1995)


def noise(w, h, cell):
    g = rng.random((h // cell + 3, w // cell + 3)).astype('f4')
    im = Image.fromarray(g).resize(((w // cell + 3) * cell, (h // cell + 3) * cell), Image.BICUBIC)
    return np.asarray(im)[:h, :w]


def clouds(w, h, cell, octaves=5):
    out = np.zeros((h, w), 'f4')
    for k in range(octaves):
        out += noise(w, h, max(2, cell >> k)) * .5 ** k
    return out / (2 - .5 ** (octaves - 1))


src = Image.open(ART / 'museum.png').convert('RGB')
aw = round(src.width * H * S / src.height)
art = np.asarray(src.resize((aw, H * S), Image.LANCZOS)).astype('f4')
w, h = W * S, H * S
x0 = w - aw

# The wall: nearly black green with a fine grain and two sizes of pale veins, in the colors of the wall in the painting.
a, b = clouds(w, h, 190), clouds(w, h, 190)
yy, xx = np.mgrid[0:h, 0:w].astype('f4')
warp = xx * .8 + yy * .55 + 520 * a + 160 * clouds(w, h, 60)
vein = np.exp(-(np.abs(np.sin(warp / 170)) / .030) ** .9) * np.clip(b * 2.6 - .75, 0, 1)
warp = xx * -.45 + yy * .9 + 620 * b
fine = np.exp(-(np.abs(np.sin(warp / 92)) / .035) ** .9) * np.clip(a * 2.4 - .75, 0, 1) * .55
grain = clouds(w, h, 14, 3) - .5
base = np.array([20, 33, 25], 'f4') * (.62 + .75 * clouds(w, h, 110))[..., None] * (1 + 1.1 * grain)[..., None]
wall = base + (vein + fine)[..., None] * np.array([112, 116, 78], 'f4')

# Join: the painting's own dark wall fades into the new one, its bright palette keeps a clean edge and gets a shadow on the wall.
light = Image.fromarray((art.max(2) > 105).astype('u1') * 255).filter(ImageFilter.MedianFilter(9))
light = np.asarray(light.filter(ImageFilter.GaussianBlur(1.6))).astype('f4') / 255
ramp = np.clip(np.arange(aw) / (34 * S), 0, 1)
ramp = (ramp * ramp * (3 - 2 * ramp))[None, :]
body = np.zeros_like(light)
body[int(.24 * h):int(.78 * h), :] = 1
alpha = np.maximum(ramp, light * body)
shade = np.zeros((h, w), 'f4')
shade[:, x0:] = light * body * (np.arange(aw) < 60 * S)
shade = np.asarray(Image.fromarray((shade * 255).astype('u1')).filter(ImageFilter.GaussianBlur(9 * S))).astype('f4') / 255
shade[:, x0:] *= 0
out = wall * (1 - .75 * np.clip(shade * 2, 0, 1))[..., None]
out[:, x0:] = out[:, x0:] * (1 - alpha[..., None]) + art * alpha[..., None]

# A picture lamp over the window, then its shadow.
glow = np.exp(-(((xx / S - 176) / 210) ** 2 + ((yy / S + 10) / 190) ** 2))
glow[:, x0 + 40 * S:] *= 0
soft = np.clip((x0 + 40 * S - xx) / (60 * S), 0, 1)
out *= (1 + 1.7 * glow * soft)[..., None] * (1 + np.array([.10, .03, -.10], 'f4') * (glow * soft)[..., None])
mask = Image.new('L', (w, h), 0)
x, y, ww, wh = WINDOW
ImageDraw.Draw(mask).rectangle([(x + 1) * S, (y + 3) * S, (x + ww + 2) * S, (y + wh + 4) * S], fill=235)
out *= (1 - np.asarray(mask.filter(ImageFilter.GaussianBlur(3 * S))).astype('f4') / 255 * .6)[..., None]

small = np.asarray(Image.fromarray(np.clip(out, 0, 255).astype('u1')).resize((W, H), Image.LANCZOS)).astype('f4')
small += np.clip(small - np.asarray(Image.fromarray(small.astype('u1')).filter(ImageFilter.GaussianBlur(1.1))).astype('f4'), -18, 18) * .35

# RGB565 with an ordered dither, so the dark wall does not band.
B = np.array([[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]], 'f4') / 16 - .47
d = np.tile(B, (H // 4 + 1, W // 4 + 1))[:H, :W]
q = lambda c, bits: np.clip(np.round(np.clip(c, 0, 255) / 255 * (2 ** bits - 1) + d * .8), 0, 2 ** bits - 1).astype('u2')
r, g, bl = q(small[..., 0], 5), q(small[..., 1], 6), q(small[..., 2], 5)
((r << 11) | (g << 5) | bl).astype('<u2').tofile(ART / 'plate.rgb565')
if len(sys.argv) > 1:
    Image.fromarray(np.dstack([(r << 3), (g << 2), (bl << 3)]).astype('u1')).save(sys.argv[1])
