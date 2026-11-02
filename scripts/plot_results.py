"""plot_results.py - graphs for the report, drawn from the csv files that
bin/buftest and bin/spacetest write into results/.

    python3 scripts/plot_results.py [results_dir]

Makes:
    results/buffer_<pattern>.png   statistics vs read/write mixture, LRU vs MRU
    results/buffer_mix_summary.png physical I/O vs mixture, all patterns side by side
    results/buffer_poolsize.png    physical I/O vs buffer pool size
    results/space_utilization.png  utilization of slotted vs fixed length files

LRU = thick blue line, MRU = thin dashed orange line on top, so both
are visible even when they are equal.
"""
import csv
import os
import sys

import matplotlib
matplotlib.use("Agg")          # no display needed
import matplotlib.pyplot as plt

RES = sys.argv[1] if len(sys.argv) > 1 else "results"

LRU_COL = "#2a78d6"
MRU_COL = "#eb6834"
STYLE = {
    "LRU": dict(color=LRU_COL, marker="o", linestyle="-", linewidth=3.2,
                markersize=6.5, zorder=2),
    "MRU": dict(color=MRU_COL, marker="s", linestyle=(0, (4, 2)), linewidth=1.6,
                markersize=6, markerfacecolor="white", markeredgewidth=1.5,
                zorder=3),
}
TEXT = "#333333"
MUTED = "#666666"
GRID = "#dddddd"

plt.rcParams.update({
    "font.size": 9,
    "axes.edgecolor": "#999999",
    "axes.labelcolor": TEXT,
    "xtick.color": TEXT,
    "ytick.color": TEXT,
    "axes.grid": True,
    "grid.color": GRID,
    "grid.linewidth": 0.6,
    "axes.spines.top": False,
    "axes.spines.right": False,
})


def read_csv(name):
    path = os.path.join(RES, name)
    if not os.path.exists(path):
        print("skipping, not found:", path)
        return []
    with open(path) as f:
        return list(csv.DictReader(f))


def series(rows, pattern, strategy, x, y):
    pts = [(float(r[x]), float(r[y])) for r in rows
           if r["pattern"] == pattern and r["strategy"] == strategy]
    pts.sort()
    return [p[0] for p in pts], [p[1] for p in pts]


def save(fig, name):
    path = os.path.join(RES, name)
    fig.savefig(path, dpi=150, bbox_inches="tight")
    plt.close(fig)
    print("wrote", path)


def fmt(v, pct=False):
    return "%.1f%%" % v if pct else "{:,}".format(int(round(v)))


def headroom(ax, top, frac=0.18):
    """y from 0 to a bit above the largest value"""
    ax.set_ylim(0, top * (1 + frac) if top > 0 else 1)


def end_labels(ax, data, pct=False):
    """last value of each line, written next to its end point"""
    (xa, ya), (xb, yb) = data["LRU"], data["MRU"]
    hi, lo = ("LRU", "MRU") if ya[-1] >= yb[-1] else ("MRU", "LRU")
    lo_dy = 7 if data[lo][1][-1] < 0.05 * ax.get_ylim()[1] else -7
    for s, dy in ((hi, 7), (lo, lo_dy)):
        xs, ys = data[s]
        ax.annotate("%s %s" % (s, fmt(ys[-1], pct)), (xs[-1], ys[-1]),
                    xytext=(6, dy), textcoords="offset points",
                    va="center", fontsize=7.5, color=TEXT)


def close_note(ax, data, pct=False, where="lower right"):
    """note in the panel when LRU and MRU are within 3%"""
    ya, yb = data["LRU"][1], data["MRU"][1]
    gap = max(abs(a - b) for a, b in zip(ya, yb))
    if gap < 0.03 * max(ya + yb):
        unit = "%.1f points" % gap if pct else "%s pages" % fmt(gap)
        y, va = (0.05, "bottom") if where == "lower right" else (0.95, "top")
        ax.text(0.97, y, "LRU and MRU almost equal here\n(largest gap: %s)"
                % unit, transform=ax.transAxes, ha="right", va=va,
                fontsize=7.5, color=MUTED,
                bbox=dict(boxstyle="round,pad=0.3", fc="white", ec=GRID))


