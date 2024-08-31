#include <gtest/gtest.h>

#include <lob/ladder.hpp>
#include <lob/types.hpp>

namespace {

using lob::Ladder;
using lob::Price;
using lob::Side;

TEST(Ladder, BandMembership) {
  const Ladder lad(Side::kBuy, 100, 200);
  EXPECT_TRUE(lad.in_band(100));
  EXPECT_TRUE(lad.in_band(200));
  EXPECT_TRUE(lad.in_band(150));
  EXPECT_FALSE(lad.in_band(99));
  EXPECT_FALSE(lad.in_band(201));
}

TEST(Ladder, EmptyHasNoBest) {
  const Ladder bids(Side::kBuy, 0, 1000);
  const Ladder asks(Side::kSell, 0, 1000);
  EXPECT_FALSE(bids.has_best());
  EXPECT_FALSE(asks.has_best());
}

TEST(Ladder, BidsBestIsHighestAsksBestIsLowest) {
  Ladder bids(Side::kBuy, 0, 1000);
  Ladder asks(Side::kSell, 0, 1000);

  bids.set_occupied(400);
  bids.set_occupied(500);
  bids.set_occupied(300);
  EXPECT_EQ(bids.best_price(), 500);

  asks.set_occupied(600);
  asks.set_occupied(550);
  asks.set_occupied(700);
  EXPECT_EQ(asks.best_price(), 550);
}

TEST(Ladder, ClearBestScansAcrossWordBoundaries) {
  // Slots 64 levels apart land in different bitmap words; this exercises the
  // multi-word scan path.
  Ladder asks(Side::kSell, 0, 1000);
  asks.set_occupied(5);
  asks.set_occupied(700);
  EXPECT_EQ(asks.best_price(), 5);
  asks.clear_occupied(5);
  EXPECT_EQ(asks.best_price(), 700);

  Ladder bids(Side::kBuy, 0, 1000);
  bids.set_occupied(700);
  bids.set_occupied(5);
  EXPECT_EQ(bids.best_price(), 700);
  bids.clear_occupied(700);
  EXPECT_EQ(bids.best_price(), 5);
}

TEST(Ladder, ClearNonBestLeavesBestUnchanged) {
  Ladder asks(Side::kSell, 0, 1000);
  asks.set_occupied(10);
  asks.set_occupied(20);
  asks.clear_occupied(20);
  EXPECT_EQ(asks.best_price(), 10);
}

TEST(Ladder, DrainToEmptyAndRefill) {
  Ladder bids(Side::kBuy, 0, 127);
  bids.set_occupied(0);
  bids.set_occupied(127);
  EXPECT_EQ(bids.best_price(), 127);
  bids.clear_occupied(127);
  EXPECT_EQ(bids.best_price(), 0);
  bids.clear_occupied(0);
  EXPECT_FALSE(bids.has_best());

  bids.set_occupied(64);  // exactly on a word boundary
  EXPECT_EQ(bids.best_price(), 64);
}

TEST(Ladder, BandEdgesMapCorrectlyBothSides) {
  Ladder bids(Side::kBuy, 100, 300);
  Ladder asks(Side::kSell, 100, 300);
  bids.set_occupied(100);
  asks.set_occupied(300);
  EXPECT_EQ(bids.best_price(), 100);
  EXPECT_EQ(asks.best_price(), 300);
  bids.set_occupied(300);
  asks.set_occupied(100);
  EXPECT_EQ(bids.best_price(), 300);
  EXPECT_EQ(asks.best_price(), 100);
}

TEST(Ladder, LevelAggregatesAreAddressableByPrice) {
  Ladder asks(Side::kSell, 0, 10);
  asks.at(7).total_qty = 42;
  asks.at(7).order_count = 3;
  EXPECT_EQ(asks.at(7).total_qty, 42);
  EXPECT_EQ(asks.at(7).order_count, 3u);
  EXPECT_EQ(asks.at(8).total_qty, 0);
}

}  // namespace
