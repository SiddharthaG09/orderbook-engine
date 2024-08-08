"""Synthetic market: a latent fair-price random walk plus Poisson background
order flow that keeps a live limit order book trading around it.

One ``np.random.Generator`` drives everything, so a seed pins the entire
market evolution. The latent price is hidden simulator state — strategies only
ever see the book the crowd produces.
"""

from __future__ import annotations

from dataclasses import dataclass

import numpy as np

from lob import OrderType, RejectReason, Side, Trade


@dataclass
class FeedConfig:
    min_price: int = 0
    max_price: int = 200_000
    start_price: int = 100_000
    sigma_ticks: float = 1.5  # stdev of the latent mid's per-step move
    edge_margin: int = 5_000  # latent mid keeps this far from band edges
    lambda_limits: float = 6.0  # mean limit-order arrivals per step
    lambda_markets: float = 0.5  # mean market-order arrivals per step
    lambda_cancels: float = 5.0  # mean cancel attempts per step
    offset_p: float = 0.12  # geometric(p) distance of limits from the mid
    size_mu: float = 2.8  # lognormal size parameters (~20 lots median)
    size_sigma: float = 0.8


class LatentPrice:
    """Tick-valued Gaussian random walk, reflected off a margin inside the band."""

    def __init__(self, cfg: FeedConfig, rng: np.random.Generator) -> None:
        self._cfg = cfg
        self._rng = rng
        self.mid: int = cfg.start_price

    def step(self) -> int:
        move = int(round(self._rng.normal(0.0, self._cfg.sigma_ticks)))
        lo = self._cfg.min_price + self._cfg.edge_margin
        hi = self._cfg.max_price - self._cfg.edge_margin
        self.mid = int(np.clip(self.mid + move, lo, hi))
        return self.mid


class BackgroundFlow:
    """The anonymous crowd: places resting liquidity around the latent mid,
    cancels its own stale orders, and sends market orders that take.

    Returns every trade its actions cause, so the backtest can route fills
    that touch strategy orders to the accountant.
    """

    def __init__(self, cfg: FeedConfig, engine, rng: np.random.Generator,
                 first_id: int = 1_000_000_000) -> None:
        self._cfg = cfg
        self._engine = engine
        self._rng = rng
        self._next_id = first_id
        self.live: list[int] = []  # ids we believe are resting (may be stale)

    def step(self, mid: int) -> list[Trade]:
        cfg = self._cfg
        rng = self._rng
        trades: list[Trade] = []

        n_limits = rng.poisson(cfg.lambda_limits)
        n_markets = rng.poisson(cfg.lambda_markets)
        n_cancels = rng.poisson(cfg.lambda_cancels)

        for _ in range(n_limits):
            side = Side.BUY if rng.random() < 0.5 else Side.SELL
            offset = 1 + int(rng.geometric(cfg.offset_p))
            price = mid - offset if side == Side.BUY else mid + offset
            price = int(np.clip(price, cfg.min_price, cfg.max_price))
            qty = self._size()
            oid = self._next_id
            self._next_id += 1
            res, ts = self._engine.submit(oid, side, OrderType.LIMIT, price, qty)
            trades.extend(ts)
            if res.rested:
                self.live.append(oid)

        for _ in range(n_cancels):
            if not self.live:
                break
            j = int(rng.integers(len(self.live)))
            oid = self.live[j]
            self.live[j] = self.live[-1]
            self.live.pop()
            self._engine.cancel(oid)  # UNKNOWN if it was filled meanwhile: fine

        for _ in range(n_markets):
            side = Side.BUY if rng.random() < 0.5 else Side.SELL
            oid = self._next_id
            self._next_id += 1
            res, ts = self._engine.submit(oid, side, OrderType.MARKET, 0, self._size())
            assert res.reject == RejectReason.NONE
            trades.extend(ts)

        return trades

    def _size(self) -> int:
        return max(1, int(self._rng.lognormal(self._cfg.size_mu, self._cfg.size_sigma)))
