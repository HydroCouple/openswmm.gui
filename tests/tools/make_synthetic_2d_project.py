#!/usr/bin/env python3
# GPL-3.0-or-later
"""Write a small SWMM project with a synthetic 2D results file beside it.

3D globe viewer P5.3 (workplans/3D_GLOBE_VIEWER_P5_SUBPLAN_2026-12-08.md): the
view tests need a model in a projected CRS whose 2D results layer can be added
to its canvas. The model is two nodes and a conduit next to the mesh that
make_synthetic_2d_results_h5.py writes (squares from x 500000, y 6100000 in
EPSG:32632, near 55 N 9 E); the .inp declares the CRS so the canvas places both.

Example (800 cells, 3 frames; the interpreter needs h5py and numpy):
    python3 make_synthetic_2d_project.py --side 20 --frames 3 ../gui/data/globe3d_mesh
"""
import argparse
import os
import subprocess
import sys

INP = """[TITLE]
3D globe viewer P5.3 fixture (tests/gui/test_globe_mesh_view.cpp): a {side} x {side} square
2D mesh of {cells} cells from E 500000 N 6100000 (EPSG:32632) in mesh2d.2d.h5, beside two
nodes and a conduit. Written by tests/tools/make_synthetic_2d_project.py.

[OPTIONS]
FLOW_UNITS CMS
INFILTRATION HORTON
FLOW_ROUTING KINWAVE
START_DATE 01/01/2000
START_TIME 00:00:00
END_DATE 01/01/2000
END_TIME 00:10:00
REPORT_STEP 00:01:00
WET_STEP 00:01:00
DRY_STEP 00:01:00
ROUTING_STEP 0:00:30
CRS EPSG:32632

[JUNCTIONS]
;;Name Elev MaxDepth InitDepth SurDepth Aponded
J1 9 3 0 0 0

[OUTFALLS]
;;Name Elev Type Gated
O1 8 FREE NO

[CONDUITS]
;;Name From To Length Roughness InOffset OutOffset InitFlow MaxFlow
C1 J1 O1 {length} 0.013 0 0 0 0

[XSECTIONS]
C1 CIRCULAR 1 0 0 0 1

[REPORT]
NODES ALL
LINKS ALL

[COORDINATES]
;;Node X Y
J1 {j1x} {j1y}
O1 {o1x} {o1y}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("directory", help="where mesh2d.inp and mesh2d.2d.h5 go")
    parser.add_argument("--side", type=int, default=20, help="squares per side; cells = 2*side^2")
    parser.add_argument("--frames", type=int, default=3)
    parser.add_argument("--spacing", type=float, default=2.0, help="square size in meters")
    parser.add_argument("--quads", action="store_true",
                        help="one quadrilateral cell per square (cells = side^2), not two triangles")
    args = parser.parse_args()

    os.makedirs(args.directory, exist_ok=True)
    extent = args.side * args.spacing
    x0, y0 = 500000.0, 6100000.0
    inp = INP.format(
        side=args.side,
        cells=(1 if args.quads else 2) * args.side * args.side,
        length=round(extent, 1),
        j1x=round(x0 - 10.0, 1),
        j1y=round(y0 + 0.5 * extent, 1),
        o1x=round(x0 + extent + 10.0, 1),
        o1y=round(y0 + 0.5 * extent, 1),
    )
    with open(os.path.join(args.directory, "mesh2d.inp"), "w", encoding="utf-8") as f:
        f.write(inp)
    generator = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                             "make_synthetic_2d_results_h5.py")
    subprocess.run(
        [sys.executable, generator, "--side", str(args.side), "--frames", str(args.frames),
         "--spacing", str(args.spacing), *(["--quads"] if args.quads else []),
         os.path.join(args.directory, "mesh2d.2d.h5")],
        check=True,
    )


if __name__ == "__main__":
    main()
