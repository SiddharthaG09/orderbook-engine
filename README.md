# orderbook-engine

A C++20 limit order book and price–time-priority matching engine: measured
nanosecond-scale latency, a differential-tested core, pybind11 bindings, and a
Python backtest harness with market-making and mean-reversion strategies.

## Why I built this

I wanted a low-latency systems project where the performance claims are
measured rather than asserted, and where correctness is tested adversarially
instead of by example. A matching engine is a good vehicle for both: the hot
path is small enough to reason about cache behavior, and the semantics are
strict enough (price-time priority, partial fills, priority rules on modify)
that a reference-model differential test really earns its keep.

## Design decisions, and what they cost

- **Integer ticks and lots everywhere.** No floating point in the matching
  core, so comparisons are exact. Decimal conversion is the Python layer's
  problem.
- **Band-limited contiguous price ladder.** Each side is a flat array of
  levels over a configured price band, plus an occupancy bitmap (64 levels per
  word). Prices map to slots so slot 0 is always the best price for that side,
  which lets one `countr_zero` scan serve both sides for next-best discovery.
  Lookup by price is array indexing; draining the best level costs a short
  word scan, not a tree rebalance. The tradeoff: memory proportional to band
  width, and out-of-band orders are rejected — which is also what real
  exchanges do with price bands.
- **Slab pool + intrusive FIFO queues, 32-bit indices instead of pointers.**
  Orders live in one growable slab; the free list threads through the order's
  own `next` field, so a slot costs exactly `sizeof(Order)` (40 bytes). Links
  are half the size of pointers and survive slab growth. Cancel-by-id is O(1):
  hash lookup, unlink, bitmap update only if the level emptied.
- **Per-call templated trade listener.** Benchmarks pass a no-op lambda that
  inlines to nothing; the Python boundary passes a buffer-appender and hands
  trades over as a list, one boundary crossing per call instead of per fill.
- **`std::unordered_map` for the id index — kept deliberately.** The latency
  data shows it is the cancel bottleneck (167 ns p50 cancel vs 42 ns add); a
  flat open-addressing map is the obvious next optimization, and I'd rather
  ship the measurement than pretend the first version was optimal.
- **A deliberately naive reference implementation** (`std::map` of `std::deque`)
  that shares only the public types with the fast path. It is both the
  differential-test oracle and the benchmark baseline — the fast book must
  match it on every observable, and must beat it on every workload.

## How it's tested

- 48 C++ tests: unit tests per module, plus a differential suite that replays
  ~115k seeded random ops (all order types, modifies, stale ids, out-of-band
  prices, band-edge-pinned flow, and quantities up to 1e12) through both
  implementations and requires identical result codes, trade tapes, BBO, depth,
  and open-order counts after every op, with structural invariants
  (`validate()`) and an uncrossed-book assert throughout. Failures print their
  seed. The suite runs in both Release and Debug trees — the Debug pass is what
  arms the internal defensive asserts that `-DNDEBUG` strips.
- 33 Python tests: binding parity spot-checks, hand-computed metric vectors,
  strategy behavior against a scripted fake market, and end-to-end backtests
  against the real engine with determinism and inventory-cap checks.

## Measured results

Apple M2 Pro, single-threaded, Apple clang 16 `-O3`. Full methodology —
including the measured 41 ns clock tick and what it does to percentiles — in
[BENCHMARKS.md](BENCHMARKS.md).

| | ladder engine | std::map reference |
| --- | --- | --- |
| Mixed flow (50/35/15), 100k-order book | **14.7 M ops/s (~68 ns/op)** | 7.6 M ops/s |
| Add, p50 / p99 | **42 / 208 ns** | 125 / 333 ns |
| Cancel, p50 / p99 | **167 / 584 ns** | 292 / 833 ns |
| IOC take, p50 / p99 | **<42 / 166 ns** | 41 / 250 ns |

Backtests ([docs/backtest-results.md](docs/backtest-results.md)): the market
maker earns the spread against uninformed flow (+22.8k tick·lots, inventory
oscillating around zero); taker-style mean reversion loses on a random walk
*and* on a matched OU market, and the harness attributes exactly why
(~3 ticks/lot round-trip cost vs a thinner harvestable signal). The negative
result stays in — diagnosing a losing strategy is what a backtest is for.

## Build and run

C++ core, tests, benchmarks (needs CMake ≥ 3.24, Ninja, a C++20 compiler):

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
./build/bench/lob_bench                       # throughput suites
./build/bench/lob_latency --impl=ladder       # per-op latency percentiles
```

Python bindings + backtests (uses [uv](https://docs.astral.sh/uv/); plain
`python -m venv` + `pip` works too):

```sh
uv venv --python 3.13 .venv
uv pip install --python .venv/bin/python -e "python/[dev]"
.venv/bin/pytest python/tests
.venv/bin/lob-backtest --strategy both --steps 50000 --plot-dir docs/img
```

## Layout

```
include/lob/   header-only core: types, pool, intrusive list, ladder, book,
               engine, reference book
tests/         GoogleTest unit + differential/property suites
bench/         Google Benchmark throughput suites, latency harness, plots
python/        pybind11 bindings (scikit-build-core) + lob.sim backtest package
docs/          committed benchmark/backtest results, data, and plots
```

## What I'd do next

- Flat open-addressing id map to attack the measured cancel bottleneck.
- A feed thread behind an SPSC ring buffer, then ITCH sample replay instead of
  synthetic flow.
- Passive (maker) entries and threshold hysteresis for the mean-reversion
  strategy — the two cost levers the backtest identified.
- Self-trade prevention and FOK; snapshot/restore for deterministic replay
  from a mid-session state.
