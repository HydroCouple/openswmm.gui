#!/usr/bin/env python3
"""Draw the manual's explanatory diagrams (the ones that are not screenshots).

The user manual's figures are captures of the real application
(scripts/capture_manual_figures.py). A few concepts need a drawing instead: the
1D-2D coupling structures, the exchange-law regimes and the sealed-lid blowout
timeline. This script draws them with matplotlib into the same staging folder the
captures use, tests/output/manual_figures/, so `python3 scripts/manual_figures.py
flip` publishes them like any other figure.

Deterministic: fixed figure sizes, dpi 150, no timestamps or software tags, so a
re-run reproduces the bytes and the figure review stays valid.

    python3 scripts/manual_diagrams.py            # all diagrams
    python3 scripts/manual_diagrams.py structures  # one of: structures regimes timeline
"""

from __future__ import annotations

import math
import sys
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
from matplotlib.patches import Circle, FancyArrowPatch, Polygon, Rectangle  # noqa: E402

REPO = Path(__file__).resolve().parent.parent
STAGE = REPO / "tests" / "output" / "manual_figures"
DPI = 150

SURFACE = "#8d6e63"  # ground / mesh bed
CHAMBER = "#90a4ae"  # 1D chamber walls
WATER = "#4fa3d1"
WATER_LIGHT = "#bfe0f2"
SEALED = "#c62828"
TEXT = "#263238"

plt.rcParams.update(
    {
        "font.family": "DejaVu Sans",
        "font.size": 9,
        "axes.edgecolor": TEXT,
        "text.color": TEXT,
        "axes.labelcolor": TEXT,
        "xtick.color": TEXT,
        "ytick.color": TEXT,
    }
)


def save(fig: plt.Figure, name: str) -> Path:
    STAGE.mkdir(parents=True, exist_ok=True)
    out = STAGE / name
    fig.savefig(out, dpi=DPI, metadata={"Software": None}, facecolor="white")
    plt.close(fig)
    return out


# --------------------------------------------------------------------------
# The exchange law, mirrored from src/engine/2d/coupling/ExchangeLaw.hpp
# --------------------------------------------------------------------------

G = 9.80665


def phi(x: float, eps: float) -> float:
    if not x > 0.0:
        return 0.0
    if x >= eps:
        return math.sqrt(x)
    inv = 1.0 / math.sqrt(eps)
    return 1.5 * inv * x - 0.5 * inv / eps * x * x


def smoothstep(t: float) -> float:
    t = min(1.0, max(0.0, t))
    return t * t * (3.0 - 2.0 * t)


def softclip(x: float, eps: float) -> float:
    if not x > 0.0:
        return 0.0
    if x >= eps:
        return x
    return x * smoothstep(x / eps)


def softmin(a: float, b: float) -> float:
    if not a > 0.0 or not b > 0.0:
        return 0.0
    lo, hi = min(a, b), max(a, b)
    r = lo / hi
    return lo / (1.0 + r**16) ** (1.0 / 16.0)


def exchange(z: float, l_weir: float, a_orif: float, c: dict, h2: float, h1: float) -> float:
    """Q in m³/s; positive surface → sewer, negative sewer → surface."""
    s2g = math.sqrt(2.0 * G)
    eps = c["h_eps"]
    if h2 > h1:
        hs = h2 - z
        if not hs > 0.0:
            return 0.0
        S = smoothstep(1.0 + (h1 - z) / eps)
        dh_s = hs - softclip(h1 - z, 0.25 * eps)
        weir_free = 2.0 / 3.0 * c["c_w"] * l_weir * s2g * hs * phi(hs, eps)
        weir_sub = c["c_sw"] * l_weir * s2g * hs * phi(dh_s, eps)
        orif_free = c["c_oi"] * a_orif * s2g * phi(hs, eps)
        orif_sub = c["c_oi"] * a_orif * s2g * phi(dh_s, eps)
        return softmin((1 - S) * weir_free + S * weir_sub, (1 - S) * orif_free + S * orif_sub)
    if h1 > h2 and h1 > z:
        head_dry = h1 - z
        S = smoothstep((h2 - z) / (0.1 * head_dry)) if h2 > z else 0.0
        k = c["c_oo"] * a_orif * s2g
        return -k * ((1 - S) * phi(head_dry, eps) + S * phi(h1 - h2, eps))
    return 0.0


