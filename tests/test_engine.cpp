#include <gtest/gtest.h>
#include <lob/engine.hpp>
#include <lob/types.hpp>

#include <vector>

namespace {

using lob::Engine;
using lob::OrderType;
using lob::Price;
using lob::Qty;
using lob::RejectReason;
using lob::Side;
using lob::Trade;

struct Fixture : ::testing::Test {
  Engine eng{Engine::Config{.min_price = 0, .max_price = 10'000}};
  std::vector<Trade> trades;

  auto rec() {
    return [this](const Trade& t) { trades.push_back(t); };
  }

  // The one global market invariant matching must maintain.
  void expect_sound() {
    EXPECT_TRUE(eng.validate());
    const auto bb = eng.best_bid();
    const auto ba = eng.best_ask();
    if (bb && ba) EXPECT_LT(*bb, *ba) << "book is crossed";
  }
};

using EngineTest = Fixture;

TEST_F(EngineTest, LimitIntoEmptyBookRests) {
  const auto r = eng.submit(1, Side::kBuy, OrderType::kLimit, 100, 10, rec());
  EXPECT_TRUE(r.accepted());
  EXPECT_EQ(r.filled, 0);
  EXPECT_TRUE(r.rested);
  EXPECT_TRUE(trades.empty());
  EXPECT_EQ(eng.best_bid(), 100);
  expect_sound();
}

TEST_F(EngineTest, ExactCrossFillsBothCompletely) {
  ASSERT_TRUE(eng.submit(1, Side::kSell, OrderType::kLimit, 101, 10, rec()).rested);
  const auto r = eng.submit(2, Side::kBuy, OrderType::kLimit, 101, 10, rec());
  EXPECT_EQ(r.filled, 10);
  EXPECT_FALSE(r.rested);
  ASSERT_EQ(trades.size(), 1u);
  EXPECT_EQ(trades[0].taker_id, 2u);
  EXPECT_EQ(trades[0].maker_id, 1u);
  EXPECT_EQ(trades[0].price, 101);
  EXPECT_EQ(trades[0].qty, 10);
  EXPECT_FALSE(eng.best_ask().has_value());  // maker gone, level cleared
  EXPECT_FALSE(eng.best_bid().has_value());  // taker never rested
  EXPECT_EQ(eng.open_orders(), 0u);
  expect_sound();
}

TEST_F(EngineTest, PartialFillLeavesMakerAtFront) {
  ASSERT_TRUE(eng.submit(1, Side::kSell, OrderType::kLimit, 101, 10, rec()).rested);
  const auto r = eng.submit(2, Side::kBuy, OrderType::kLimit, 101, 4, rec());
  EXPECT_EQ(r.filled, 4);
  const auto v = eng.find(1);
  ASSERT_TRUE(v.has_value());
  EXPECT_EQ(v->remaining, 6);
  EXPECT_EQ(eng.depth(Side::kSell, 1)[0].qty, 6);
  expect_sound();
}

TEST_F(EngineTest, TakerRemainderRestsAtItsLimit) {
  ASSERT_TRUE(eng.submit(1, Side::kSell, OrderType::kLimit, 101, 4, rec()).rested);
  const auto r = eng.submit(2, Side::kBuy, OrderType::kLimit, 102, 10, rec());
  EXPECT_EQ(r.filled, 4);
  EXPECT_TRUE(r.rested);
  EXPECT_EQ(eng.best_bid(), 102);
  EXPECT_EQ(eng.depth(Side::kBuy, 1)[0].qty, 6);
  expect_sound();
}

TEST_F(EngineTest, SweepsMultipleLevelsAtMakerPrices) {
  ASSERT_TRUE(eng.submit(1, Side::kSell, OrderType::kLimit, 101, 5, rec()).rested);
  ASSERT_TRUE(eng.submit(2, Side::kSell, OrderType::kLimit, 102, 5, rec()).rested);
  ASSERT_TRUE(eng.submit(3, Side::kSell, OrderType::kLimit, 105, 5, rec()).rested);

  const auto r = eng.submit(4, Side::kBuy, OrderType::kLimit, 103, 12, rec());
  EXPECT_EQ(r.filled, 10);  // 101 and 102 sweep; 105 not crossed
  EXPECT_TRUE(r.rested);    // remainder 2 rests at 103
  ASSERT_EQ(trades.size(), 2u);
  EXPECT_EQ(trades[0].price, 101);  // price improvement: taker pays maker price
  EXPECT_EQ(trades[1].price, 102);
  EXPECT_EQ(eng.best_ask(), 105);
  EXPECT_EQ(eng.best_bid(), 103);
  expect_sound();
}

TEST_F(EngineTest, FifoWithinLevel) {
  ASSERT_TRUE(eng.submit(1, Side::kSell, OrderType::kLimit, 101, 5, rec()).rested);
  ASSERT_TRUE(eng.submit(2, Side::kSell, OrderType::kLimit, 101, 5, rec()).rested);
  trades.clear();

  eng.submit(3, Side::kBuy, OrderType::kLimit, 101, 7, rec());
  ASSERT_EQ(trades.size(), 2u);
  EXPECT_EQ(trades[0].maker_id, 1u);  // older maker first
  EXPECT_EQ(trades[0].qty, 5);
  EXPECT_EQ(trades[1].maker_id, 2u);
  EXPECT_EQ(trades[1].qty, 2);
  const auto v = eng.find(2);
  ASSERT_TRUE(v.has_value());
  EXPECT_EQ(v->remaining, 3);
  expect_sound();
}

TEST_F(EngineTest, IocNeverRests) {
  ASSERT_TRUE(eng.submit(1, Side::kSell, OrderType::kLimit, 101, 4, rec()).rested);
  const auto r = eng.submit(2, Side::kBuy, OrderType::kIoc, 105, 10, rec());
  EXPECT_EQ(r.filled, 4);
  EXPECT_FALSE(r.rested);
  EXPECT_FALSE(eng.best_bid().has_value());
  EXPECT_FALSE(eng.find(2).has_value());
  expect_sound();
}

TEST_F(EngineTest, MarketSweepsAndEvaporates) {
  ASSERT_TRUE(eng.submit(1, Side::kSell, OrderType::kLimit, 101, 3, rec()).rested);
  ASSERT_TRUE(eng.submit(2, Side::kSell, OrderType::kLimit, 109, 3, rec()).rested);

  const auto r = eng.submit(3, Side::kBuy, OrderType::kMarket, 0, 10, rec());
  EXPECT_EQ(r.filled, 6);  // takes everything, remainder vanishes
  EXPECT_FALSE(r.rested);
  EXPECT_FALSE(eng.best_ask().has_value());
  ASSERT_EQ(trades.size(), 2u);
  EXPECT_EQ(trades[1].price, 109);

  // Market into an empty side: no fills, no rest, accepted.
  const auto r2 = eng.submit(4, Side::kBuy, OrderType::kMarket, 0, 5, rec());
  EXPECT_TRUE(r2.accepted());
  EXPECT_EQ(r2.filled, 0);
  expect_sound();
}

TEST_F(EngineTest, NonCrossingLimitJustRests) {
  ASSERT_TRUE(eng.submit(1, Side::kSell, OrderType::kLimit, 101, 5, rec()).rested);
  const auto r = eng.submit(2, Side::kBuy, OrderType::kLimit, 100, 5, rec());
  EXPECT_EQ(r.filled, 0);
  EXPECT_TRUE(r.rested);
  EXPECT_TRUE(trades.empty());
  expect_sound();
}

TEST_F(EngineTest, ModifyKeepsPriorityOnQtyDecrease) {
  ASSERT_TRUE(eng.submit(1, Side::kSell, OrderType::kLimit, 101, 10, rec()).rested);
  ASSERT_TRUE(eng.submit(2, Side::kSell, OrderType::kLimit, 101, 10, rec()).rested);
  ASSERT_TRUE(eng.modify(1, 101, 4, rec()).accepted());

  trades.clear();
  eng.submit(3, Side::kBuy, OrderType::kLimit, 101, 5, rec());
  ASSERT_EQ(trades.size(), 2u);
  EXPECT_EQ(trades[0].maker_id, 1u);  // still first in queue
  EXPECT_EQ(trades[0].qty, 4);
  EXPECT_EQ(trades[1].maker_id, 2u);
  expect_sound();
}

TEST_F(EngineTest, ModifyLosesPriorityOnQtyIncrease) {
  ASSERT_TRUE(eng.submit(1, Side::kSell, OrderType::kLimit, 101, 5, rec()).rested);
  ASSERT_TRUE(eng.submit(2, Side::kSell, OrderType::kLimit, 101, 5, rec()).rested);
  ASSERT_TRUE(eng.modify(1, 101, 8, rec()).accepted());

  trades.clear();
  eng.submit(3, Side::kBuy, OrderType::kLimit, 101, 5, rec());
  ASSERT_EQ(trades.size(), 1u);
  EXPECT_EQ(trades[0].maker_id, 2u);  // order 1 went to the back
  expect_sound();
}

TEST_F(EngineTest, ModifyAcrossTheSpreadExecutes) {
  ASSERT_TRUE(eng.submit(1, Side::kSell, OrderType::kLimit, 105, 5, rec()).rested);
  ASSERT_TRUE(eng.submit(2, Side::kBuy, OrderType::kLimit, 100, 8, rec()).rested);

  const auto r = eng.modify(2, 105, 8, rec());
  EXPECT_EQ(r.filled, 5);
  EXPECT_TRUE(r.rested);  // remainder 3 rests at 105
  ASSERT_EQ(trades.size(), 1u);
  EXPECT_EQ(trades[0].taker_id, 2u);
  EXPECT_EQ(trades[0].maker_id, 1u);
  EXPECT_EQ(eng.best_bid(), 105);
  EXPECT_FALSE(eng.best_ask().has_value());
  expect_sound();
}

TEST_F(EngineTest, RejectsLeaveBookUntouched) {
  ASSERT_TRUE(eng.submit(1, Side::kSell, OrderType::kLimit, 101, 5, rec()).rested);

  EXPECT_EQ(eng.submit(2, Side::kBuy, OrderType::kLimit, 101, 0, rec()).reject,
            RejectReason::kBadQty);
  EXPECT_EQ(eng.submit(2, Side::kBuy, OrderType::kLimit, 20'000, 5, rec()).reject,
            RejectReason::kPriceOutOfBand);
  EXPECT_EQ(eng.submit(1, Side::kBuy, OrderType::kLimit, 100, 5, rec()).reject,
            RejectReason::kDuplicateId);
  EXPECT_EQ(eng.modify(99, 100, 5, rec()).reject, RejectReason::kUnknownOrder);

  EXPECT_TRUE(trades.empty());
  EXPECT_EQ(eng.depth(Side::kSell, 1)[0].qty, 5);
  EXPECT_EQ(eng.open_orders(), 1u);
  expect_sound();
}

}  // namespace
