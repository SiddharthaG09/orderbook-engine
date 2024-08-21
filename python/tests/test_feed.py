import numpy as np

from lob import Engine, Side
from lob.sim.feed import BackgroundFlow, FeedConfig, LatentPrice


def make_market(seed: int = 7) -> tuple[FeedConfig, Engine, LatentPrice, BackgroundFlow]:
    cfg = FeedConfig()
    eng = Engine(cfg.min_price, cfg.max_price, expected_orders=1 << 14)
    rng = np.random.default_rng(seed)
    latent = LatentPrice(cfg, rng)
    flow = BackgroundFlow(cfg, eng, rng)
    return cfg, eng, latent, flow


def run_steps(n: int, seed: int = 7):
    cfg, eng, latent, flow = make_market(seed)
    for _ in range(n):
        flow.step(latent.step())
    return cfg, eng, latent, flow


def test_book_forms_and_stays_sound() -> None:
    cfg, eng, latent, flow = run_steps(400)
    bb, ba = eng.best_bid(), eng.best_ask()
    assert bb is not None and ba is not None
    assert bb < ba
    # The book hugs the latent price.
    assert abs((bb + ba) / 2 - latent.mid) < 200
    assert eng.open_orders() > 50
    assert eng.validate()


def test_seed_pins_the_whole_market() -> None:
    _, eng1, lat1, _ = run_steps(300, seed=42)
    _, eng2, lat2, _ = run_steps(300, seed=42)
    assert lat1.mid == lat2.mid
    d1 = [(lv.price, lv.qty) for lv in eng1.depth(Side.BUY, 10)]
    d2 = [(lv.price, lv.qty) for lv in eng2.depth(Side.BUY, 10)]
    assert d1 == d2
    assert eng1.open_orders() == eng2.open_orders()


def test_different_seeds_diverge() -> None:
    _, eng1, _, _ = run_steps(300, seed=1)
    _, eng2, _, _ = run_steps(300, seed=2)
    d1 = [(lv.price, lv.qty) for lv in eng1.depth(Side.BUY, 10)]
    d2 = [(lv.price, lv.qty) for lv in eng2.depth(Side.BUY, 10)]
    assert d1 != d2


def test_ou_mode_stays_near_its_mean() -> None:
    cfg = FeedConfig(mean_revert_kappa=0.01, sigma_ticks=1.5)
    rng = np.random.default_rng(9)
    latent = LatentPrice(cfg, rng)
    mids = np.array([latent.step() for _ in range(20_000)])
    # Stationary stdev ~= sigma/sqrt(2*kappa) ~= 10.6 ticks; a pure random walk
    # would wander hundreds of ticks over 20k steps.
    assert np.abs(mids - cfg.start_price).max() < 200
    assert 3.0 < mids.std() < 40.0


def test_latent_price_respects_margin() -> None:
    cfg = FeedConfig(start_price=5_500, edge_margin=5_000, sigma_ticks=300.0)
    rng = np.random.default_rng(3)
    latent = LatentPrice(cfg, rng)
    mids = [latent.step() for _ in range(2_000)]
    assert min(mids) >= cfg.min_price + cfg.edge_margin
    assert max(mids) <= cfg.max_price - cfg.edge_margin


def test_live_set_stays_bounded() -> None:
    _, eng, _, flow = run_steps(1_000)
    # Stale entries are dropped as cancels discover them; the tracked set must
    # not grow unboundedly relative to what actually rests.
    assert len(flow.live) < 4 * eng.open_orders() + 200


def test_flow_generates_trades() -> None:
    cfg, eng, latent, flow = make_market(11)
    total = 0
    for _ in range(500):
        total += len(flow.step(latent.step()))
    assert total > 20
    assert eng.validate()