def lru_mru_panel(ax, rows, pat, xcol, ycol, scale=1.0, pct=False, labels=True,
                  note_at="lower right"):
    data = {}
    for s in ("LRU", "MRU"):
        xs, ys = series(rows, pat, s, xcol, ycol)
        ys = [scale * v for v in ys]
        data[s] = (xs, ys)
        ax.plot(xs, ys, label=s, **STYLE[s])
    headroom(ax, max(data["LRU"][1] + data["MRU"][1]))
    if labels:
        end_labels(ax, data, pct)
    close_note(ax, data, pct, note_at)
    return data


def buffer_mix():
    rows = read_csv("buffer_mix.csv")
    if not rows:
        return
    patterns = list(dict.fromkeys(r["pattern"] for r in rows))
    pool = rows[0]["pool_size"]
    pages_note = "%s queries, pool of %s pages" % (rows[0]["queries"], pool)

    panels = [
        ("physical_reads", 1, False, "physical reads (pages read from disk)"),
        ("physical_writes", 1, False, "physical writes (dirty pages written to disk)"),
        ("hit_ratio", 100, True, "buffer hit ratio (%)"),
        ("physical_total", 1, False, "total physical I/O (reads + writes)"),
    ]

    for pat in patterns:
        fig, axes = plt.subplots(2, 3, figsize=(13, 7))
        axl = axes.flat

        # logical I/O is same for LRU and MRU, draw it once
        ax = axl[0]
        xs, lr = series(rows, pat, "LRU", "write_pct", "logical_reads")
        _, lw = series(rows, pat, "LRU", "write_pct", "logical_writes")
        _, lr2 = series(rows, pat, "MRU", "write_pct", "logical_reads")
        _, lw2 = series(rows, pat, "MRU", "write_pct", "logical_writes")
        same = (lr == lr2 and lw == lw2)
        ax.plot(xs, lr, color="#444444", marker="o", linewidth=2, markersize=5,
                label="logical reads")
        ax.plot(xs, lw, color="#999999", marker="^", linewidth=2, markersize=5,
                label="logical writes")
        headroom(ax, max(lr + lw), 0.25)
        ax.annotate(fmt(lr[-1]), (xs[-1], lr[-1]), xytext=(6, 0),
                    textcoords="offset points", va="center", fontsize=7.5, color=TEXT)
        ax.annotate(fmt(lw[-1]), (xs[-1], lw[-1]), xytext=(6, 0),
                    textcoords="offset points", va="center", fontsize=7.5, color=TEXT)
        ax.legend(frameon=False, loc="upper left", fontsize=7.5)
        ax.set_title("logical I/O (%s for LRU and MRU)"
                     % ("identical" if same else "LRU run"), fontsize=9, color=TEXT)

        # panels 2-5: LRU vs MRU
        for ax, (col, scale, pct, title) in zip(axl[1:5], panels):
            lru_mru_panel(ax, rows, pat, "write_pct", col, scale, pct)
            ax.set_title(title, fontsize=9, color=TEXT)

        # MRU - LRU
        ax = axl[5]
        xs, a = series(rows, pat, "LRU", "write_pct", "physical_total")
        _, b = series(rows, pat, "MRU", "write_pct", "physical_total")
        diff = [mb - la for la, mb in zip(a, b)]
        cols = [MRU_COL if d > 0 else LRU_COL for d in diff]
        ax.bar(xs, diff, width=6, color=cols, zorder=2)
        ax.axhline(0, color="#999999", linewidth=0.8)
        span = max(abs(d) for d in diff) or 1
        ax.set_ylim(-span * 1.3, span * 1.3)
        ax.text(0.02, 0.97, "above 0: MRU does more I/O (LRU better)",
                transform=ax.transAxes, va="top", fontsize=7.5, color=MUTED)
        ax.text(0.02, 0.03, "below 0: MRU does less I/O (MRU better)",
                transform=ax.transAxes, va="bottom", fontsize=7.5, color=MUTED)
        ax.set_title("MRU minus LRU, total physical I/O (pages)", fontsize=9,
                     color=TEXT)

        for ax in axl:
            ax.set_xlabel("write queries (%)")
            ax.set_xticks(range(0, 101, 20))
            ax.set_xlim(-5, 118)          # room for the end labels
        axl[1].legend(frameon=False, loc="lower left", fontsize=8)

        fig.suptitle("Buffer statistics vs read/write mixture - %s access (%s)"
                     % (pat, pages_note), color=TEXT)
        fig.text(0.5, -0.01,
                 "Logical I/O does not depend on the strategy: LRU and MRU replay the "
                 "same query sequence.  Physical reads and hit ratio stay flat as the "
                 "write % grows,\nbecause a write query only dirties the page it "
                 "fetched - it does not change which pages are fetched.  Writes only "
                 "add physical writes when dirty pages are evicted.",
                 ha="center", va="top", fontsize=8, color=MUTED)
        fig.tight_layout()
        save(fig, "buffer_%s.png" % pat)

    # one figure that compares the patterns, same y scale on all three
    top = max(float(r["physical_total"]) for r in rows)
    fig, axes = plt.subplots(1, len(patterns), figsize=(4.4 * len(patterns), 3.8))
    if len(patterns) == 1:
        axes = [axes]
    for ax, pat in zip(axes, patterns):
        lru_mru_panel(ax, rows, pat, "write_pct", "physical_total")
        ax.set_ylim(0, top * 1.18)
        ax.set_title(pat, color=TEXT)
        ax.set_xlabel("write queries (%)")
        ax.set_xticks(range(0, 101, 20))
        ax.set_xlim(-5, 125)
    axes[0].set_ylabel("physical I/O (pages)")
    axes[-1].legend(frameon=False, loc="lower right", fontsize=8)
    fig.suptitle("Physical I/O vs read/write mixture (%s)" % pages_note, color=TEXT)
    fig.tight_layout()
    save(fig, "buffer_mix_summary.png")


