#include <benchmark/benchmark.h>

#include <cstdint>

// Placeholder so the benchmark target builds from day one; real suites land
// once the book and matching engine exist.
static void BM_Smoke(benchmark::State& state) {
  std::int64_t x = 0;
  for (auto _ : state) {
    benchmark::DoNotOptimize(x += 1);
  }
}
BENCHMARK(BM_Smoke);