DEFAULT = {"c_w": 0.540, "c_sw": 0.360, "c_oi": 0.167, "c_oo": 0.160, "h_eps": 0.02}


# --------------------------------------------------------------------------
# 14_coupling_structures.png
# --------------------------------------------------------------------------


def arrow(ax, p, q, text="", color=TEXT, lw=1.0, style="<->", dy=0.0, ha="center", fs=8):
    ax.add_patch(FancyArrowPatch(p, q, arrowstyle=style, mutation_scale=9, color=color, lw=lw))
    if text:
        ax.text((p[0] + q[0]) / 2, (p[1] + q[1]) / 2 + dy, text, ha=ha, va="bottom", fontsize=fs,
                color=color)


def ground(ax, x0=0.0, x1=10.0, y=6.0, gap=None, label_left=False):
    """Surface line with the 2D water, broken over the opening [gap]."""
    if gap:
        ax.plot([x0, gap[0]], [y, y], color=SURFACE, lw=2.2)
        ax.plot([gap[1], x1], [y, y], color=SURFACE, lw=2.2)
    else:
        ax.plot([x0, x1], [y, y], color=SURFACE, lw=2.2)
    ax.add_patch(Rectangle((x0, y), x1 - x0, 0.9, color=WATER_LIGHT, lw=0, zorder=0))
    ax.plot([x0, x1], [y + 0.9, y + 0.9], color=WATER, lw=1.2)
    if label_left:
        ax.text(x0 + 0.1, y + 0.95, "2D surface water", ha="left", va="bottom", fontsize=7.5,
                color=WATER)
    else:
        ax.text(x1 - 0.1, y + 0.95, "2D surface water", ha="right", va="bottom", fontsize=7.5,
                color=WATER)


def chamber(ax, x0, x1, y0, y1, label=None):
    ax.add_patch(Rectangle((x0, y0), x1 - x0, y1 - y0, facecolor="#f4f6f7",
                           edgecolor=CHAMBER, lw=2.0))
    ax.add_patch(Rectangle((x0, y0), x1 - x0, 0.45 * (y1 - y0), color=WATER, lw=0, alpha=0.75))
    if label:
        ax.text((x0 + x1) / 2, y0 + 0.2, label, ha="center", va="bottom", fontsize=7.5,
                color="white")


def panel(ax, title):
    ax.set_xlim(0, 10)
    ax.set_ylim(0, 9.5)
    ax.set_aspect("equal")
    ax.axis("off")
    ax.set_title(title, fontsize=9.5, fontweight="bold", loc="left", color=TEXT)


def draw_manhole(ax):
    panel(ax, "MANHOLE  junction / divider default")
    ground(ax, gap=(3.9, 6.1))
    chamber(ax, 3.9, 6.1, 1.0, 6.0, "chamber")
    # lid with open fraction
    ax.plot([3.9, 4.5], [6.0, 6.0], color=TEXT, lw=3.5)
    ax.plot([5.5, 6.1], [6.0, 6.0], color=TEXT, lw=3.5)
    ax.text(5.0, 6.15, "lid open\nfraction f", ha="center", va="bottom", fontsize=7.5)
    arrow(ax, (3.9, 0.55), (6.1, 0.55), "D (default 1.2 m)", dy=-0.55)
    ax.text(0.2, 4.6, "weir length  L = πD·f\norifice area  A = πD²/4·f\nchamber area = A\n"
                      "unless CHAMBER_AREA", fontsize=7.5, va="center")
    arrow(ax, (6.6, 6.0), (6.6, 1.0), "", style="<->", color=CHAMBER)
    ax.text(6.75, 3.5, "MaxDepth", fontsize=7.5, va="center", color=CHAMBER)
    ax.text(6.75, 5.75, "rim", fontsize=7.5, va="center", color=SURFACE)


