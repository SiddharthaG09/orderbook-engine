#include <gtest/gtest.h>

#include <lob/types.hpp>
#include <type_traits>

// Layout guarantees the pool and book rely on.
static_assert(std::is_trivially_copyable_v<lob::Order>);
static_assert(std::is_trivially_copyable_v<lob::Trade>);
static_assert(sizeof(lob::Order) <= 48, "keep orders small: ~1.5 per cache line");

TEST(Types, OppositeSide) {
  EXPECT_EQ(lob::opposite(lob::Side::kBuy), lob::Side::kSell);
  EXPECT_EQ(lob::opposite(lob::Side::kSell), lob::Side::kBuy);
}

TEST(Types, SubmitResultDefaultsToAccepted) {
  lob::SubmitResult r;
  EXPECT_TRUE(r.accepted());
  EXPECT_EQ(r.filled, 0);
  EXPECT_FALSE(r.rested);

  r.reject = lob::RejectReason::kBadQty;
  EXPECT_FALSE(r.accepted());
}
