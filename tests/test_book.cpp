#include <gtest/gtest.h>

#include <lob/book.hpp>
#include <lob/types.hpp>

namespace {

using lob::Book;
using lob::Price;
using lob::Qty;
using lob::RejectReason;
using lob::Side;

Book make_book() {
  return Book(Book::Config{.min_price = 0, .max_price = 10'000});
}

TEST(Book, AddUpdatesBboBothSides) {
  Book b = make_book();
  EXPECT_FALSE(b.best_bid().has_value());
  EXPECT_FALSE(b.best_ask().has_value());

  EXPECT_EQ(b.add_resting(1, Side::kBuy, 100, 10), RejectReason::kNone);
  EXPECT_EQ(b.add_resting(2, Side::kSell, 105, 5), RejectReason::kNone);
  EXPECT_EQ(b.best_bid(), 100);
  EXPECT_EQ(b.best_ask(), 105);

  EXPECT_EQ(b.add_resting(3, Side::kBuy, 102, 7), RejectReason::kNone);
  EXPECT_EQ(b.best_bid(), 102);
  EXPECT_TRUE(b.validate());
}

TEST(Book, RejectsBadInputs) {
  Book b = make_book();
  EXPECT_EQ(b.add_resting(1, Side::kBuy, 100, 0), RejectReason::kBadQty);
  EXPECT_EQ(b.add_resting(1, Side::kBuy, 100, -5), RejectReason::kBadQty);
  EXPECT_EQ(b.add_resting(1, Side::kBuy, 10'001, 5), RejectReason::kPriceOutOfBand);
  EXPECT_EQ(b.add_resting(1, Side::kBuy, 100, 5), RejectReason::kNone);
  EXPECT_EQ(b.add_resting(1, Side::kSell, 200, 5), RejectReason::kDuplicateId);
  EXPECT_EQ(b.open_orders(), 1u);
  EXPECT_TRUE(b.validate());
}

TEST(Book, DepthOrdersLevelsBestFirstWithAggregates) {
  Book b = make_book();
  ASSERT_EQ(b.add_resting(1, Side::kBuy, 100, 10), RejectReason::kNone);
  ASSERT_EQ(b.add_resting(2, Side::kBuy, 100, 20), RejectReason::kNone);
  ASSERT_EQ(b.add_resting(3, Side::kBuy, 99, 5), RejectReason::kNone);
  ASSERT_EQ(b.add_resting(4, Side::kBuy, 101, 1), RejectReason::kNone);
  ASSERT_EQ(b.add_resting(5, Side::kSell, 102, 8), RejectReason::kNone);
  ASSERT_EQ(b.add_resting(6, Side::kSell, 110, 3), RejectReason::kNone);

  const auto bids = b.depth(Side::kBuy, 10);
  ASSERT_EQ(bids.size(), 3u);
  EXPECT_EQ(bids[0].price, 101);
  EXPECT_EQ(bids[0].qty, 1);
  EXPECT_EQ(bids[1].price, 100);
  EXPECT_EQ(bids[1].qty, 30);
  EXPECT_EQ(bids[1].orders, 2u);
  EXPECT_EQ(bids[2].price, 99);

  const auto asks = b.depth(Side::kSell, 1);  // n limits output
  ASSERT_EQ(asks.size(), 1u);
  EXPECT_EQ(asks[0].price, 102);
}

TEST(Book, CancelRemovesAndMovesBbo) {
  Book b = make_book();
  ASSERT_EQ(b.add_resting(1, Side::kSell, 105, 5), RejectReason::kNone);
  ASSERT_EQ(b.add_resting(2, Side::kSell, 105, 7), RejectReason::kNone);
  ASSERT_EQ(b.add_resting(3, Side::kSell, 108, 2), RejectReason::kNone);

  // Cancel one of two orders at the best level: BBO unchanged.
  EXPECT_EQ(b.cancel(1), RejectReason::kNone);
  EXPECT_EQ(b.best_ask(), 105);
  // Cancel the last order at the level: BBO moves to 108.
  EXPECT_EQ(b.cancel(2), RejectReason::kNone);
  EXPECT_EQ(b.best_ask(), 108);
  // Unknown / double cancel.
  EXPECT_EQ(b.cancel(2), RejectReason::kUnknownOrder);
  EXPECT_EQ(b.cancel(99), RejectReason::kUnknownOrder);

  EXPECT_EQ(b.cancel(3), RejectReason::kNone);
  EXPECT_FALSE(b.best_ask().has_value());
  EXPECT_EQ(b.open_orders(), 0u);
  EXPECT_TRUE(b.validate());
}

TEST(Book, ModifyQtyDecreaseInPlace) {
  Book b = make_book();
  ASSERT_EQ(b.add_resting(1, Side::kBuy, 100, 10), RejectReason::kNone);
  EXPECT_EQ(b.modify(1, 100, 4), RejectReason::kNone);
  const auto v = b.find(1);
  ASSERT_TRUE(v.has_value());
  EXPECT_EQ(v->remaining, 4);
  EXPECT_EQ(b.depth(Side::kBuy, 1)[0].qty, 4);
  EXPECT_TRUE(b.validate());
}

TEST(Book, ModifyPriceMovesLevels) {
  Book b = make_book();
  ASSERT_EQ(b.add_resting(1, Side::kBuy, 100, 10), RejectReason::kNone);
  ASSERT_EQ(b.add_resting(2, Side::kBuy, 99, 3), RejectReason::kNone);
  EXPECT_EQ(b.modify(1, 98, 10), RejectReason::kNone);

  EXPECT_EQ(b.best_bid(), 99);  // old 100 level emptied and cleared
  const auto v = b.find(1);
  ASSERT_TRUE(v.has_value());
  EXPECT_EQ(v->price, 98);
  EXPECT_TRUE(b.validate());
}

TEST(Book, ModifyValidationAndNoOp) {
  Book b = make_book();
  ASSERT_EQ(b.add_resting(1, Side::kBuy, 100, 10), RejectReason::kNone);
  EXPECT_EQ(b.modify(99, 100, 5), RejectReason::kUnknownOrder);
  EXPECT_EQ(b.modify(1, 100, 0), RejectReason::kBadQty);
  EXPECT_EQ(b.modify(1, 20'000, 5), RejectReason::kPriceOutOfBand);
  EXPECT_EQ(b.modify(1, 100, 10), RejectReason::kNone);  // exact no-op
  // Rejected modifies must not have touched the order.
  const auto v = b.find(1);
  ASSERT_TRUE(v.has_value());
  EXPECT_EQ(v->price, 100);
  EXPECT_EQ(v->remaining, 10);
  EXPECT_TRUE(b.validate());
}

TEST(Book, BandEdgePricesWork) {
  Book b = make_book();
  EXPECT_EQ(b.add_resting(1, Side::kBuy, 0, 1), RejectReason::kNone);
  EXPECT_EQ(b.add_resting(2, Side::kSell, 10'000, 1), RejectReason::kNone);
  EXPECT_EQ(b.best_bid(), 0);
  EXPECT_EQ(b.best_ask(), 10'000);
  EXPECT_TRUE(b.validate());
}

TEST(Book, ChurnStaysStructurallySound) {
  Book b = make_book();
  lob::OrderId next_id = 1;
  // Lay down a few hundred orders across levels, cancel half, modify a third.
  for (int i = 0; i < 300; ++i) {
    const Side s = (i % 2 == 0) ? Side::kBuy : Side::kSell;
    const Price p = (s == Side::kBuy) ? 1000 - (i % 50) : 1100 + (i % 50);
    ASSERT_EQ(b.add_resting(next_id++, s, p, 1 + (i % 9)), RejectReason::kNone);
  }
  for (lob::OrderId id = 1; id < 300; id += 2) {
    ASSERT_EQ(b.cancel(id), RejectReason::kNone);
  }
  for (lob::OrderId id = 2; id < 300; id += 6) {
    ASSERT_EQ(b.modify(id, (id % 3 == 0) ? 1050 : 1000, 5), RejectReason::kNone);
  }
  EXPECT_TRUE(b.validate());
  EXPECT_EQ(b.open_orders(), 150u);
}

}  // namespace