def buffer_pool():
    rows = read_csv("buffer_poolsize.csv")
    if not rows:
        return
    patterns = list(dict.fromkeys(r["pattern"] for r in rows))
    sizes = sorted(set(int(r["pool_size"]) for r in rows))
    top = max(float(r["physical_total"]) for r in rows)
    fig, axes = plt.subplots(1, len(patterns), figsize=(4.4 * len(patterns), 3.8))
    if len(patterns) == 1:
        axes = [axes]
    for ax, pat in zip(axes, patterns):
        lru_mru_panel(ax, rows, pat, "pool_size", "physical_total", labels=False,
                      note_at="upper right")
        ax.set_ylim(0, top * 1.18)
        ax.set_title(pat, color=TEXT)
        ax.set_xlabel("buffer pool size (pages)")
        ax.set_xticks([s for s in sizes if s == sizes[0] or s % 20 == 0])
    axes[0].set_ylabel("physical I/O (pages)")
    axes[-1].legend(frameon=False, loc="center left", fontsize=8)
    fig.suptitle("Physical I/O vs buffer pool size (%s%% writes, %s queries, "
                 "file of %s pages)" % (rows[0]["write_pct"], rows[0]["queries"],
                                        sizes[-1]), color=TEXT)
    fig.tight_layout()
    save(fig, "buffer_poolsize.png")


def space():
    rows = read_csv("space_utilization.csv")
    if not rows:
        return
    labels, util, pages, cut = [], [], [], []
    for r in rows:
        if r["scheme"] == "slotted":
            labels.append("slotted (variable)")
            cut.append(False)
        else:
            lab = "fixed, L=%s" % r["max_len"]
            cut.append(int(r["truncated"]) > 0)
            if cut[-1]:
                lab += " *"
            labels.append(lab)
        util.append(100 * float(r["utilization"]))
        pages.append(int(r["pages"]))

    fig, ax = plt.subplots(figsize=(7, 0.45 * len(rows) + 1.4))
    ys = list(range(len(rows)))[::-1]
    for y, l, u, c in zip(ys, labels, util, cut):
        if l.startswith("slotted"):
            ax.barh(y, u, color="#3a9a5b", height=0.6, zorder=2)
        elif c:
            # truncated records -> hatched
            ax.barh(y, u, color="white", edgecolor="#2a78d6", hatch="////",
                    linewidth=1.2, height=0.6, zorder=2)
        else:
            ax.barh(y, u, color="#2a78d6", height=0.6, zorder=2)
    for y, u, p in zip(ys, util, pages):
        ax.text(u + 1, y, "%.1f %%  (%d pages)" % (u, p), va="center",
                fontsize=8, color=TEXT)
    ax.set_yticks(ys)
    ax.set_yticklabels(labels)
    ax.set_xlim(0, 118)
    ax.set_xlabel("space utilization (%) = record bytes stored / file size")
    ax.grid(axis="y", visible=False)
    ax.set_title("Student table: slotted pages vs fixed length records\n"
                 "(* hatched = some records were cut short to fit, data was lost)",
                 color=TEXT, fontsize=9)
    fig.tight_layout()
    save(fig, "space_utilization.png")


if __name__ == "__main__":
    buffer_mix()
    buffer_pool()
    space()
