#pragma once

#include <lob/ladder.hpp>
#include <lob/pool.hpp>
#include <lob/types.hpp>

#include <cassert>
#include <cstddef>
#include <optional>
#include <unordered_map>
#include <vector>

namespace lob {

// Limit order book over two price ladders. This layer is passive: it places,
// cancels, and modifies *resting* orders in O(1) and answers BBO/depth
// queries. Crossing (the matching loop) is layered on top in engine.hpp.
class Book {
 public:
  struct Config {
    Price min_price = 0;
    Price max_price = 1'000'000;
    std::size_t expected_orders = 1024;  // pool/id-map warmup reservation
  };

  struct LevelView {
    Price price;
    Qty qty;
    std::uint32_t orders;
  };

  struct OrderView {
    Side side;
    Price price;
    Qty remaining;
  };

  explicit Book(const Config& cfg)
      : bids_(Side::kBuy, cfg.min_price, cfg.max_price),
        asks_(Side::kSell, cfg.min_price, cfg.max_price),
        pool_(cfg.expected_orders) {
    id_map_.reserve(cfg.expected_orders);
  }

  // Places a resting order without attempting to match. The engine is
  // responsible for only calling this with non-crossing remainders.
  RejectReason add_resting(OrderId id, Side side, Price price, Qty qty) {
    if (qty <= 0) return RejectReason::kBadQty;
    if (!bids_.in_band(price)) return RejectReason::kPriceOutOfBand;  // bands match on both sides
    if (id_map_.contains(id)) return RejectReason::kDuplicateId;
    const Idx i = pool_.alloc();
    Order& o = pool_[i];
    o.id = id;
    o.price = price;
    o.remaining = qty;
    o.side = side;
    o.prev = kNullIdx;
    o.next = kNullIdx;
    link_into_level(i);
    id_map_.emplace(id, i);
    return RejectReason::kNone;
  }

  RejectReason cancel(OrderId id) {
    const auto it = id_map_.find(id);
    if (it == id_map_.end()) return RejectReason::kUnknownOrder;
    const Idx i = it->second;
    unlink_from_level(i);
    pool_.free(i);
    id_map_.erase(it);
    return RejectReason::kNone;
  }

  // Exchange-standard priority rules: a pure quantity decrease at the same
  // price keeps time priority; a price change or quantity increase re-queues
  // the order at the back of its (possibly new) level.
  RejectReason modify(OrderId id, Price new_price, Qty new_qty) {
    const auto it = id_map_.find(id);
    if (it == id_map_.end()) return RejectReason::kUnknownOrder;
    if (new_qty <= 0) return RejectReason::kBadQty;
    if (!bids_.in_band(new_price)) return RejectReason::kPriceOutOfBand;
    const Idx i = it->second;
    Order& o = pool_[i];
    if (new_price == o.price && new_qty == o.remaining) return RejectReason::kNone;
    if (new_price == o.price && new_qty < o.remaining) {
      ladder(o.side).at(o.price).total_qty -= (o.remaining - new_qty);
      o.remaining = new_qty;
      return RejectReason::kNone;
    }
    unlink_from_level(i);
    o.price = new_price;
    o.remaining = new_qty;
    link_into_level(i);
    return RejectReason::kNone;
  }

  [[nodiscard]] bool has_best(Side s) const { return ladder(s).has_best(); }
  [[nodiscard]] Price best_price(Side s) const { return ladder(s).best_price(); }
  [[nodiscard]] std::optional<Price> best_bid() const {
    return bids_.has_best() ? std::optional<Price>(bids_.best_price()) : std::nullopt;
  }
  [[nodiscard]] std::optional<Price> best_ask() const {
    return asks_.has_best() ? std::optional<Price>(asks_.best_price()) : std::nullopt;
  }

  // Top-n levels, best first (bids descending, asks ascending). Not a hot-path
  // API: allocates the result vector.
  [[nodiscard]] std::vector<LevelView> depth(Side s, std::size_t n) const {
    std::vector<LevelView> out;
    const Ladder& lad = ladder(s);
    for (std::size_t slot = lad.best_slot(); slot != Ladder::npos && out.size() < n;
         slot = lad.next_occupied_after(slot)) {
      const Level& lv = lad.level_at_slot(slot);
      out.push_back(LevelView{lad.price_at(slot), lv.total_qty, lv.order_count});
    }
    return out;
  }

  [[nodiscard]] std::optional<OrderView> find(OrderId id) const {
    const auto it = id_map_.find(id);
    if (it == id_map_.end()) return std::nullopt;
    const Order& o = pool_[it->second];
    return OrderView{o.side, o.price, o.remaining};
  }

  [[nodiscard]] std::size_t open_orders() const { return id_map_.size(); }

  // Full structural self-check: link integrity, level aggregates, occupancy
  // bitmap coherence, id-map round trips. O(book size) — for tests and the
  // differential harness, never the hot path.
  [[nodiscard]] bool validate() const {
    std::size_t counted = 0;
    for (const Side s : {Side::kBuy, Side::kSell}) {
      const Ladder& lad = ladder(s);
      for (std::size_t slot = lad.best_slot(); slot != Ladder::npos;
           slot = lad.next_occupied_after(slot)) {
        const Level& lv = lad.level_at_slot(slot);
        if (lv.orders.empty()) return false;  // occupancy bit set on empty level
        Qty sum = 0;
        std::uint32_t cnt = 0;
        Idx prev = kNullIdx;
        for (Idx i = lv.orders.head; i != kNullIdx; i = pool_[i].next) {
          const Order& o = pool_[i];
          if (o.prev != prev) return false;
          if (o.side != s || o.price != lad.price_at(slot)) return false;
          if (o.remaining <= 0) return false;
          const auto it = id_map_.find(o.id);
          if (it == id_map_.end() || it->second != i) return false;
          sum += o.remaining;
          ++cnt;
          prev = i;
        }
        if (lv.orders.tail != prev) return false;
        if (sum != lv.total_qty || cnt != lv.order_count) return false;
        counted += cnt;
      }
    }
    return counted == id_map_.size();
  }

 protected:
  [[nodiscard]] Ladder& ladder(Side s) { return s == Side::kBuy ? bids_ : asks_; }
  [[nodiscard]] const Ladder& ladder(Side s) const { return s == Side::kBuy ? bids_ : asks_; }

  void link_into_level(Idx i) {
    Order& o = pool_[i];
    Ladder& lad = ladder(o.side);
    Level& lv = lad.at(o.price);
    const bool was_empty = lv.orders.empty();
    lv.orders.push_back(pool_, i);
    lv.total_qty += o.remaining;
    ++lv.order_count;
    if (was_empty) lad.set_occupied(o.price);
  }

  void unlink_from_level(Idx i) {
    Order& o = pool_[i];
    Ladder& lad = ladder(o.side);
    Level& lv = lad.at(o.price);
    lv.orders.erase(pool_, i);
    lv.total_qty -= o.remaining;
    assert(lv.order_count > 0);
    --lv.order_count;
    if (lv.orders.empty()) lad.clear_occupied(o.price);
  }

  Ladder bids_;
  Ladder asks_;
  Pool<Order> pool_;
  std::unordered_map<OrderId, Idx> id_map_;
};

}  // namespace lob
