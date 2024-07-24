#pragma once

// Deterministic synthetic workloads shared by the throughput suites and the
// latency harness. Every implementation replays the *same* pre-generated
// stream, so comparisons are apples to apples and RNG cost never lands inside
// a timed region.

#include <lob/types.hpp>

#include <cstddef>
#include <cstdint>
#include <random>
#include <vector>

namespace lobbench {

inline constexpr lob::Price kBandLo = 0;
inline constexpr lob::Price kBandHi = 200'000;
inline constexpr lob::Price kAnchor = 100'000;

struct Op {
  enum class Kind : std::uint8_t { kAdd, kCancel, kIoc };
  Kind kind;
  lob::OrderId id;  // kAdd/kIoc: new order id; kCancel: target id
  lob::Side side;
  lob::Price price;
  lob::Qty qty;
};

struct WorkloadCfg {
  std::uint64_t seed = 42;
  std::size_t n_ops = 1 << 20;
  lob::Price spread_levels = 2'000;       // resting orders spread this far from the anchor
  int pct_add = 50;
  int pct_cancel = 35;                    // remainder is IOC takes
  lob::OrderId first_id = 1'000'000'000;  // clear of prefill ids
};

// Fills the book with `n` non-crossing resting orders (buys strictly below the
// anchor, sells strictly above) and returns their ids.
template <typename BookT>
std::vector<lob::OrderId> prefill(BookT& book, std::size_t n, lob::Price spread_levels,
                                  std::uint64_t seed) {
  std::mt19937_64 rng(seed);
  std::uniform_int_distribution<lob::Price> lvl(1, spread_levels);
  std::uniform_int_distribution<lob::Qty> qd(1, 100);
  auto noop = [](const lob::Trade&) {};
  std::vector<lob::OrderId> ids;
  ids.reserve(n);
  for (lob::OrderId id = 1; id <= n; ++id) {
    const lob::Side s = (id & 1) ? lob::Side::kSell : lob::Side::kBuy;
    const lob::Price px = (s == lob::Side::kBuy) ? kAnchor - lvl(rng) : kAnchor + lvl(rng);
    book.submit(id, s, lob::OrderType::kLimit, px, qd(rng), noop);
    ids.push_back(id);
  }
  return ids;
}

// Mixed stream: adds rest away from the touch, cancels target ids believed
// live at generation time, IOCs take a few levels at the touch. IOC fills can
// invalidate the generator's liveness belief, so a small fraction of cancels
// become cheap no-op rejects at replay time — identically for every
// implementation, since the stream is fixed.
inline std::vector<Op> make_mixed(const WorkloadCfg& cfg, std::vector<lob::OrderId> live) {
  std::vector<Op> ops;
  ops.reserve(cfg.n_ops);
  std::mt19937_64 rng(cfg.seed);
  std::uniform_int_distribution<lob::Price> lvl(1, cfg.spread_levels);
  std::uniform_int_distribution<lob::Qty> qd(1, 100);
  std::uniform_int_distribution<int> pct(0, 99);
  lob::OrderId next = cfg.first_id;
  for (std::size_t i = 0; i < cfg.n_ops; ++i) {
    const int w = pct(rng);
    if (w < cfg.pct_add || live.empty()) {
      const lob::Side s = (rng() & 1) ? lob::Side::kSell : lob::Side::kBuy;
      const lob::Price px = (s == lob::Side::kBuy) ? kAnchor - lvl(rng) : kAnchor + lvl(rng);
      ops.push_back(Op{Op::Kind::kAdd, next, s, px, qd(rng)});
      live.push_back(next++);
    } else if (w < cfg.pct_add + cfg.pct_cancel) {
      const std::size_t j = rng() % live.size();
      ops.push_back(Op{Op::Kind::kCancel, live[j], lob::Side::kBuy, 0, 0});
      live[j] = live.back();
      live.pop_back();
    } else {
      const lob::Side s = (rng() & 1) ? lob::Side::kSell : lob::Side::kBuy;
      const lob::Price px = (s == lob::Side::kBuy) ? kAnchor + 5 : kAnchor - 5;
      ops.push_back(Op{Op::Kind::kIoc, next++, s, px, qd(rng)});
    }
  }
  return ops;
}

// Applies one op; returns filled qty so callers can DoNotOptimize the result.
template <typename BookT, typename Listener>
inline lob::Qty apply(BookT& book, const Op& op, Listener&& on_trade) {
  switch (op.kind) {
    case Op::Kind::kAdd:
      return book.submit(op.id, op.side, lob::OrderType::kLimit, op.price, op.qty, on_trade)
          .filled;
    case Op::Kind::kCancel:
      return static_cast<lob::Qty>(book.cancel(op.id) == lob::RejectReason::kNone);
    case Op::Kind::kIoc:
      return book.submit(op.id, op.side, lob::OrderType::kIoc, op.price, op.qty, on_trade).filled;
  }
  return 0;
}

}  // namespace lobbench
