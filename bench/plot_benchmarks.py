#!/usr/bin/env python3
"""Render committed benchmark plots from raw benchmark outputs.

Inputs (produced by the run commands in BENCHMARKS.md):
  docs/data/latency.csv     -- lob_latency --csv= output, both impls appended
  docs/data/throughput.json -- lob_bench --benchmark_format=json output

Outputs:
  docs/img/latency_percentiles.png
  docs/img/throughput.png

Only stdlib + matplotlib, so it runs in the project venv with no extras.
"""

from __future__ import annotations

import csv
import json
import re
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt

ROOT = Path(__file__).resolve().parent.parent
DATA = ROOT / "docs" / "data"
IMG = ROOT / "docs" / "img"

PCTS = ["p50_ns", "p90_ns", "p99_ns", "p999_ns"]
PCT_LABELS = ["p50", "p90", "p99", "p99.9"]
IMPL_LABELS = {"ladder": "ladder engine", "map": "std::map reference"}


def plot_latency() -> None:
    rows = list(csv.DictReader(open(DATA / "latency.csv")))
    impls = [i for i in ("ladder", "map") if any(r["impl"] == i for r in rows)]
    ops = sorted({r["op"] for r in rows})

    fig, axes = plt.subplots(1, len(impls), figsize=(11, 4.2), sharey=True)
    if len(impls) == 1:
        axes = [axes]
    width = 0.8 / len(PCTS)
    for ax, impl in zip(axes, impls):
        for pi, (pct, label) in enumerate(zip(PCTS, PCT_LABELS)):
            xs, ys, names = [], [], []
            for oi, op in enumerate(ops):
                r = next((r for r in rows if r["impl"] == impl and r["op"] == op), None)
                if r:
                    v = int(r[pct])
                    xs.append(oi + pi * width)
                    # 0 means "below one clock tick" (~41.7ns on Apple Silicon);
                    # draw it at the tick height so it survives the log scale.
                    ys.append(v if v > 0 else 42)
                    names.append(str(v) if v > 0 else "<42")
            bars = ax.bar(xs, ys, width=width, label=label)
            ax.bar_label(bars, labels=names, fontsize=7, rotation=90, padding=2)
        ax.set_yscale("log")
        ax.set_xticks([i + 1.5 * width for i in range(len(ops))])
        ax.set_xticklabels(ops)
        ax.set_title(IMPL_LABELS.get(impl, impl))
        ax.grid(axis="y", alpha=0.3)
    axes[0].set_ylabel("per-op latency (ns, log scale)")
    axes[0].legend(fontsize=8)
    fig.suptitle("Per-op latency percentiles, 100k-order warm book, mixed flow")
    fig.tight_layout()
    fig.savefig(IMG / "latency_percentiles.png", dpi=150)
    print(f"wrote {IMG / 'latency_percentiles.png'}")


NAME_RE = re.compile(r"BM_(\w+)<lob::(\w+)>/(\d+)")


def plot_throughput() -> None:
    data = json.load(open(DATA / "throughput.json"))
    points: dict[tuple[str, str], dict[str, float]] = {}
    for b in data["benchmarks"]:
        if b.get("run_type") == "aggregate" and b.get("aggregate_name") != "median":
            continue
        m = NAME_RE.match(b["name"])
        if not m or "items_per_second" not in b:
            continue
        suite, impl, warm = m.group(1), m.group(2), int(m.group(3))
        key = (suite, f"{warm // 1000}k")
        points.setdefault(("%s/%s" % key)[:40], {})[impl] = b["items_per_second"] / 1e6

    labels = sorted(points)
    engine = [points[k].get("Engine", 0.0) for k in labels]
    ref = [points[k].get("ReferenceBook", 0.0) for k in labels]

    fig, ax = plt.subplots(figsize=(10, 4.2))
    x = range(len(labels))
    b1 = ax.bar([i - 0.2 for i in x], engine, width=0.4, label="ladder engine")
    b2 = ax.bar([i + 0.2 for i in x], ref, width=0.4, label="std::map reference")
    ax.bar_label(b1, fmt="%.1f", fontsize=8)
    ax.bar_label(b2, fmt="%.1f", fontsize=8)
    for i, (e, r) in enumerate(zip(engine, ref)):
        if r > 0:
            ax.annotate(f"{e / r:.1f}x", (i, max(e, r) * 1.06), ha="center", fontsize=9)
    ax.set_xticks(list(x))
    ax.set_xticklabels(labels, fontsize=9)
    ax.set_ylabel("M ops/s")
    ax.set_ylim(0, max(engine + ref) * 1.25)
    ax.grid(axis="y", alpha=0.3)
    ax.legend()
    ax.set_title("Throughput by workload and warm book size (median of repetitions)")
    fig.tight_layout()
    fig.savefig(IMG / "throughput.png", dpi=150)
    print(f"wrote {IMG / 'throughput.png'}")


if __name__ == "__main__":
    IMG.mkdir(parents=True, exist_ok=True)
    plot_latency()
    plot_throughput()
