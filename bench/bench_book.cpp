#include <benchmark/benchmark.h>

#include <cstdint>
#include <lob/engine.hpp>
#include <lob/reference_book.hpp>
#include <random>
#include <vector>

#include "workload.hpp"

// Throughput suites, parameterized over the implementation so the ladder
// engine and the std::map reference run the exact same workloads:
//
//   AddCancel    — steady-state book maintenance (no matching)
//   Crossing     — post a maker, take it with an exactly-sized IOC
//   MixedReplay  — pre-generated 50/35/15 add/cancel/IOC stream
//
// Arg(0) is the warm book size. Run with --benchmark_repetitions=N for
// committed numbers.

namespace {

using lobbench::kAnchor;
using lobbench::kBandHi;
using lobbench::kBandLo;

template <class BookT>
BookT make_impl(std::size_t warm_hint);

template <>
lob::Engine make_impl<lob::Engine>(std::size_t warm_hint) {
  return lob::Engine(lob::Engine::Config{kBandLo, kBandHi, warm_hint * 2});
}
template <>
lob::ReferenceBook make_impl<lob::ReferenceBook>(std::size_t) {
  return lob::ReferenceBook(lob::ReferenceBook::Config{kBandLo, kBandHi});
}

struct AddSpec {
  lob::Price px;
  lob::Qty q;
  lob::Side side;
};

constexpr std::size_t kSpecMask = (1u << 16) - 1;

std::vector<AddSpec> make_add_specs(std::uint64_t seed) {
  std::mt19937_64 rng(seed);
  std::uniform_int_distribution<lob::Price> lvl(1, 2'000);
  std::uniform_int_distribution<lob::Qty> qd(1, 100);
  std::vector<AddSpec> specs(kSpecMask + 1);
  for (auto& s : specs) {
    s.side = (rng() & 1) ? lob::Side::kSell : lob::Side::kBuy;
    s.px = (s.side == lob::Side::kBuy) ? kAnchor - lvl(rng) : kAnchor + lvl(rng);
    s.q = qd(rng);
  }
  return specs;
}

template <class BookT>
void BM_AddCancel(benchmark::State& state) {
  const auto warm = static_cast<std::size_t>(state.range(0));
  BookT book = make_impl<BookT>(warm);
  std::vector<lob::OrderId> ids = lobbench::prefill(book, warm, 2'000, /*seed=*/7);
  const std::vector<AddSpec> specs = make_add_specs(11);
  auto noop = [](const lob::Trade&) {};

  std::size_t i = 0;
  std::size_t slot = 0;
  lob::OrderId next = 1'000'000'000;
  for (auto _ : state) {
    book.cancel(ids[slot]);
    const AddSpec& s = specs[i & kSpecMask];
    benchmark::DoNotOptimize(book.submit(next, s.side, lob::OrderType::kLimit, s.px, s.q, noop));
    ids[slot] = next++;
    slot = (slot + 1 == ids.size()) ? 0 : slot + 1;
    ++i;
  }
  state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()) * 2);
}

template <class BookT>
void BM_Crossing(benchmark::State& state) {
  const auto warm = static_cast<std::size_t>(state.range(0));
  BookT book = make_impl<BookT>(warm);
  lobbench::prefill(book, warm, 2'000, /*seed=*/7);
  const std::vector<AddSpec> specs = make_add_specs(13);
  auto noop = [](const lob::Trade&) {};

  std::size_t i = 0;
  lob::OrderId next = 2'000'000'000;
  for (auto _ : state) {
    const AddSpec& s = specs[i & kSpecMask];
    // Maker posts near the touch, then an exactly-sized opposite IOC takes.
    // The IOC always fully fills (its own maker guarantees the liquidity), so
    // near-touch quantity is conserved and the book reaches a steady state.
    const lob::Price px =
        (s.side == lob::Side::kBuy) ? kAnchor - 1 - (s.q & 3) : kAnchor + 1 + (s.q & 3);
    book.submit(next++, s.side, lob::OrderType::kLimit, px, s.q, noop);
    benchmark::DoNotOptimize(
        book.submit(next++, lob::opposite(s.side), lob::OrderType::kIoc, px, s.q, noop));
    ++i;
  }
  state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()) * 2);
}

template <class BookT>
void BM_MixedReplay(benchmark::State& state) {
  const auto warm = static_cast<std::size_t>(state.range(0));
  BookT book = make_impl<BookT>(warm);
  std::vector<lob::OrderId> live = lobbench::prefill(book, warm, 2'000, /*seed=*/7);

  lobbench::WorkloadCfg cfg;
  cfg.n_ops = static_cast<std::size_t>(state.max_iterations);
  const std::vector<lobbench::Op> ops = lobbench::make_mixed(cfg, std::move(live));
  auto noop = [](const lob::Trade&) {};

  // Wrap by compare, not by mask: correct for ANY iteration count, so a rerun
  // under --benchmark_min_time (no pinned iterations) can't index out of step.
  const std::size_t n = cfg.n_ops;
  std::size_t i = 0;
  for (auto _ : state) {
    benchmark::DoNotOptimize(lobbench::apply(book, ops[i], noop));
    if (++i == n) i = 0;
  }
  state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()));
}

}  // namespace

BENCHMARK_TEMPLATE(BM_AddCancel, lob::Engine)->Arg(1'000)->Arg(100'000);
BENCHMARK_TEMPLATE(BM_AddCancel, lob::ReferenceBook)->Arg(1'000)->Arg(100'000);
BENCHMARK_TEMPLATE(BM_Crossing, lob::Engine)->Arg(1'000)->Arg(100'000);
BENCHMARK_TEMPLATE(BM_Crossing, lob::ReferenceBook)->Arg(1'000)->Arg(100'000);
BENCHMARK_TEMPLATE(BM_MixedReplay, lob::Engine)->Arg(1'000)->Arg(100'000)->Iterations(1 << 20);
BENCHMARK_TEMPLATE(BM_MixedReplay, lob::ReferenceBook)
    ->Arg(1'000)
    ->Arg(100'000)
    ->Iterations(1 << 20);
