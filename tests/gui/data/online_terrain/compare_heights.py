"""Compares online_terrain_live_check's heights with the same tiles read by Pillow.

    python3 -I compare_heights.py <tests/output/globe3d/online/live> [raster_heights_<name>.json]

Reads heights.json there, or the cells of a saved raster, downloads the web tiles under its samples (kept beside it), decodes them
with libwebp through Pillow and interpolates between cell centers. Writes <name>_compared.json and
fails above 0.5 m, the plan's limit.
"""
import json
import math
import pathlib
import sys
import urllib.request

from PIL import Image

SIZE = 512
folder = pathlib.Path(sys.argv[1])
source = folder / (sys.argv[2] if len(sys.argv) > 2 else "heights.json")
data = json.loads(source.read_text())
zoom = data["zoom"]
world = SIZE << zoom
tiles = {}


def cell(column, row):
    key = (column // SIZE, row // SIZE)
    if key not in tiles:
        path = folder / f"tile_{zoom}_{key[0]}_{key[1]}.webp"
        if not path.exists():
            url = f"https://tiles.mapterhorn.com/{zoom}/{key[0]}/{key[1]}.webp"
            request = urllib.request.Request(url, headers={"User-Agent": "tile-check/1.0"})
            path.write_bytes(urllib.request.urlopen(request, timeout=30).read())
        tiles[key] = Image.open(path).convert("RGB").load()
    r, g, b = tiles[key][column % SIZE, row % SIZE]
    return r * 256 + g + b / 256 - 32768


result = {}
for city in data["cities"]:
    worst = 0.0
    for lon, lat, height in city["samples"]:
        x = (lon / 360 + 0.5) * world - 0.5
        y = (0.5 - math.asinh(math.tan(math.radians(lat))) / (2 * math.pi)) * world - 0.5
        i, j = math.floor(x), math.floor(y)
        u, v = x - i, y - j
        expected = (cell(i, j) * (1 - u) + cell(i + 1, j) * u) * (1 - v) + (
            cell(i, j + 1) * (1 - u) + cell(i + 1, j + 1) * u
        ) * v
        worst = max(worst, abs(height - expected))
    result[city["city"]] = {"samples": len(city["samples"]), "worstMeters": round(worst, 4)}
source.with_name(source.stem + "_compared.json").write_text(json.dumps(result, indent=2) + "\n")
print(json.dumps(result, indent=2))
sys.exit(any(r["worstMeters"] > 0.5 for r in result.values()))
