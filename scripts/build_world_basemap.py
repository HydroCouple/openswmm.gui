"""Build the 3D scene's bundled world basemap: Natural Earth land as Web Mercator tiles z0-z3.

The globe draws these 85 tiles under the document's visible tile layers, so the orbit view shows land
with no basemap layer and no network (3D globe viewer plan, P2 reading R3). Land is the design's land
color with a coastline stroke; water (ocean and lakes) is transparent, and the scene's shader fills it
with the ocean shading of the design spec (section 12, scene_orbit.svg).

Source: Natural Earth 1:50m physical land and lakes, public domain (naturalearthdata.com), as the
GeoJSON of github.com/nvkelso/natural-earth-vector. The source is not committed; fetch it with
--download into a folder of its own.

Usage:
    python3 -I scripts/build_world_basemap.py --source DIR [--download] [--out resources/basemap]

Writes <out>/world_z0-3/<z>/<x>/<y>.png and <out>/world_basemap.qrc (prefix /basemap).
"""

import argparse
import json
import math
import pathlib
import urllib.request

import numpy as np
from PIL import Image, ImageDraw

SOURCES = {
    "ne_50m_land.geojson":
        "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/ne_50m_land.geojson",
    "ne_50m_lakes.geojson":
        "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/ne_50m_lakes.geojson",
}

TILE = 256
MAX_ZOOM = 3
SUPERSAMPLE = 4
MAX_LATITUDE = 85.05112877980659
LAND = (0x2C, 0x5A, 0x56)    # scene_orbit.svg land fill
COAST = (0x3F, 0x7A, 0x70)   # scene_orbit.svg land stroke
COAST_WIDTH = 0.6            # tile pixels, as the mock's stroke


def mercator(lon, lat, size):
    """Longitude and latitude to pixel x, y on a world image size pixels across."""
    phi = math.radians(max(-MAX_LATITUDE, min(MAX_LATITUDE, lat)))
    x = (lon + 180.0) / 360.0 * size
    y = (1.0 - math.asinh(math.tan(phi)) / math.pi) * 0.5 * size
    return x, y


def rings(path):
    """Every polygon of a GeoJSON file as a list of rings (outer first)."""
    data = json.loads(path.read_text())
    out = []
    for feature in data["features"]:
        geometry = feature["geometry"]
        if geometry is None:
            continue
        if geometry["type"] == "Polygon":
            out.append(geometry["coordinates"])
        elif geometry["type"] == "MultiPolygon":
            out.extend(geometry["coordinates"])
    return out


def coverage(polygons, holes_polygons, size):
    """Land coverage and coastline coverage, 0-255, at size x size, antialiased by supersampling."""
    big = size * SUPERSAMPLE
    land = Image.new("L", (big, big), 0)
    coast = Image.new("L", (big, big), 0)
    fill = ImageDraw.Draw(land)
    stroke = ImageDraw.Draw(coast)
    width = max(1, round(COAST_WIDTH * SUPERSAMPLE))

    def project(ring):
        return [mercator(lon, lat, big) for lon, lat in ring[:]]

    for polygon in polygons:
        outer = project(polygon[0])
        fill.polygon(outer, fill=255)
        for hole in polygon[1:]:
            fill.polygon(project(hole), fill=0)
    for polygon in holes_polygons:
        fill.polygon(project(polygon[0]), fill=0)
    for polygon in list(polygons) + list(holes_polygons):
        for ring in polygon:
            points = project(ring)
            # Natural Earth closes land at the antimeridian and along the south edge of
            # Antarctica; those seams are not coastline.
            segment = []
            for (x0, y0), (x1, y1), (lon0, lat0), (lon1, lat1) in zip(points, points[1:], ring, ring[1:]):
                seam = (abs(lon0) >= 179.999 and abs(lon1) >= 179.999) or (lat0 <= -84.9 and lat1 <= -84.9)
                if seam:
                    if len(segment) > 1:
                        stroke.line(segment, fill=255, width=width)
                    segment = []
                    continue
                if not segment:
                    segment = [(x0, y0)]
                segment.append((x1, y1))
            if len(segment) > 1:
                stroke.line(segment, fill=255, width=width)
    return (land.resize((size, size), Image.Resampling.BOX),
            coast.resize((size, size), Image.Resampling.BOX))


def compose(land, coast):
    """The coastline over the land, water transparent; straight (not premultiplied) alpha."""
    l = np.asarray(land, dtype=np.float64)[..., None] / 255.0
    s = np.asarray(coast, dtype=np.float64)[..., None] / 255.0
    a = s + l * (1.0 - s)
    rgb = (np.array(COAST) * s + np.array(LAND) * l * (1.0 - s)) / np.maximum(a, 1e-9)
    rgba = np.concatenate([np.where(a > 0.0, rgb, 0.0), a * 255.0], axis=-1)
    return Image.fromarray(np.round(rgba).astype(np.uint8), "RGBA")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--source", required=True, type=pathlib.Path,
                        help="folder holding ne_50m_land.geojson and ne_50m_lakes.geojson")
    parser.add_argument("--download", action="store_true", help="fetch the two files into --source first")
    parser.add_argument("--out", type=pathlib.Path,
                        default=pathlib.Path(__file__).resolve().parents[1] / "resources/basemap")
    args = parser.parse_args()

    if args.download:
        args.source.mkdir(parents=True, exist_ok=True)
        for name, url in SOURCES.items():
            urllib.request.urlretrieve(url, args.source / name)

    land_polygons = rings(args.source / "ne_50m_land.geojson")
    lake_polygons = rings(args.source / "ne_50m_lakes.geojson")
    tiles_dir = args.out / "world_z0-3"
    files = []
    for z in range(MAX_ZOOM + 1):
        n = 1 << z
        land, coast = coverage(land_polygons, lake_polygons, n * TILE)
        world = compose(land, coast)
        for x in range(n):
            for y in range(n):
                path = tiles_dir / str(z) / str(x) / f"{y}.png"
                path.parent.mkdir(parents=True, exist_ok=True)
                world.crop((x * TILE, y * TILE, (x + 1) * TILE, (y + 1) * TILE)).save(path, optimize=True)
                files.append(path.relative_to(args.out).as_posix())
    lines = ['<!DOCTYPE RCC>', '<RCC version="1.0">', '    <qresource prefix="/basemap">']
    lines += [f"        <file>{f}</file>" for f in files]
    lines += ["    </qresource>", "</RCC>", ""]
    (args.out / "world_basemap.qrc").write_text("\n".join(lines))
    total = sum((args.out / f).stat().st_size for f in files)
    print(f"{len(files)} tiles, {total / 1024:.0f} KiB, in {tiles_dir}")


if __name__ == "__main__":
    main()
