"""Writes the lossless WebP fixtures of test_lossless_webp.cpp, each with the same pixels as PNG.

Run by hand with Pillow (libwebp) after changing a picture: python3 make_fixtures.py
The pictures steer libwebp into every part of the format: packed color tables, the color cache,
copies, the predictor and color transforms, and transparency.
"""
import math
import random
from pathlib import Path

from PIL import Image

HERE = Path(__file__).parent


def save(name, image, **options):
    image.save(HERE / f"{name}.png", optimize=True)
    image.save(HERE / f"{name}.webp", lossless=True, exact=True, **options)


def picture(mode, width, height, pixel):
    image = Image.new(mode, (width, height))
    image.putdata([pixel(x, y) for y in range(height) for x in range(width)])
    return image


def terrarium(x, y):
    """A hilly surface from 420 m below to 380 m above sea level, as the terrain service codes it."""
    meters = 400 * math.sin(x / 17) * math.cos(y / 11) - 20 + 0.37 * x
    value = round((meters + 32768) * 256)
    return (value >> 16, (value >> 8) & 255, value & 255)


rng = random.Random(1)
save("terrarium", picture("RGB", 97, 61, terrarium), quality=100, method=6)
for colors, name in ((2, "palette2"), (4, "palette4"), (13, "palette13"), (200, "palette200")):
    table = [tuple(rng.randrange(256) for _ in range(3)) for _ in range(colors)]
    save(name, picture("RGB", 37, 23, lambda x, y: table[(x * x + 3 * y) % colors]))
save("noise", picture("RGB", 40, 40, lambda x, y: tuple(rng.randrange(256) for _ in range(3))))
save("transparent", picture("RGBA", 33, 29, lambda x, y: (7 * x, 8 * y, (x * y) % 256, 255 - 4 * x)))
save("flat", picture("RGB", 64, 64, lambda x, y: (128, 0, 0)))
save("pixel", picture("RGB", 1, 1, lambda x, y: (1, 2, 3)))
picture("RGB", 16, 16, lambda x, y: (x * 16, y * 16, 90)).save(HERE / "lossy.webp", quality=80)
picture("RGB", 1025, 1, lambda x, y: (x % 256, 0, 0)).save(HERE / "too_wide.webp", lossless=True)
