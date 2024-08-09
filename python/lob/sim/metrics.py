"""Fill accounting and risk metrics.

Everything internal stays in integer ticks and lots (exact, like the engine);
floats appear only in derived statistics. Sharpe here is computed on per-step
PnL differences and annualized by a caller-supplied ``periods_per_year`` —
with synthetic data the annualization is a labeling convention, not a claim.
"""

from __future__ import annotations

from dataclasses import dataclass, field

import numpy as np

from lob import Side


@dataclass
class Accountant:
    """One trader's position/cash ledger, marked to mid."""

    position: int = 0
    cash: int = 0  # tick * lots
    notional_traded: int = 0
    n_fills: int = 0

    def on_fill(self, side: Side, price: int, qty: int) -> None:
        sign = 1 if side == Side.BUY else -1
        self.position += sign * qty
        self.cash -= sign * qty * price
        self.notional_traded += qty * price
        self.n_fills += 1

    def equity(self, mid: float) -> float:
        return float(self.cash) + float(self.position) * mid


def step_pnl(equity: np.ndarray) -> np.ndarray:
    """Per-step PnL in tick*lots (absolute differences, not returns — equity
    starts at 0 so ratios are meaningless)."""
    eq = np.asarray(equity, dtype=float)
    return np.diff(eq)


def sharpe(pnl: np.ndarray, periods_per_year: float = 252.0) -> float:
    pnl = np.asarray(pnl, dtype=float)
    if pnl.size < 2:
        return 0.0
    sd = float(pnl.std(ddof=1))
    if sd == 0.0:
        return 0.0
    return float(pnl.mean()) / sd * float(np.sqrt(periods_per_year))


def max_drawdown(equity: np.ndarray) -> float:
    """Largest peak-to-trough fall of the equity curve, in tick*lots."""
    eq = np.asarray(equity, dtype=float)
    if eq.size == 0:
        return 0.0
    peaks = np.maximum.accumulate(eq)
    return float((peaks - eq).max())


@dataclass
class EquityTracker:
    """Records the equity curve and position path during a run."""

    accountant: Accountant
    equity: list[float] = field(default_factory=list)
    position: list[int] = field(default_factory=list)
    mids: list[float] = field(default_factory=list)

    def record(self, mid: float) -> None:
        self.equity.append(self.accountant.equity(mid))
        self.position.append(self.accountant.position)
        self.mids.append(mid)

    def summary(self, periods_per_year: float) -> dict[str, float]:
        eq = np.asarray(self.equity, dtype=float)
        pnl = step_pnl(eq)
        pos = np.asarray(self.position, dtype=float)
        return {
            "final_pnl": float(eq[-1]) if eq.size else 0.0,
            "sharpe": sharpe(pnl, periods_per_year),
            "max_drawdown": max_drawdown(eq),
            "n_fills": float(self.accountant.n_fills),
            "notional_traded": float(self.accountant.notional_traded),
            "mean_abs_position": float(np.abs(pos).mean()) if pos.size else 0.0,
            "max_abs_position": float(np.abs(pos).max()) if pos.size else 0.0,
        }
