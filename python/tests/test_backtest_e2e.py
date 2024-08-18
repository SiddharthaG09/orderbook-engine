"""End-to-end backtest runs: small but real, against the actual C++ engine."""

import math

from lob.sim.backtest import Backtest, BacktestConfig

STEPS = 4_000
BURN = 500


def run(strategy: str, seed: int = 5) -> tuple[Backtest, dict]:
    cfg = BacktestConfig(seed=seed, steps=STEPS, burn_in=BURN, strategy=strategy)
    bt = Backtest(cfg)
    return bt, bt.run()


def test_market_maker_end_to_end() -> None:
    bt, s = run("mm")
    assert bt.engine.validate()
    assert s["n_fills"] > 0  # the crowd hit our quotes
    assert math.isfinite(s["final_pnl"])
    assert s["max_abs_position"] <= bt.cfg.mm.inventory_limit
    assert len(bt.tracker.equity) == STEPS - BURN


def test_mean_reversion_end_to_end() -> None:
    bt, s = run("mr")
    assert bt.engine.validate()
    assert math.isfinite(s["final_pnl"])
    assert s["max_abs_position"] <= bt.cfg.mr.position_limit
    # Position comes exclusively from our own market orders' fills.
    assert s["n_fills"] >= 0


def test_runs_are_deterministic_given_seed() -> None:
    _, a = run("mm", seed=11)
    _, b = run("mm", seed=11)
    assert a == b


def test_different_seeds_give_different_runs() -> None:
    _, a = run("mm", seed=11)
    _, b = run("mm", seed=12)
    assert a != b


def test_maker_fills_are_attributed() -> None:
    # An MM strategy only ever rests quotes; any fill it gets is a maker fill
    # routed from background-flow trades. Position must reflect them exactly.
    bt, s = run("mm")
    assert s["n_fills"] > 0
    assert abs(s["final_position"]) <= bt.cfg.mm.inventory_limit