def draw_grate(ax):
    panel(ax, "GRATE  grated inlet")
    ground(ax, gap=(3.4, 6.6))
    chamber(ax, 3.4, 6.6, 1.0, 6.0, "1D chamber")
    for i in range(7):
        x = 3.5 + i * 0.5
        ax.plot([x, x + 0.25], [6.0, 6.0], color=TEXT, lw=3.5)
    arrow(ax, (3.4, 7.6), (6.6, 7.6), "PERIMETER (weir length; default 4√A)", dy=0.05, fs=7.5)
    ax.text(0.2, 4.6, "AREA = hydraulic opening\nL = PERIMETER·f\nA = AREA·f\n"
                      "no diameter", fontsize=7.5, va="center")
    arrow(ax, (3.4, 0.55), (6.6, 0.55), "AREA (plan)", dy=-0.55)


def draw_curb(ax):
    panel(ax, "CURB  curb-opening inlet")
    ground(ax, x0=0.0, x1=6.4, y=6.0, label_left=True)
    ax.plot([6.4, 6.4], [6.0, 7.4], color=SURFACE, lw=2.2)
    ax.plot([6.4, 10.0], [7.4, 7.4], color=SURFACE, lw=2.2)
    ax.text(8.2, 7.5, "curb / sidewalk", ha="center", va="bottom", fontsize=7.5, color=SURFACE)
    chamber(ax, 6.6, 9.4, 1.0, 7.4, "1D chamber")
    # opening in the curb face
    ax.add_patch(Rectangle((6.3, 6.1), 0.4, 0.9, color="white", lw=0))
    ax.plot([6.4, 6.4], [6.0, 6.1], color=SURFACE, lw=2.2)
    arrow(ax, (6.2, 6.1), (6.2, 7.0), "", style="<->")
    ax.text(5.9, 6.55, "opening\nAREA", ha="right", va="center", fontsize=7.5)
    ax.text(0.2, 4.4, "AREA and PERIMETER\n(length of the curb opening)\nresolved like a grate\n"
                      "no diameter", fontsize=7.5, va="center")


def draw_open(ax):
    panel(ax, "OPEN  storage node default")
    ground(ax, gap=(3.6, 8.8), label_left=True)
    poly = Polygon([(3.6, 6.0), (4.2, 1.0), (8.2, 1.0), (8.8, 6.0)], closed=True,
                   facecolor="#f4f6f7", edgecolor=CHAMBER, lw=2.0)
    ax.add_patch(poly)
    ax.add_patch(Polygon([(4.15, 1.4), (4.2, 1.0), (8.2, 1.0), (8.25, 1.4), (8.5, 3.5),
                          (3.9, 3.5)], closed=True, color=WATER, lw=0, alpha=0.75))
    ax.text(6.2, 1.2, "storage node", ha="center", va="bottom", fontsize=7.5, color="white")
    arrow(ax, (3.6, 7.6), (8.8, 7.6), "A = storage area at full depth unless AREA", dy=0.05,
          fs=7.5)
    ax.text(0.2, 4.0, "area-depth curve\n\nL = √(4πA)\nunless PERIMETER\n\nheads track:\n"
                      "coefficients 1.0\nunless COEFFS", fontsize=7.5, va="center")


def draw_outfall(ax):
    panel(ax, "OUTFALL  outfall node default")
    ground(ax, x0=0.0, x1=10.0, y=5.0)
    ax.add_patch(Rectangle((0.3, 2.6), 4.2, 1.2, facecolor="#f4f6f7", edgecolor=CHAMBER, lw=2.0))
    ax.add_patch(Rectangle((0.3, 2.6), 4.2, 0.6, color=WATER, lw=0, alpha=0.75))
    ax.text(2.4, 3.95, "outfall pipe", ha="center", va="bottom", fontsize=7.5, color=CHAMBER)
    arrow(ax, (4.6, 3.1), (5.8, 5.0), "", style="->", color=WATER, lw=1.6)
    ax.text(6.0, 4.5, "discharge to\nthe surface", fontsize=7.5, va="center", color=WATER)
    # spread radius (plan inset)
    ax.add_patch(Circle((8.0, 2.1), 1.5, facecolor=WATER_LIGHT, edgecolor=WATER, lw=1.2, ls="--"))
    ax.plot(8.0, 2.1, "o", color=TEXT, ms=3)
    arrow(ax, (8.0, 2.1), (9.5, 2.1), "SPREAD", dy=0.08, style="->", fs=7.5)
    ax.text(7.4, 0.2, "plan: receiving cells within the radius", ha="center", fontsize=7,
            color=TEXT)
    ax.text(0.2, 7.3, "non-FREE boundary: surface tailwater\nsmoothed over TAILWATER_RELAX (s);\n"
                      "return flow unless a flap gate.\nFREE: one way; no tailwater.",
            fontsize=7.5, va="center")


