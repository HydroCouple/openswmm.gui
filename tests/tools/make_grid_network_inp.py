#!/usr/bin/env python3
# GPL-3.0-or-later
"""Write a synthetic SWMM network of any size for timing the 3D globe viewer (P4 sub-plan R28).

A square grid of junctions in EPSG:3857 near Bellinge, every junction joined to its east
neighbor by a circular conduit and every row's last junction to an outfall, so a grid of
side n has n*n junctions, n outfalls and n*n conduits: --side 1000 gives a million of each.
Inverts fall gently to the east with a low swell, so the pipes sit a few meters under the
flat terrain the measurement uses. Hydraulics are not the point: the run is never started.

Example (1,000,000 junctions and conduits, about 120 MB):
    python -I make_grid_network_inp.py --side 1000 out.inp
"""
import argparse
import math


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("output")
    parser.add_argument("--side", type=int, default=1000, help="junctions per side")
    parser.add_argument("--spacing", type=float, default=10.0, help="junction spacing in meters")
    args = parser.parse_args()

    n, h = args.side, args.spacing
    x0, y0 = 1160000.0, 7430000.0  # EPSG:3857, Bellinge

    def invert(i, j):
        return 20.0 - 0.0005 * i * h + 0.5 * math.sin(i * h / 400.0) * math.cos(j * h / 300.0)

    with open(args.output, "w", encoding="utf-8") as out:
        out.write("[TITLE]\n")
        out.write(f"Synthetic {n}x{n} grid network for the 3D globe viewer's scale measurement\n\n")
        out.write("[OPTIONS]\nFLOW_UNITS CMS\nINFILTRATION HORTON\nFLOW_ROUTING DYNWAVE\n")
        out.write("LINK_OFFSETS DEPTH\nSTART_DATE 01/01/2000\nSTART_TIME 00:00:00\n")
        out.write("END_DATE 01/01/2000\nEND_TIME 00:10:00\nREPORT_STEP 00:01:00\n")
        out.write("WET_STEP 00:01:00\nDRY_STEP 00:01:00\nROUTING_STEP 0:00:05\nCRS EPSG:3857\n\n")

        out.write("[JUNCTIONS]\n;;Name Elev MaxDepth InitDepth SurDepth Aponded\n")
        for j in range(n):
            for i in range(n):
                out.write(f"J{j}_{i} {invert(i, j):.3f} 3 0 0 0\n")
        out.write("\n[OUTFALLS]\n;;Name Elev Type Gated\n")
        for j in range(n):
            out.write(f"O{j} {invert(n, j) - 0.2:.3f} FREE NO\n")

        out.write("\n[CONDUITS]\n;;Name From To Length Roughness InOffset OutOffset InitFlow MaxFlow\n")
        for j in range(n):
            for i in range(n):
                to = f"J{j}_{i + 1}" if i + 1 < n else f"O{j}"
                out.write(f"C{j}_{i} J{j}_{i} {to} {h:.1f} 0.013 0 0 0 0\n")
        out.write("\n[XSECTIONS]\n;;Link Shape Geom1 Geom2 Geom3 Geom4 Barrels\n")
        for j in range(n):
            for i in range(n):
                out.write(f"C{j}_{i} CIRCULAR 0.6 0 0 0 1\n")

        out.write("\n[REPORT]\nNODES NONE\nLINKS NONE\n\n")
        out.write("[COORDINATES]\n;;Node X Y\n")
        for j in range(n):
            for i in range(n):
                out.write(f"J{j}_{i} {x0 + i * h:.1f} {y0 + j * h:.1f}\n")
        for j in range(n):
            out.write(f"O{j} {x0 + n * h:.1f} {y0 + j * h:.1f}\n")


if __name__ == "__main__":
    main()
