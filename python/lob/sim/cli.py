"""CLI: run a backtest and print (optionally plot) the results.

    lob-backtest --strategy mm --steps 50000 --seed 7 --plot-dir docs/img
"""

from __future__ import annotations

import argparse
from pathlib import Path

from .backtest import Backtest, BacktestConfig

SUMMARY_ORDER = [
    "final_pnl",
    "sharpe",
    "max_drawdown",
    "n_fills",
    "notional_traded",
    "mean_abs_position",
    "max_abs_position",
    "final_position",
]


def run_one(strategy: str, steps: int, seed: int, plot_dir: str | None,
            kappa: float = 0.0, sigma: float = 1.5) -> dict[str, float]:
    cfg = BacktestConfig(seed=seed, steps=steps, strategy=strategy)
    cfg.feed.mean_revert_kappa = kappa
    cfg.feed.sigma_ticks = sigma
    bt = Backtest(cfg)
    summary = bt.run()

    tag = strategy + (f"_ou{kappa:g}" if kappa > 0 else "")
    print(f"\n=== {tag} | steps={steps} seed={seed} ===")
    for k in SUMMARY_ORDER:
        print(f"  {k:>18}: {summary[k]:,.2f}")

    if plot_dir is not None:
        path = plot(bt, tag, Path(plot_dir))
        print(f"  plot: {path}")
    return summary


def plot(bt: Backtest, strategy: str, outdir: Path) -> Path:
    import matplotlib

    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    tr = bt.tracker
    x = range(len(tr.equity))
    fig, axes = plt.subplots(3, 1, figsize=(11, 7.5), sharex=True)
    axes[0].plot(x, tr.mids, lw=0.6, color="tab:gray")
    axes[0].set_ylabel("book mid (ticks)")
    axes[1].plot(x, tr.equity, lw=0.8, color="tab:blue")
    axes[1].set_ylabel("equity (tick·lots)")
    axes[1].grid(alpha=0.3)
    axes[2].plot(x, tr.position, lw=0.8, color="tab:orange")
    axes[2].set_ylabel("position (lots)")
    axes[2].set_xlabel("step (after burn-in)")
    axes[2].grid(alpha=0.3)
    fig.suptitle(f"{strategy} backtest — seed {bt.cfg.seed}, {bt.cfg.steps} steps")
    fig.tight_layout()
    outdir.mkdir(parents=True, exist_ok=True)
    out = outdir / f"backtest_{strategy}.png"
    fig.savefig(out, dpi=150)
    return out


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(prog="lob-backtest", description=__doc__)
    ap.add_argument("--strategy", choices=["mm", "mr", "both"], default="both")
    ap.add_argument("--steps", type=int, default=50_000)
    ap.add_argument("--seed", type=int, default=7)
    ap.add_argument("--plot-dir", default=None, help="directory for PNG plots (off by default)")
    ap.add_argument("--kappa", type=float, default=0.0,
                    help="OU mean-reversion strength of the latent price (0 = random walk)")
    ap.add_argument("--sigma", type=float, default=1.5,
                    help="per-step stdev of the latent price (ticks)")
    args = ap.parse_args(argv)

    strategies = ["mm", "mr"] if args.strategy == "both" else [args.strategy]
    for s in strategies:
        run_one(s, args.steps, args.seed, args.plot_dir, kappa=args.kappa, sigma=args.sigma)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
