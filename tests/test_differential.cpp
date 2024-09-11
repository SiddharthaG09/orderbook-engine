#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <lob/engine.hpp>
#include <lob/reference_book.hpp>
#include <lob/types.hpp>
#include <random>
#include <vector>

// Differential property test: the fast engine and the independently written
// std::map reference must agree on EVERY observable — result codes, fill
// totals, the exact trade tape, BBO, depth, and open-order count — across
// seeded random op streams. Seeds are printed via SCOPED_TRACE, so any failure
// is reproducible by rerunning the binary.

namespace {

using lob::Engine;
using lob::OrderId;
using lob::OrderType;
using lob::Price;
using lob::Qty;
using lob::ReferenceBook;
using lob::Side;
using lob::Trade;

void expect_trades_equal(const std::vector<Trade>& fast, const std::vector<Trade>& ref) {
  ASSERT_EQ(fast.size(), ref.size());
  for (std::size_t i = 0; i < fast.size(); ++i) {
    SCOPED_TRACE(testing::Message() << "trade#" << i);
    EXPECT_EQ(fast[i].taker_id, ref[i].taker_id);
    EXPECT_EQ(fast[i].maker_id, ref[i].maker_id);
    EXPECT_EQ(fast[i].price, ref[i].price);
    EXPECT_EQ(fast[i].qty, ref[i].qty);
  }
}

void expect_results_equal(const lob::SubmitResult& f, const lob::SubmitResult& r) {
  EXPECT_EQ(f.reject, r.reject);
  EXPECT_EQ(f.filled, r.filled);
  EXPECT_EQ(f.rested, r.rested);
}

void expect_books_equal(const Engine& fast, const ReferenceBook& ref, std::size_t depth_n) {
  EXPECT_EQ(fast.best_bid(), ref.best_bid());
  EXPECT_EQ(fast.best_ask(), ref.best_ask());
  EXPECT_EQ(fast.open_orders(), ref.open_orders());
  for (const Side s : {Side::kBuy, Side::kSell}) {
    const auto df = fast.depth(s, depth_n);
    const auto dr = ref.depth(s, depth_n);
    ASSERT_EQ(df.size(), dr.size());
    for (std::size_t i = 0; i < df.size(); ++i) {
      SCOPED_TRACE(testing::Message() << "side=" << static_cast<int>(s) << " level#" << i);
      EXPECT_EQ(df[i].price, dr[i].price);
      EXPECT_EQ(df[i].qty, dr[i].qty);
      EXPECT_EQ(df[i].orders, dr[i].orders);
    }
  }
}

// qty_max scales the quantity regime (large values exercise wide aggregate
// arithmetic); clamp_margin = 0 lets the anchor ride the band edges so
// matching and rejects happen exactly at min/max.
void run_case(std::uint64_t seed, int n_ops, Price min_p, Price max_p, Qty qty_max = 50,
              Price clamp_margin = 60) {
  SCOPED_TRACE(testing::Message() << "seed=" << seed << " band=[" << min_p << "," << max_p << "]");
  Engine fast(Engine::Config{min_p, max_p, 4096});
  ReferenceBook ref(ReferenceBook::Config{min_p, max_p});

  std::mt19937_64 rng(seed);
  std::uniform_int_distribution<int> pct(0, 99);
  std::uniform_int_distribution<Price> off(-40, 40);
  std::uniform_int_distribution<Qty> qty_dist(1, qty_max);

  const Price mid0 = (min_p + max_p) / 2;
  Price anchor = mid0;
  std::vector<OrderId> recent;  // cancel/modify targets; staleness is fine —
                                // both books must reject identically.
  OrderId next_id = 1;

  for (int op = 0; op < n_ops; ++op) {
    SCOPED_TRACE(testing::Message() << "op#" << op);
    std::vector<Trade> tf;
    std::vector<Trade> tr;
    auto rec_f = [&tf](const Trade& t) { tf.push_back(t); };
    auto rec_r = [&tr](const Trade& t) { tr.push_back(t); };

    const int what = pct(rng);
    if (what < 55 || recent.empty()) {
      // --- submit ---
      OrderId id = next_id++;
      if (pct(rng) < 2 && !recent.empty()) {
        // Occasionally reuse an id: dup-reject if live, accept if gone.
        id = recent[rng() % recent.size()];
      }
      const Side side = (rng() & 1) ? Side::kSell : Side::kBuy;
      OrderType type = OrderType::kLimit;
      const int t = pct(rng);
      if (t < 8) {
        type = OrderType::kMarket;
      } else if (t < 22) {
        type = OrderType::kIoc;
      }
      Price px = anchor + off(rng);
      if (pct(rng) < 2) px = max_p + 50;  // force out-of-band rejects
      const Qty q = qty_dist(rng);

      const auto rf = fast.submit(id, side, type, px, q, rec_f);
      const auto rr = ref.submit(id, side, type, px, q, rec_r);
      expect_results_equal(rf, rr);
      expect_trades_equal(tf, tr);
      if (rf.rested) recent.push_back(id);
    } else if (what < 80) {
      // --- cancel ---
      const OrderId id = (pct(rng) < 5) ? 0xDEAD0000 + static_cast<OrderId>(op)  // never existed
                                        : recent[rng() % recent.size()];
      EXPECT_EQ(fast.cancel(id), ref.cancel(id));
    } else {
      // --- modify ---
      const OrderId id = recent[rng() % recent.size()];
      const Price px = anchor + off(rng);
      const Qty q = qty_dist(rng);
      const auto rf = fast.modify(id, px, q, rec_f);
      const auto rr = ref.modify(id, px, q, rec_r);
      expect_results_equal(rf, rr);
      expect_trades_equal(tf, tr);
    }

    // Cheap checks every op; deep checks periodically.
    EXPECT_EQ(fast.best_bid(), ref.best_bid());
    EXPECT_EQ(fast.best_ask(), ref.best_ask());
    EXPECT_EQ(fast.open_orders(), ref.open_orders());
    const auto bb = fast.best_bid();
    const auto ba = fast.best_ask();
    if (bb && ba) ASSERT_LT(*bb, *ba) << "book crossed";
    if (op % 25 == 0 || op + 1 == n_ops) {
      expect_books_equal(fast, ref, 48);
      ASSERT_TRUE(fast.validate());
    }
    if (::testing::Test::HasFailure()) return;  // stop at first divergence

    // Drift the anchor with the market so op flow follows the price.
    if (!tf.empty()) {
      anchor = tf.back().price;
    } else if (bb && ba) {
      anchor = (*bb + *ba) / 2;
    }
    anchor = std::clamp(anchor, min_p + clamp_margin, max_p - clamp_margin);
    if (recent.size() > 512) recent.erase(recent.begin(), recent.begin() + 256);
  }
}

TEST(Differential, NarrowBandHeavyCrossing) {
  // Tight band keeps both sides colliding constantly: maximal matching churn.
  for (std::uint64_t c = 0; c < 50; ++c) {
    run_case(0xC0FFEE00 + c, 1200, 900, 1100);
    if (::testing::Test::HasFailure()) return;
  }
}

TEST(Differential, WideBandSparseBook) {
  for (std::uint64_t c = 0; c < 15; ++c) {
    run_case(0xBEEF00 + c, 800, 0, 100'000);
    if (::testing::Test::HasFailure()) return;
  }
}

TEST(Differential, LongSoakSingleSeed) {
  run_case(0xA11CE, 20'000, 950, 1050);
}

TEST(Differential, BandEdgePinned) {
  // Anchor allowed to ride the band edges: crossing, sweeping, and rejects
  // happen exactly at min_price/max_price instead of 20+ ticks inside them.
  for (std::uint64_t c = 0; c < 15; ++c) {
    run_case(0xED6E00 + c, 1'000, 0, 200, /*qty_max=*/50, /*clamp_margin=*/0);
    if (::testing::Test::HasFailure()) return;
  }
}

TEST(Differential, LargeQuantities) {
  // Quantities up to 1e12: level aggregates and fill totals reach the 1e14+
  // range, so a width or overflow bug in the accumulation paths would diverge.
  for (std::uint64_t c = 0; c < 10; ++c) {
    run_case(0xB16C0DE0 + c, 800, 900, 1100, /*qty_max=*/1'000'000'000'000LL);
    if (::testing::Test::HasFailure()) return;
  }
}

}  // namespace
