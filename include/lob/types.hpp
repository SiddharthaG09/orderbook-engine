#pragma once

#include <cstdint>

namespace lob {

// Prices are integer ticks and quantities integer lots: the matching core never
// touches floating point, so comparison and arithmetic are exact.
using Price = std::int64_t;
using Qty = std::int64_t;
using OrderId = std::uint64_t;

// Pool slot index; orders reference each other by index, not pointer, so the
// whole book is relocatable and links are half the size of pointers.
using Idx = std::uint32_t;
inline constexpr Idx kNullIdx = 0xFFFFFFFFu;

enum class Side : std::uint8_t { kBuy = 0, kSell = 1 };

[[nodiscard]] constexpr Side opposite(Side s) {
  return s == Side::kBuy ? Side::kSell : Side::kBuy;
}

enum class OrderType : std::uint8_t {
  kLimit,   // match while crossed, rest any remainder
  kMarket,  // take available liquidity, never rests
  kIoc,     // limit-capped, unfilled remainder is canceled
};

enum class RejectReason : std::uint8_t {
  kNone = 0,
  kPriceOutOfBand,  // outside the ladder's configured [min, max] band
  kBadQty,          // qty <= 0
  kDuplicateId,     // a live order with this id already exists
  kUnknownOrder,    // cancel/modify target does not exist (or fully filled)
};

// A resting order. The intrusive prev/next links place it in its price level's
// FIFO queue; they are pool indices (see pool.hpp), keeping Order trivially
// copyable and the book free of raw pointers.
struct Order {
  OrderId id;
  Price price;
  Qty remaining;
  Idx prev;
  Idx next;
  Side side;
};

// One fill, emitted in sequence during matching. Price is the maker's resting
// price: any price improvement goes to the taker.
struct Trade {
  OrderId taker_id;
  OrderId maker_id;
  Price price;
  Qty qty;
};

// Outcome of a submit: immediate fills are reported through the listener; this
// summarizes what happened to the order itself.
struct SubmitResult {
  RejectReason reject{RejectReason::kNone};
  Qty filled{0};
  bool rested{false};

  [[nodiscard]] constexpr bool accepted() const { return reject == RejectReason::kNone; }
};

}  // namespace lob