def structures() -> Path:
    fig, axes = plt.subplots(2, 3, figsize=(10, 6.6))
    draw_manhole(axes[0, 0])
    draw_grate(axes[0, 1])
    draw_curb(axes[0, 2])
    draw_open(axes[1, 0])
    draw_outfall(axes[1, 1])
    key = axes[1, 2]
    key.axis("off")
    key.set_xlim(0, 10)
    key.set_ylim(0, 9.5)
    key.set_title("Shared by every exchange structure", fontsize=10, fontweight="bold",
                  loc="left")
    key.text(0.2, 8.7, (
        "Crest = exchange threshold (CREST):\n"
        "  NODE_RIM  invert + MaxDepth (default)\n"
        "  MESH_BED  the mapped vertex or cell bed\n"
        "  MAX / MIN the higher / lower of the two\n\n"
        "Law (LAW): inherit COUPLING_LAW or set\n"
        "  WEIR_ORIFICE  uses L; A and the coefficients\n"
        "  ORIFICE       legacy map Cd and area; gate at the rim\n\n"
        "Coefficients: COEFFS preset; CW; CSW; COI; COO\n"
        "Regularization head H_EPS (default 0.02 m)\n\n"
        "The GUI shows only the rows a structure uses;\n"
        "an authored value of another key stays read-only."),
        fontsize=7.6, va="top", family="DejaVu Sans")
    fig.tight_layout(w_pad=0.6, h_pad=0.4)
    return save(fig, "14_coupling_structures.png")


# --------------------------------------------------------------------------
# 14_coupling_exchange_regimes.png
# --------------------------------------------------------------------------


