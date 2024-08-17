"""Backtest runner: engine + background flow + one strategy + accounting.

Strategy orders live in their own id namespace; every trade the simulation
produces (whether caused by the strategy's own submits or by background flow
hitting a resting strategy quote) is routed through the same accountant, so
maker and taker fills are both captured.
"""

from __future__ import annotations

from dataclasses import dataclass, field

import numpy as np

from lob import Engine, OrderType, Side, Trade

from .feed import BackgroundFlow, FeedConfig, LatentPrice
from .metrics import Accountant, EquityTracker
from .strategies import MarketMaker, MeanReversion, MMConfig, MRConfig

STRATEGY_ID_BASE = 2_000_000_000


@dataclass
class BacktestConfig:
    seed: int = 7
    steps: int = 50_000
    burn_in: int = 1_000  # flow-only steps before the strategy wakes up
    strategy: str = "mm"  # "mm" | "mr"
    feed: FeedConfig = field(default_factory=FeedConfig)
    mm: MMConfig = field(default_factory=MMConfig)
    mr: MRConfig = field(default_factory=MRConfig)
    # Annualization label only: we *call* one step one second of a 6.5h x 252d
    # trading year. Synthetic data — the Sharpe is comparable across runs of
    # this simulator, not across markets.
    periods_per_year: float = 252 * 6.5 * 3600


class _Ctx:
    """The real StrategyContext, bound to a running backtest."""

    def __init__(self, bt: "Backtest") -> None:
        self._bt = bt

    @property
    def position(self) -> int:
        return self._bt.accountant.position

    def best_bid(self) -> int | None:
        return self._bt.engine.best_bid()

    def best_ask(self) -> int | None:
        return self._bt.engine.best_ask()

    def submit_limit(self, side: Side, price: int, qty: int) -> int | None:
        return self._bt.strategy_submit(side, OrderType.LIMIT, price, qty)

    def submit_market(self, side: Side, qty: int) -> None:
        self._bt.strategy_submit(side, OrderType.MARKET, 0, qty)

    def cancel(self, oid: int) -> None:
        self._bt.engine.cancel(oid)
        self._bt.strat_orders.pop(oid, None)


class Backtest:
    def __init__(self, cfg: BacktestConfig) -> None:
        self.cfg = cfg
        f = cfg.feed
        self.engine = Engine(f.min_price, f.max_price, expected_orders=1 << 15)
        self.rng = np.random.default_rng(cfg.seed)
        self.latent = LatentPrice(f, self.rng)
        self.flow = BackgroundFlow(f, self.engine, self.rng)
        self.accountant = Accountant()
        self.tracker = EquityTracker(self.accountant)
        self.strat_orders: dict[int, Side] = {}  # resting strategy orders -> side
        self._next_id = STRATEGY_ID_BASE
        self._last_mid = float(f.start_price)

        ctx = _Ctx(self)
        if cfg.strategy == "mm":
            self.strategy = MarketMaker(cfg.mm, ctx)
        elif cfg.strategy == "mr":
            self.strategy = MeanReversion(cfg.mr, ctx)
        else:
            raise ValueError(f"unknown strategy {cfg.strategy!r}")

    # -- fill routing ------------------------------------------------------

    def strategy_submit(self, side: Side, type_: OrderType, price: int, qty: int) -> int | None:
        oid = self._next_id
        self._next_id += 1
        res, trades = self.engine.submit(oid, side, type_, price, qty)
        if res.rested:
            self.strat_orders[oid] = side
        for t in trades:
            if t.taker_id == oid:
                self.accountant.on_fill(side, t.price, t.qty)
            self._maybe_maker_fill(t)
        return oid if res.rested else None

    def _maybe_maker_fill(self, t: Trade) -> None:
        mside = self.strat_orders.get(t.maker_id)
        if mside is None:
            return
        self.accountant.on_fill(mside, t.price, t.qty)
        if self.engine.find(t.maker_id) is None:  # fully consumed
            self.strat_orders.pop(t.maker_id, None)

    # -- run loop ----------------------------------------------------------

    def mid(self) -> float:
        bb, ba = self.engine.best_bid(), self.engine.best_ask()
        if bb is not None and ba is not None:
            self._last_mid = (bb + ba) / 2.0
        return self._last_mid

    def run(self) -> dict[str, float]:
        cfg = self.cfg
        for t in range(cfg.steps):
            latent_mid = self.latent.step()
            for trade in self.flow.step(latent_mid):
                self._maybe_maker_fill(trade)
            if t >= cfg.burn_in:
                self.strategy.on_step(t)
                self.tracker.record(self.mid())
        summary = self.tracker.summary(cfg.periods_per_year)
        summary["steps"] = float(cfg.steps)
        summary["final_position"] = float(self.accountant.position)
        return summary
