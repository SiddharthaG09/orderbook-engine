"""Binding-level parity spot checks against scenarios the C++ suite pins down."""

import pytest

from lob import Engine, OrderType, RejectReason, Side


@pytest.fixture
def eng() -> Engine:
    return Engine(min_price=0, max_price=10_000)


def test_limit_rests_and_sets_bbo(eng: Engine) -> None:
    res, trades = eng.submit(1, Side.BUY, OrderType.LIMIT, 100, 10)
    assert res.accepted and res.rested and res.filled == 0
    assert trades == []
    assert eng.best_bid() == 100
    assert eng.best_ask() is None


def test_cross_emits_trades_at_maker_price(eng: Engine) -> None:
    eng.submit(1, Side.SELL, OrderType.LIMIT, 101, 5)
    res, trades = eng.submit(2, Side.BUY, OrderType.LIMIT, 103, 8)
    assert res.filled == 5 and res.rested
    assert len(trades) == 1
    t = trades[0]
    assert (t.taker_id, t.maker_id, t.price, t.qty) == (2, 1, 101, 5)
    assert eng.best_bid() == 103  # remainder rested
    assert eng.best_ask() is None


def test_ioc_and_market_never_rest(eng: Engine) -> None:
    eng.submit(1, Side.SELL, OrderType.LIMIT, 101, 5)
    res, trades = eng.submit(2, Side.BUY, OrderType.IOC, 105, 9)
    assert res.filled == 5 and not res.rested
    assert len(trades) == 1
    res, trades = eng.submit(3, Side.BUY, OrderType.MARKET, 0, 9)
    assert res.accepted and res.filled == 0 and trades == []


def test_cancel_and_rejects(eng: Engine) -> None:
    eng.submit(1, Side.BUY, OrderType.LIMIT, 100, 10)
    assert eng.cancel(1) == RejectReason.NONE
    assert eng.cancel(1) == RejectReason.UNKNOWN_ORDER
    res, _ = eng.submit(2, Side.BUY, OrderType.LIMIT, 100, 0)
    assert res.reject == RejectReason.BAD_QTY
    res, _ = eng.submit(2, Side.BUY, OrderType.LIMIT, 99_999, 5)
    assert res.reject == RejectReason.PRICE_OUT_OF_BAND


def test_modify_priority_semantics(eng: Engine) -> None:
    eng.submit(1, Side.SELL, OrderType.LIMIT, 101, 10)
    eng.submit(2, Side.SELL, OrderType.LIMIT, 101, 10)
    res, _ = eng.modify(1, 101, 4)  # decrease: keeps front-of-queue priority
    assert res.accepted
    _, trades = eng.submit(3, Side.BUY, OrderType.LIMIT, 101, 5)
    assert [t.maker_id for t in trades] == [1, 2]
    assert [t.qty for t in trades] == [4, 1]


def test_depth_and_views(eng: Engine) -> None:
    eng.submit(1, Side.BUY, OrderType.LIMIT, 100, 10)
    eng.submit(2, Side.BUY, OrderType.LIMIT, 100, 5)
    eng.submit(3, Side.BUY, OrderType.LIMIT, 99, 1)
    levels = eng.depth(Side.BUY, 10)
    assert [(lv.price, lv.qty, lv.orders) for lv in levels] == [(100, 15, 2), (99, 1, 1)]
    v = eng.find(2)
    assert v is not None and v.side == Side.BUY and v.remaining == 5
    assert eng.find(99) is None
    assert eng.open_orders() == 3
    assert eng.validate()