def regimes() -> Path:
    fig, (ax, ax2) = plt.subplots(1, 2, figsize=(10, 4.8), gridspec_kw={"width_ratios": [1.5, 1]})
    d, f = 1.2, 1.0
    l_weir, a_orif = math.pi * d * f, math.pi * d * d / 4 * f
    z = 0.0
    hs = [i / 400 for i in range(1, 241)]  # surface head above the crest, m
    s2g = math.sqrt(2 * G)
    # Surface higher than the sewer: free forms (sewer below the crest) …
    weir_free = [2 / 3 * DEFAULT["c_w"] * l_weir * s2g * h * phi(h, DEFAULT["h_eps"]) for h in hs]
    orif_free = [DEFAULT["c_oi"] * a_orif * s2g * phi(h, DEFAULT["h_eps"]) for h in hs]
    blend_free = [exchange(z, l_weir, a_orif, DEFAULT, h, z - 0.5) for h in hs]
    # … and submerged (sewer head 0.30 m above the crest)
    blend_sub = [exchange(z, l_weir, a_orif, DEFAULT, h, z + 0.30) for h in hs]
    # Sewer higher than the surface: surcharge through the lid (negative Q)
    surcharge = [exchange(z, l_weir, a_orif, DEFAULT, z - 0.5, h) for h in hs]
    ax.plot(hs, weir_free, "--", color="#7cb342", lw=1.2, label="free weir  ⅔·Cw·L·√(2g)·hₛ^1.5")
    ax.plot(hs, orif_free, "--", color="#fb8c00", lw=1.2, label="free orifice  Coi·A·√(2g·hₛ)")
    ax.plot(hs, blend_free, color=WATER, lw=2.2, label="drainage; sewer below crest (soft min)")
    ax.plot(hs, blend_sub, color="#1565c0", lw=2.2, ls="-.",
            label="sewer 0.30 m above crest: surcharge below; submerged drainage above")
    ax.plot(hs, surcharge, color=SEALED, lw=2.2, label="surcharge; surface dry  −Coo·A·√(2g·h₁)")
    ax.axhline(0, color=TEXT, lw=0.6)
    ax.axvline(DEFAULT["h_eps"], color="#9e9e9e", lw=0.8, ls=":")
    ax.text(DEFAULT["h_eps"] + 0.01, 1.35, "H_EPS", fontsize=7.5, color="#757575")
    ax.set_xlabel("head above the crest (m): surface head hₛ for drainage; sewer head h₁ for surcharge")
    ax.set_ylabel("exchange Q (m³/s)   + surface → sewer   − sewer → surface")
    ax.set_title("WEIR_ORIFICE regimes for a 1.2 m manhole (DEFAULT coefficients)", fontsize=10,
                 fontweight="bold", loc="left")
    ax.legend(fontsize=7.2, loc="upper left", frameon=False)
    ax.grid(alpha=0.25)

    # Crest policy sketch: rim vs bed in two situations.
    ax2.set_xlim(0, 10)
    ax2.set_ylim(0, 10)
    ax2.axis("off")
    ax2.set_title("CREST: where the exchange threshold sits", fontsize=10, fontweight="bold",
                  loc="left")

    def case(x0, rim, bed, label):
        ax2.add_patch(Rectangle((x0 + 1.2, 1.0), 1.6, rim - 1.0, facecolor="#f4f6f7",
                                edgecolor=CHAMBER, lw=1.8))
        ax2.plot([x0, x0 + 1.2], [bed, bed], color=SURFACE, lw=2.2)
        ax2.plot([x0 + 2.8, x0 + 4.2], [bed, bed], color=SURFACE, lw=2.2)
        ax2.plot([x0 + 1.2, x0 + 2.8], [rim, rim], color=TEXT, lw=3.0)
        ax2.text(x0 + 2.0, 0.3, label, ha="center", fontsize=7.5)
        hi, lo = max(rim, bed), min(rim, bed)
        ax2.annotate("NODE_RIM", (x0 + 2.9, rim), (x0 + 3.0, rim + 0.6), fontsize=7,
                     arrowprops=dict(arrowstyle="-", lw=0.6))
        ax2.annotate("MESH_BED", (x0 + 1.1, bed), (x0 - 0.1, bed + 0.6), fontsize=7,
                     arrowprops=dict(arrowstyle="-", lw=0.6))
        ax2.text(x0 + 2.0, hi + 1.3, "MAX →", ha="center", fontsize=7, color="#1565c0")
        ax2.text(x0 + 2.0, lo - 0.9, "MIN →", ha="center", fontsize=7, color="#1565c0")
        ax2.plot([x0 + 1.0, x0 + 3.0], [hi, hi], color="#1565c0", lw=0.8, ls=":")
        ax2.plot([x0 + 1.0, x0 + 3.0], [lo, lo], color="#1565c0", lw=0.8, ls=":")

    case(0.6, 6.5, 5.3, "rim above the bed\n(raised manhole)")
    case(5.6, 5.3, 6.5, "bed above the rim\n(buried rim)")
    ax2.text(5.0, 9.4, "default NODE_RIM = invert + MaxDepth;\nMESH_BED follows the mapped vertex "
                       "or cell;\nfix a datum mistake before choosing MAX / MIN",
             ha="center", va="top", fontsize=7.5)
    fig.tight_layout(w_pad=1.0)
    return save(fig, "14_coupling_exchange_regimes.png")


# --------------------------------------------------------------------------
# 14_sealed_lid_timeline.png
# --------------------------------------------------------------------------


