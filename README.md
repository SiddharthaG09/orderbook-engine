# orderbook-engine

A C++20 limit order book and price–time-priority matching engine, with latency
benchmarks, pybind11 Python bindings, and a Python backtest harness.

Work in progress — the full README (motivation, design decisions, measured results)
lands at the end of the build.

## Build & test

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```
