#pragma once

#include <lob/intrusive_list.hpp>
#include <lob/types.hpp>

#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace lob {

// One price level: its FIFO of resting orders plus cached aggregates, so depth
// queries never walk the queue.
struct Level {
  OrderFifo orders;
  Qty total_qty = 0;
  std::uint32_t order_count = 0;
};

// Contiguous array of price levels over a fixed inclusive price band, one
// instance per side.
//
// Prices map to slots such that slot 0 is always the BEST price for the side
// (asks ascend from min_price, bids descend from max_price). That
// canonicalization lets a single primitive — "first set bit at or after s" —
// implement next-best for both sides. Level lookup by price is O(1) array
// indexing; re-finding the best after a level drains is a countr_zero word
// scan over the occupancy bitmap (64 levels per word), so even a 10k-tick gap
// costs ~160 word reads worst case, not a tree walk.
class Ladder {
 public:
  static constexpr std::size_t npos = static_cast<std::size_t>(-1);

  Ladder(Side side, Price min_price, Price max_price)
      : side_(side), min_(min_price), max_(max_price) {
    assert(min_ <= max_);
    const auto width = static_cast<std::size_t>(max_ - min_ + 1);
    levels_.resize(width);
    words_.resize((width + 63) / 64, 0);
  }

  [[nodiscard]] Side side() const { return side_; }
  [[nodiscard]] bool in_band(Price p) const { return p >= min_ && p <= max_; }

  [[nodiscard]] Level& at(Price p) { return levels_[slot_of(p)]; }
  [[nodiscard]] const Level& at(Price p) const { return levels_[slot_of(p)]; }

  [[nodiscard]] bool has_best() const { return best_ != npos; }
  [[nodiscard]] Price best_price() const {
    assert(has_best());
    return price_of(best_);
  }

  // Slot-level iteration, used by the book for depth snapshots and validation.
  [[nodiscard]] std::size_t best_slot() const { return best_; }
  [[nodiscard]] std::size_t next_occupied_after(std::size_t s) const { return scan_from(s + 1); }
  [[nodiscard]] Price price_at(std::size_t s) const { return price_of(s); }
  [[nodiscard]] const Level& level_at_slot(std::size_t s) const { return levels_[s]; }

  // The book calls these exactly when a level transitions empty <-> non-empty.
  void set_occupied(Price p) {
    const std::size_t s = slot_of(p);
    words_[s >> 6] |= (std::uint64_t{1} << (s & 63));
    if (s < best_) best_ = s;
  }
  void clear_occupied(Price p) {
    const std::size_t s = slot_of(p);
    words_[s >> 6] &= ~(std::uint64_t{1} << (s & 63));
    if (s == best_) best_ = scan_from(s + 1);
  }

 private:
  [[nodiscard]] std::size_t slot_of(Price p) const {
    assert(in_band(p));
    return static_cast<std::size_t>(side_ == Side::kSell ? p - min_ : max_ - p);
  }
  [[nodiscard]] Price price_of(std::size_t s) const {
    return side_ == Side::kSell ? min_ + static_cast<Price>(s) : max_ - static_cast<Price>(s);
  }

  // First occupied slot at or after s, or npos.
  [[nodiscard]] std::size_t scan_from(std::size_t s) const {
    std::size_t w = s >> 6;
    if (w >= words_.size()) return npos;
    std::uint64_t cur = words_[w] & (~std::uint64_t{0} << (s & 63));
    while (cur == 0) {
      if (++w == words_.size()) return npos;
      cur = words_[w];
    }
    return (w << 6) + static_cast<std::size_t>(std::countr_zero(cur));
  }

  Side side_;
  Price min_;
  Price max_;
  std::vector<Level> levels_;
  std::vector<std::uint64_t> words_;  // occupancy bitmap, 1 = level non-empty
  std::size_t best_ = npos;           // cached best slot
};

}  // namespace lob
