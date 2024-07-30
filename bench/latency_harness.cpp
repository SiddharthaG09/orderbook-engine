// Per-op latency percentile harness.
//
// Google Benchmark reports averages; tail latency is the number that matters
// for a matching engine, so this harness times every operation individually
// with the steady clock and reports p50/p90/p99/p99.9/max per op kind.
//
// Methodology notes (also printed at runtime):
//   * The clock's effective resolution is measured first by sampling the
//     minimum positive delta between consecutive readings. On Apple Silicon
//     the monotonic clock ticks at ~41.7ns granularity (24 MHz timebase), so
//     individual readings are quantized; percentiles over >=1M samples remain
//     meaningful, but sub-tick differences between p50 buckets are not.
//   * The op stream is pre-generated (seeded) and replayed; generation cost
//     never lands inside a timed region.
//   * Run with --impl=map to measure the std::map reference instead.
//
// Usage:
//   lob_latency [--impl=ladder|map] [--ops=N] [--warm=N] [--seed=S] [--csv=PATH]

#include <lob/engine.hpp>
#include <lob/reference_book.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "workload.hpp"

namespace {

using Clock = std::chrono::steady_clock;

std::int64_t now_ns() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch())
      .count();
}

// Smallest positive delta between consecutive clock reads — the effective
// tick. Also reports the median delta as the read+read overhead estimate.
std::pair<std::int64_t, std::int64_t> measure_clock(std::size_t samples = 1'000'000) {
  std::vector<std::int64_t> deltas;
  deltas.reserve(samples);
  std::int64_t prev = now_ns();
  for (std::size_t i = 0; i < samples; ++i) {
    const std::int64_t t = now_ns();
    if (t > prev) deltas.push_back(t - prev);
    prev = t;
  }
  if (deltas.empty()) return {0, 0};
  std::sort(deltas.begin(), deltas.end());
  return {deltas.front(), deltas[deltas.size() / 2]};
}

struct Stats {
  std::vector<std::int64_t> ns;

  [[nodiscard]] std::int64_t pct(double p) const {
    // ns must already be sorted.
    const auto n = ns.size();
    const auto i = static_cast<std::size_t>(p * static_cast<double>(n - 1) + 0.5);
    return ns[std::min(i, n - 1)];
  }
  [[nodiscard]] double mean() const {
    long double s = 0;
    for (const auto v : ns) s += static_cast<long double>(v);
    return static_cast<double>(s / static_cast<long double>(ns.size()));
  }
};

const char* kind_name(lobbench::Op::Kind k) {
  switch (k) {
    case lobbench::Op::Kind::kAdd:
      return "add";
    case lobbench::Op::Kind::kCancel:
      return "cancel";
    case lobbench::Op::Kind::kIoc:
      return "ioc_take";
  }
  return "?";
}

struct Args {
  std::string impl = "ladder";
  std::size_t ops = 1 << 21;  // ~2.1M
  std::size_t warm = 100'000;
  std::uint64_t seed = 42;
  std::string csv;
};

Args parse(int argc, char** argv) {
  Args a;
  for (int i = 1; i < argc; ++i) {
    const std::string s = argv[i];
    auto val = [&s]() { return s.substr(s.find('=') + 1); };
    if (s.rfind("--impl=", 0) == 0) {
      a.impl = val();
    } else if (s.rfind("--ops=", 0) == 0) {
      a.ops = static_cast<std::size_t>(std::stoull(val()));
    } else if (s.rfind("--warm=", 0) == 0) {
      a.warm = static_cast<std::size_t>(std::stoull(val()));
    } else if (s.rfind("--seed=", 0) == 0) {
      a.seed = std::stoull(val());
    } else if (s.rfind("--csv=", 0) == 0) {
      a.csv = val();
    } else {
      std::fprintf(stderr, "unknown arg: %s\n", s.c_str());
      std::exit(2);
    }
  }
  return a;
}

template <typename BookT>
void run(BookT& book, const Args& args) {
  std::vector<lob::OrderId> live = lobbench::prefill(book, args.warm, 2'000, /*seed=*/7);

  lobbench::WorkloadCfg cfg;
  cfg.seed = args.seed;
  cfg.n_ops = args.ops;
  const std::vector<lobbench::Op> ops = lobbench::make_mixed(cfg, std::move(live));
  auto noop = [](const lob::Trade&) {};

  Stats by_kind[3];
  for (auto& s : by_kind) s.ns.reserve(args.ops);

  for (const lobbench::Op& op : ops) {
    const std::int64_t t0 = now_ns();
    const lob::Qty r = lobbench::apply(book, op, noop);
    const std::int64_t t1 = now_ns();
    static_cast<void>(r);
    by_kind[static_cast<std::size_t>(op.kind)].ns.push_back(t1 - t0);
  }

  const auto [tick, overhead] = measure_clock();
  std::printf("impl=%s ops=%zu warm=%zu seed=%llu\n", args.impl.c_str(), args.ops, args.warm,
              static_cast<unsigned long long>(args.seed));
  std::printf("clock: min positive delta %lldns, median consecutive-read delta %lldns\n",
              static_cast<long long>(tick), static_cast<long long>(overhead));
  std::printf("%-10s %10s %8s %8s %8s %8s %10s %10s\n", "op", "count", "p50", "p90", "p99",
              "p99.9", "max", "mean");

  std::FILE* csv = nullptr;
  if (!args.csv.empty()) {
    csv = std::fopen(args.csv.c_str(), "a");
    if (csv && std::ftell(csv) == 0) {
      std::fprintf(csv, "impl,op,count,p50_ns,p90_ns,p99_ns,p999_ns,max_ns,mean_ns\n");
    }
  }
  for (std::size_t k = 0; k < 3; ++k) {
    Stats& s = by_kind[k];
    if (s.ns.empty()) continue;
    std::sort(s.ns.begin(), s.ns.end());
    const char* name = kind_name(static_cast<lobbench::Op::Kind>(k));
    std::printf("%-10s %10zu %8lld %8lld %8lld %8lld %10lld %10.1f\n", name, s.ns.size(),
                static_cast<long long>(s.pct(0.50)), static_cast<long long>(s.pct(0.90)),
                static_cast<long long>(s.pct(0.99)), static_cast<long long>(s.pct(0.999)),
                static_cast<long long>(s.ns.back()), s.mean());
    if (csv) {
      std::fprintf(csv, "%s,%s,%zu,%lld,%lld,%lld,%lld,%lld,%.1f\n", args.impl.c_str(), name,
                   s.ns.size(), static_cast<long long>(s.pct(0.50)),
                   static_cast<long long>(s.pct(0.90)), static_cast<long long>(s.pct(0.99)),
                   static_cast<long long>(s.pct(0.999)), static_cast<long long>(s.ns.back()),
                   s.mean());
    }
  }
  if (csv) std::fclose(csv);
}

}  // namespace

int main(int argc, char** argv) {
  const Args args = parse(argc, argv);
  if (args.impl == "ladder") {
    lob::Engine book(
        lob::Engine::Config{lobbench::kBandLo, lobbench::kBandHi, args.warm * 2});
    run(book, args);
  } else if (args.impl == "map") {
    lob::ReferenceBook book(lob::ReferenceBook::Config{lobbench::kBandLo, lobbench::kBandHi});
    run(book, args);
  } else {
    std::fprintf(stderr, "--impl must be 'ladder' or 'map'\n");
    return 2;
  }
  return 0;
}
