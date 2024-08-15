from dataclasses import dataclass, field

from lob import Side
from lob.sim.strategies import MarketMaker, MeanReversion, MMConfig, MRConfig


@dataclass
class FakeCtx:
    """Records strategy actions; the test scripts the market it sees."""

    mid: float | None = 100_000.0
    position: int = 0
    limits: list[tuple[Side, int, int]] = field(default_factory=list)
    markets: list[tuple[Side, int]] = field(default_factory=list)
    cancels: list[int] = field(default_factory=list)
    _next: int = 1

    def best_bid(self):
        return None if self.mid is None else int(self.mid) - 1

    def best_ask(self):
        return None if self.mid is None else int(self.mid) + 1

    def submit_limit(self, side, price, qty):
        self.limits.append((side, price, qty))
        self._next += 1
        return self._next - 1

    def submit_market(self, side, qty):
        self.markets.append((side, qty))

    def cancel(self, oid):
        self.cancels.append(oid)


def test_mm_quotes_both_sides_around_mid() -> None:
    ctx = FakeCtx()
    mm = MarketMaker(MMConfig(half_spread=4, requote_every=1), ctx)
    mm.on_step(0)
    assert len(ctx.limits) == 2
    (bside, bpx, bqty), (aside, apx, aqty) = ctx.limits
    assert bside == Side.BUY and aside == Side.SELL
    assert bpx < ctx.mid < apx
    assert apx - bpx >= 8  # at least twice the base half-spread
    assert bqty == aqty == 20


def test_mm_skews_quotes_down_when_long() -> None:
    flat = FakeCtx()
    MarketMaker(MMConfig(requote_every=1, gamma=0.05), flat).on_step(0)
    long = FakeCtx(position=100)
    MarketMaker(MMConfig(requote_every=1, gamma=0.05), long).on_step(0)
    # Long inventory pushes the reservation price (and both quotes) down.
    assert long.limits[0][1] < flat.limits[0][1]
    assert long.limits[1][1] < flat.limits[1][1]


def test_mm_stops_bidding_at_inventory_cap() -> None:
    ctx = FakeCtx(position=200)
    MarketMaker(MMConfig(requote_every=1, inventory_limit=200), ctx).on_step(0)
    sides = [s for s, _, _ in ctx.limits]
    assert Side.BUY not in sides  # cap reached: no more buying
    assert Side.SELL in sides


def test_mm_sizes_quotes_to_never_breach_cap() -> None:
    ctx = FakeCtx(position=190)
    MarketMaker(MMConfig(requote_every=1, inventory_limit=200, quote_size=20), ctx).on_step(0)
    bids = [(p, q) for s, p, q in ctx.limits if s == Side.BUY]
    assert bids and bids[0][1] == 10  # only 10 lots of headroom left


def test_mm_requotes_on_cadence_and_cancels_stale() -> None:
    ctx = FakeCtx()
    mm = MarketMaker(MMConfig(requote_every=5), ctx)
    for t in range(10):
        mm.on_step(t)
    # Quoted at t=0 and t=5 only; the second round canceled the first two.
    assert len(ctx.limits) == 4
    assert len(ctx.cancels) == 2


def test_mm_widens_spread_with_volatility() -> None:
    calm = FakeCtx()
    mm_calm = MarketMaker(MMConfig(requote_every=100, vol_mult=1.0), calm)
    noisy = FakeCtx()
    mm_noisy = MarketMaker(MMConfig(requote_every=100, vol_mult=1.0), noisy)
    for t in range(1, 33):
        calm.mid = 100_000.0
        mm_calm.on_step(t)
        noisy.mid = 100_000.0 + (50 if t % 2 else -50)
        mm_noisy.on_step(t)
    calm.limits.clear()
    noisy.limits.clear()
    mm_calm.on_step(100)
    mm_noisy.on_step(100)
    calm_spread = calm.limits[1][1] - calm.limits[0][1]
    noisy_spread = noisy.limits[1][1] - noisy.limits[0][1]
    assert noisy_spread > calm_spread


def make_mr(ctx: FakeCtx, **kw) -> MeanReversion:
    return MeanReversion(MRConfig(window=16, **kw), ctx)


def feed_mids(mr: MeanReversion, ctx: FakeCtx, mids: list[float]) -> None:
    for t, m in enumerate(mids):
        ctx.mid = m
        mr.on_step(t)


def test_mr_fades_a_spike_and_flattens() -> None:
    ctx = FakeCtx()
    mr = make_mr(ctx, z_enter=1.5, z_exit=0.5, trade_size=10)
    base = [100_000.0 + (1 if i % 2 else -1) for i in range(15)]  # small noise
    feed_mids(mr, ctx, base)
    assert ctx.markets == []

    ctx.mid = 100_040.0  # huge upward spike vs the window
    mr.on_step(99)
    assert ctx.markets and ctx.markets[-1][0] == Side.SELL

    ctx.position = -10  # the sell filled; now revert toward the mean
    for t in range(100, 130):
        ctx.mid = 100_002.0
        mr.on_step(t)
        if any(m[0] == Side.BUY for m in ctx.markets):
            break
    buys = [m for m in ctx.markets if m[0] == Side.BUY]
    assert buys and buys[-1][1] == 10  # flattens the whole position


def test_mr_respects_position_limit() -> None:
    ctx = FakeCtx(position=-50)
    mr = make_mr(ctx, z_enter=1.0, position_limit=50)
    feed_mids(mr, ctx, [100_000.0 + (1 if i % 2 else -1) for i in range(15)])
    ctx.mid = 100_040.0  # would trigger another sell, but we're at the cap
    mr.on_step(99)
    assert all(m[0] != Side.SELL for m in ctx.markets)


def test_mr_quiet_when_flat_market() -> None:
    ctx = FakeCtx()
    mr = make_mr(ctx)
    feed_mids(mr, ctx, [100_000.0] * 40)  # zero variance: stay out
    assert ctx.markets == []
