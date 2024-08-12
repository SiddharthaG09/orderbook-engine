"""Strategies. Each consumes a small StrategyContext protocol (submit/cancel/
position/BBO), so unit tests drive them with a fake and the backtest provides
the real one bound to the engine.

Prices/sizes are integer ticks/lots end to end.
"""

from __future__ import annotations

from collections import deque
from dataclasses import dataclass
from typing import Protocol

import numpy as np

from lob import Side


class StrategyContext(Protocol):
    @property
    def position(self) -> int: ...

    def best_bid(self) -> int | None: ...
    def best_ask(self) -> int | None: ...
    def submit_limit(self, side: Side, price: int, qty: int) -> int | None: ...
    def submit_market(self, side: Side, qty: int) -> None: ...
    def cancel(self, oid: int) -> None: ...


def book_mid(ctx: StrategyContext) -> float | None:
    bb, ba = ctx.best_bid(), ctx.best_ask()
    if bb is None or ba is None:
        return None
    return (bb + ba) / 2.0


@dataclass
class MMConfig:
    half_spread: int = 4  # base half-spread (ticks)
    quote_size: int = 20
    requote_every: int = 5  # steps between requotes
    inventory_limit: int = 200  # hard cap per direction (lots)
    gamma: float = 0.02  # reservation-price skew per lot of inventory
    vol_window: int = 64  # realized-vol lookback (mids)
    vol_mult: float = 0.5  # extra half-spread per tick of realized stdev


class MarketMaker:
    """Inventory-aware symmetric quoting, Avellaneda–Stoikov-inspired.

    Reservation price r = mid − γ·inventory (γ absorbs the σ² term of the
    original model; the realized-vol term instead widens the spread). Quotes
    are sized so a full fill can never breach the inventory cap, and the side
    that would breach it is simply not quoted.
    """

    def __init__(self, cfg: MMConfig, ctx: StrategyContext) -> None:
        self.cfg = cfg
        self.ctx = ctx
        self._quotes: list[int] = []
        self._mids: deque[float] = deque(maxlen=cfg.vol_window)

    def on_step(self, t: int) -> None:
        mid = book_mid(self.ctx)
        if mid is not None:
            self._mids.append(mid)
        if t % self.cfg.requote_every != 0 or mid is None:
            return

        for oid in self._quotes:
            self.ctx.cancel(oid)
        self._quotes.clear()

        inv = self.ctx.position
        sigma = 0.0
        if len(self._mids) >= 8:
            sigma = float(np.std(np.diff(np.asarray(self._mids))))
        r = mid - self.cfg.gamma * inv
        hs = self.cfg.half_spread + int(round(self.cfg.vol_mult * sigma))
        bid = int(np.floor(r)) - hs
        ask = int(np.ceil(r)) + hs

        cap = self.cfg.inventory_limit
        bid_size = min(self.cfg.quote_size, cap - inv)
        ask_size = min(self.cfg.quote_size, cap + inv)
        if bid_size > 0:
            oid = self.ctx.submit_limit(Side.BUY, bid, bid_size)
            if oid is not None:
                self._quotes.append(oid)
        if ask_size > 0:
            oid = self.ctx.submit_limit(Side.SELL, ask, ask_size)
            if oid is not None:
                self._quotes.append(oid)


@dataclass
class MRConfig:
    window: int = 128  # z-score lookback (mids)
    z_enter: float = 2.0
    z_exit: float = 0.5
    trade_size: int = 10
    position_limit: int = 50


class MeanReversion:
    """Classic z-score reversion on the book mid, executed with market orders:
    fade |z| ≥ z_enter, flatten when |z| ≤ z_exit, hard position cap."""

    def __init__(self, cfg: MRConfig, ctx: StrategyContext) -> None:
        self.cfg = cfg
        self.ctx = ctx
        self._mids: deque[float] = deque(maxlen=cfg.window)

    def on_step(self, t: int) -> None:
        mid = book_mid(self.ctx)
        if mid is None:
            return
        self._mids.append(mid)
        if len(self._mids) < self.cfg.window:
            return
        arr = np.asarray(self._mids)
        sd = float(arr.std())
        if sd == 0.0:
            return
        z = (mid - float(arr.mean())) / sd

        pos = self.ctx.position
        cfg = self.cfg
        if abs(z) <= cfg.z_exit and pos != 0:
            side = Side.SELL if pos > 0 else Side.BUY
            self.ctx.submit_market(side, abs(pos))
        elif z >= cfg.z_enter and pos > -cfg.position_limit:
            self.ctx.submit_market(Side.SELL, min(cfg.trade_size, cfg.position_limit + pos))
        elif z <= -cfg.z_enter and pos < cfg.position_limit:
            self.ctx.submit_market(Side.BUY, min(cfg.trade_size, cfg.position_limit - pos))
