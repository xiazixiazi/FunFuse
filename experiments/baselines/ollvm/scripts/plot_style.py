"""Shared publication style for the FunSp evaluation figures.

Design rules (dataviz skill, adapted to static print PDFs):
- categorical hues in fixed order, never cycled; palette validated (light mode,
  surface #fcfcfb): #2a78d6 #eb6834 #1baf7a #eda100
- text wears ink tokens, never series colors
- thin marks, recessive grid, direct value labels, one legend for >=3 series
- no dual axes (small multiples instead)
"""
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib import font_manager

CJK_REGULAR = "/usr/share/fonts/opentype/noto/NotoSerifCJK-Regular.ttc"
CJK_BOLD = "/usr/share/fonts/opentype/noto/NotoSerifCJK-Bold.ttc"
for f in (CJK_REGULAR, CJK_BOLD):
    try:
        font_manager.fontManager.addfont(f)
    except Exception:
        pass

plt.rcParams.update({
    "font.family": ["Noto Serif CJK SC", "DejaVu Serif"],
    "font.size": 8,
    "axes.titlesize": 8,
    "axes.labelsize": 8,
    "xtick.labelsize": 7,
    "ytick.labelsize": 7,
    "legend.fontsize": 7,
    "axes.unicode_minus": False,
    "axes.linewidth": 0.6,
    "axes.edgecolor": "#52514e",
    "axes.grid": True,
    "grid.alpha": 0.25,
    "grid.linewidth": 0.4,
    "xtick.direction": "in",
    "ytick.direction": "in",
    "savefig.bbox": "tight",
    "savefig.pad_inches": 0.02,
    "figure.dpi": 150,
})

PALETTE = ["#2a78d6", "#eb6834", "#1baf7a", "#eda100"]  # validated slots 1-4
INK = "#0b0b0b"
INK2 = "#52514e"

def annotate_line(ax, x, text, color=INK2):
    ax.axvline(x, color=color, linestyle="--", linewidth=0.8, zorder=2)
    ymax = ax.get_ylim()[1]
    ax.text(x, ymax * 0.97, text, color=color, fontsize=7, ha="left",
            va="top", rotation=0, transform=ax.get_xaxis_transform())


def style_ax(ax):
    for spine in ("top", "right"):
        ax.spines[spine].set_visible(False)


def save(fig, path):
    """Save one figure in BOTH PDF (vector, for the paper) and PNG
    (raster, for reports/README). `path` may carry either extension;
    both files are written next to it."""
    import os
    os.makedirs(os.path.dirname(path), exist_ok=True)
    base = os.path.splitext(path)[0]
    fig.savefig(base + ".pdf", format="pdf")
    fig.savefig(base + ".png", format="png", dpi=200)
    plt.close(fig)
    print(f"  -> {base}.pdf / {base}.png")
