# Benchmarks

All numbers measured on this machine, single-threaded:

- **Apple M2 Pro** (10-core, performance cores at ~3.5 GHz), 16 GB, macOS 26.1
- Apple clang 16, `-O3` (CMake Release), no special flags or core pinning
- Measured 2026-06-05; raw outputs live in `docs/data/`

## Reproduce

```sh
cmake -S . -B build -G Ninja && cmake --build build
./build/bench/lob_bench --benchmark_repetitions=5 --benchmark_report_aggregates_only=true \
    --benchmark_out=docs/data/throughput.json --benchmark_out_format=json
./build/bench/lob_latency --impl=ladder --ops=2097152 --warm=100000 --csv=docs/data/latency.csv
./build/bench/lob_latency --impl=map    --ops=2097152 --warm=100000 --csv=docs/data/latency.csv
.venv/bin/python bench/plot_benchmarks.py
```

## Throughput (median of 5 repetitions)

Both implementations replay identical pre-generated, seeded workloads.
`items` = individual book operations.

| Workload    | Warm book | Ladder engine | std::map reference | Speedup |
| ----------- | --------- | ------------- | ------------------ | ------- |
| AddCancel   | 1k        | 33.8 M ops/s  | 9.5 M ops/s        | 3.6×    |
| AddCancel   | 100k      | 37.8 M ops/s  | 12.8 M ops/s       | 3.0×    |
| Crossing    | 1k        | 35.6 M ops/s  | 18.8 M ops/s       | 1.9×    |
| Crossing    | 100k      | 35.2 M ops/s  | 17.4 M ops/s       | 2.0×    |
| MixedReplay | 1k        | 16.5 M ops/s  | 8.8 M ops/s        | 1.9×    |
| MixedReplay | 100k      | 14.7 M ops/s  | 7.6 M ops/s        | 1.9×    |

- *AddCancel*: steady-state maintenance — cancel the oldest resting order, add a
  replacement at a random level. Pure book-structure cost, no matching.
- *Crossing*: post a maker at the touch, consume it with an exactly-sized IOC.
  Includes one full match per op pair.
- *MixedReplay*: 50% adds / 35% cancels / 15% IOC takes from a pre-generated
  stream — the most realistic single number here. **~15 M ops/s sustained on a
  100k-order book, ~68 ns/op.**

![throughput](docs/img/throughput.png)

## Per-op latency percentiles (100k-order warm book, mixed flow, 2.1M ops)

Ladder engine:

| op       | count     | p50    | p90    | p99    | p99.9   | max     | mean     |
| -------- | --------- | ------ | ------ | ------ | ------- | ------- | -------- |
| add      | 1,047,539 | 42 ns  | 84 ns  | 208 ns | 1.5 µs  | 10.9 ms | 76.1 ns  |
| cancel   | 734,937   | 167 ns | 334 ns | 584 ns | 5.1 µs  | 111 µs  | 218.6 ns |
| ioc_take | 314,676   | <42 ns | 42 ns  | 166 ns | 1.0 µs  | 24 µs   | 28.4 ns  |

std::map reference:

| op       | count     | p50    | p90    | p99    | p99.9   | max     | mean     |
| -------- | --------- | ------ | ------ | ------ | ------- | ------- | -------- |
| add      | 1,047,539 | 125 ns | 167 ns | 333 ns | 4.1 µs  | 17.2 ms | 144.9 ns |
| cancel   | 734,937   | 292 ns | 500 ns | 833 ns | 5.4 µs  | 107 µs  | 349.4 ns |
| ioc_take | 314,676   | 41 ns  | 83 ns  | 250 ns | 1.2 µs  | 75 µs   | 38.6 ns  |

![latency](docs/img/latency_percentiles.png)

## Methodology and honest caveats

- **Clock quantization.** The harness measures the monotonic clock's own
  resolution before reporting: on this machine the minimum positive delta
  between consecutive reads is **41 ns** (Apple Silicon's 24 MHz timebase).
  Every sample is a multiple of ~41.7 ns; `<42 ns` means "below one tick"
  (more than half of ladder IOC takes complete inside a single tick).
  Percentiles over 2.1M samples are meaningful; sub-tick differences between
  nearby buckets are not.
- **Tail maxima.** The ms-scale `max` values for adds are growth amortization:
  the mixed stream pushes the book past the warmup reservation, so the order
  pool and id map occasionally rehash/reallocate, plus macOS gives no core
  isolation. That is exactly the tradeoff the `expected_orders` hint exists
  for — reserve for your peak and those spikes disappear. p99.9 is the honest
  tail figure here.
- **Why cancels cost more than adds (ladder).** An add is pool-slot write +
  level push + rare bitmap set. A cancel must first hit the id→slot hash map
  (a dependent random load on a ~1M-bucket table), then unlink and update
  aggregates. The hash lookup dominates; a flat open-addressing map is the
  obvious next optimization and is noted in the README.
- **Fairness.** Both implementations replay byte-identical op streams (seed
  42), run in the same process conditions, and share no book code. The
  reference is deliberately textbook (`std::map` of `std::deque`) — it is the
  baseline the ladder design argues against, not a strawman tuned to lose.