def timeline() -> Path:
    fig, ax = plt.subplots(figsize=(10, 4.6))
    invert, maxdepth, sur = 0.0, 1.0, 0.5
    rim, blow = invert + maxdepth, invert + maxdepth + sur
    t_blow, t_close, t_seal = 2.0, 5.4, 6.5
    ts = [i / 50 for i in range(0, 451)]

    def head(t):
        if t < t_blow:
            return rim - 0.6 + (blow - (rim - 0.6)) * (t / t_blow) ** 1.4
        if t < t_close:
            # the lid is open: head relaxes to the ponded surface a little above the rim
            return rim + 0.08 + (blow - rim - 0.08) * math.exp(-(t - t_blow) / 0.35)
        if t < t_seal:
            # closing: no exchange; the pond above the rim drains down the node
            return rim + 0.08 - 0.1 * (t - t_close) / (t_seal - t_close)
        # sealed again: the node surcharges toward rim + SurDepth
        return rim - 0.02 + 0.32 * (1 - math.exp(-(t - t_seal) / 1.2))

    hs = [head(t) for t in ts]
    closing = "#8d6e00"
    ax.axvspan(0, t_blow, color="#fdecea", lw=0, zorder=0)
    ax.axvspan(t_blow, t_close, color="#e3f2fd", lw=0, zorder=0)
    ax.axvspan(t_close, t_seal, color="#fff4d6", lw=0, zorder=0)
    ax.axvspan(t_seal, 9, color="#fdecea", lw=0, zorder=0)
    ax.plot(ts, hs, color=WATER, lw=2.4, label="node head (HGL)")
    ax.axhline(rim, color=SURFACE, lw=1.8, label="rim = invert + MaxDepth (exchange threshold while blown out)")
    ax.axhline(blow, color=SEALED, lw=1.8, ls="--", label="rim + SurDepth (the sealed lid holds up to here)")
    ax.plot([t_blow], [blow], marker="X", color=SEALED, ms=11, zorder=5)
    ax.annotate("blowout: lid opens; the head drops to the rim;\nnode ponds on its 2D footprint",
                (t_blow, blow), (t_blow + 0.25, blow + 0.28), fontsize=8,
                arrowprops=dict(arrowstyle="->", lw=0.8))
    ax.plot([t_close], [head(t_close)], marker="o", mfc="white", mec=closing, mew=1.8,
            ms=9, zorder=5)
    ax.annotate("expiry: the lid closes; exchange stops;\nthe pond drains down the node",
                (t_close, head(t_close)), (t_close + 0.2, blow + 0.28), fontsize=8,
                arrowprops=dict(arrowstyle="->", lw=0.8))
    ax.plot([t_seal], [head(t_seal)], marker="o", color=SEALED, ms=7, zorder=5)
    ax.annotate("sealed again once the\nhead is back at the rim",
                (t_seal, head(t_seal)), (t_seal + 0.3, rim - 0.42), fontsize=8,
                arrowprops=dict(arrowstyle="->", lw=0.8))
    ax.text(t_blow / 2, invert + 0.12, "SEALED\nno exchange; no ponding;\nsurcharge like a sealed junction",
            ha="center", fontsize=8, color=SEALED)
    ax.text((t_blow + t_close) / 2, invert + 0.12, "BLOWN OUT\nexchange both ways at the rim;\n"
                                                    "ponding on the 2D footprint",
            ha="center", fontsize=8, color="#1565c0")
    ax.text((t_close + t_seal) / 2, invert + 0.12, "CLOSING\nno exchange",
            ha="center", fontsize=8, color=closing)
    ax.text((t_seal + 9) / 2, invert + 0.12, "SEALED again\n(blows out again if the head\n"
                                             "reaches rim + SurDepth)",
            ha="center", fontsize=8, color=SEALED)
    ax.annotate("", (t_blow, blow + 0.62), (t_close, blow + 0.62),
                arrowprops=dict(arrowstyle="<->", lw=0.9))
    ax.text((t_blow + t_close) / 2, blow + 0.66, "BLOWOUT_DURATION (per node; default 24 h)",
            ha="center", fontsize=8)
    ax.set_xlim(0, 9)
    ax.set_ylim(invert, blow + 0.95)
    ax.set_xlabel("time")
    ax.set_ylabel("head above the invert (m)")
    ax.set_xticks([])
    ax.set_title("A coupled manhole with SurDepth > 0: sealed lid; blowout; closing; sealed again",
                 fontsize=10, fontweight="bold", loc="left")
    ax.legend(fontsize=7.5, loc="upper left", bbox_to_anchor=(0.0, -0.08), ncol=1, frameon=False)
    ax.grid(alpha=0.2, axis="y")
    fig.tight_layout()
    return save(fig, "14_sealed_lid_timeline.png")


DIAGRAMS = {"structures": structures, "regimes": regimes, "timeline": timeline}


def main(argv: list[str]) -> int:
    names = argv or list(DIAGRAMS)
    for name in names:
        if name not in DIAGRAMS:
            print(f"unknown diagram '{name}'; choose from {', '.join(DIAGRAMS)}", file=sys.stderr)
            return 2
        out = DIAGRAMS[name]()
        from struct import unpack

        with out.open("rb") as fh:
            w, h = unpack(">II", fh.read(24)[16:24])
        print(f"  {out.relative_to(REPO)}  {w}x{h}  {out.stat().st_size // 1024} KB")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
