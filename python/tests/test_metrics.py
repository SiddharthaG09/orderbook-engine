import numpy as np
import pytest

from lob import Side
from lob.sim.metrics import Accountant, EquityTracker, max_drawdown, sharpe, step_pnl


def test_accountant_long_round_trip() -> None:
    a = Accountant()
    a.on_fill(Side.BUY, 100, 10)  # long 10 @ 100
    assert a.position == 10
    assert a.cash == -1_000
    assert a.equity(mid=100.0) == 0.0  # flat mark right after the trade
    assert a.equity(mid=105.0) == 50.0  # +5 ticks on 10 lots

    a.on_fill(Side.SELL, 105, 10)  # close at 105
    assert a.position == 0
    assert a.cash == 50
    assert a.equity(mid=999.0) == 50.0  # flat: mark no longer matters
    assert a.n_fills == 2
    assert a.notional_traded == 100 * 10 + 105 * 10


def test_accountant_short_side() -> None:
    a = Accountant()
    a.on_fill(Side.SELL, 200, 5)
    assert a.position == -5
    assert a.cash == 1_000
    assert a.equity(mid=190.0) == 50.0  # short profits when mid falls
    assert a.equity(mid=210.0) == -50.0


def test_step_pnl_and_sharpe_hand_computed() -> None:
    eq = np.array([0.0, 1.0, 3.0, 2.0])
    pnl = step_pnl(eq)
    assert pnl.tolist() == [1.0, 2.0, -1.0]
    # mean = 2/3, sample std = sqrt(7/3); annualization sqrt(9) = 3
    expected = (2.0 / 3.0) / np.sqrt(7.0 / 3.0) * 3.0
    assert sharpe(pnl, periods_per_year=9.0) == pytest.approx(expected)


def test_sharpe_degenerate_cases() -> None:
    assert sharpe(np.array([]), 252.0) == 0.0
    assert sharpe(np.array([1.0]), 252.0) == 0.0
    assert sharpe(np.array([2.0, 2.0, 2.0]), 252.0) == 0.0  # zero variance


def test_max_drawdown_hand_computed() -> None:
    eq = np.array([100.0, 120.0, 90.0, 130.0, 110.0])
    # Peak 120 -> trough 90 = 30; later peak 130 -> 110 = 20.
    assert max_drawdown(eq) == 30.0
    assert max_drawdown(np.array([1.0, 2.0, 3.0])) == 0.0  # monotone up
    assert max_drawdown(np.array([])) == 0.0


def test_equity_tracker_summary() -> None:
    a = Accountant()
    t = EquityTracker(a)
    t.record(100.0)
    a.on_fill(Side.BUY, 100, 1)
    t.record(102.0)  # +2
    t.record(101.0)  # -1
    s = t.summary(periods_per_year=252.0)
    assert s["final_pnl"] == pytest.approx(1.0)
    assert s["max_drawdown"] == pytest.approx(1.0)
    assert s["n_fills"] == 1.0
    assert s["max_abs_position"] == 1.0
