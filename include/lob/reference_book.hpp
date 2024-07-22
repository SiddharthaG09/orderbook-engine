#pragma once

#include <lob/types.hpp>

#include <cstddef>
#include <deque>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

namespace lob {

// Deliberately naive matching book: std::map of std::deque levels, linear
// scans where convenient. It exists for two jobs:
//
//   1. Differential-test oracle: independently implemented, obviously correct,
//      sharing no code with the fast path beyond the public types.
//   2. Benchmark baseline: the "textbook" structure the ladder design is
//      measured against.
//
// Semantics must match Engine exactly — same validation order, same priority
// rules, same trade emission — and the differential suite enforces that.
class ReferenceBook {
 public:
  struct Config {
    Price min_price = 0;
    Price max_price = 1'000'000;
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

  explicit ReferenceBook(const Config& cfg) : min_(cfg.min_price), max_(cfg.max_price) {}

  template <typename Listener>
  SubmitResult submit(OrderId id, Side side, OrderType type, Price price, Qty qty,
                      Listener&& on_trade) {
    SubmitResult res;
    if (qty <= 0) {
      res.reject = RejectReason::kBadQty;
      return res;
    }
    if (type != OrderType::kMarket && (price < min_ || price > max_)) {
      res.reject = RejectReason::kPriceOutOfBand;
      return res;
    }
    if (index_.contains(id)) {
      res.reject = RejectReason::kDuplicateId;
      return res;
    }

    if (side == Side::kBuy) {
      res.filled = match_against(asks_, id, type, price, qty, on_trade,
                                 [](Price best, Price lim) { return best <= lim; });
    } else {
      res.filled = match_against(bids_, id, type, price, qty, on_trade,
                                 [](Price best, Price lim) { return best >= lim; });
    }

    const Qty rest = qty - res.filled;
    if (rest > 0 && type == OrderType::kLimit) {
      level_of(side, price).push_back(RefOrder{id, rest});
      index_.emplace(id, Key{side, price});
      res.rested = true;
    }
    return res;
  }

  RejectReason cancel(OrderId id) {
    const auto it = index_.find(id);
    if (it == index_.end()) return RejectReason::kUnknownOrder;
    erase_from_level(it->second, id);
    index_.erase(it);
    return RejectReason::kNone;
  }

  template <typename Listener>
  SubmitResult modify(OrderId id, Price new_price, Qty new_qty, Listener&& on_trade) {
    SubmitResult res;
    const auto it = index_.find(id);
    if (it == index_.end()) {
      res.reject = RejectReason::kUnknownOrder;
      return res;
    }
    if (new_qty <= 0) {
      res.reject = RejectReason::kBadQty;
      return res;
    }
    if (new_price < min_ || new_price > max_) {
      res.reject = RejectReason::kPriceOutOfBand;
      return res;
    }
    RefOrder& o = find_in_level(it->second, id);
    if (new_price == it->second.price && new_qty <= o.remaining) {
      o.remaining = new_qty;  // in-place decrease (or no-op): priority kept
      res.rested = true;
      return res;
    }
    const Side side = it->second.side;
    erase_from_level(it->second, id);
    index_.erase(it);
    return submit(id, side, OrderType::kLimit, new_price, new_qty, on_trade);
  }

  [[nodiscard]] std::optional<Price> best_bid() const {
    return bids_.empty() ? std::nullopt : std::optional<Price>(bids_.begin()->first);
  }
  [[nodiscard]] std::optional<Price> best_ask() const {
    return asks_.empty() ? std::nullopt : std::optional<Price>(asks_.begin()->first);
  }

  [[nodiscard]] std::vector<LevelView> depth(Side s, std::size_t n) const {
    std::vector<LevelView> out;
    auto emit = [&out, n](const auto& levels) {
      for (const auto& [price, q] : levels) {
        if (out.size() >= n) break;
        Qty total = 0;
        for (const RefOrder& o : q) total += o.remaining;
        out.push_back(LevelView{price, total, static_cast<std::uint32_t>(q.size())});
      }
    };
    if (s == Side::kBuy) {
      emit(bids_);
    } else {
      emit(asks_);
    }
    return out;
  }

  [[nodiscard]] std::optional<OrderView> find(OrderId id) const {
    const auto it = index_.find(id);
    if (it == index_.end()) return std::nullopt;
    const auto& q = (it->second.side == Side::kBuy) ? bids_.at(it->second.price)
                                                    : asks_.at(it->second.price);
    for (const RefOrder& o : q) {
      if (o.id == id) return OrderView{it->second.side, it->second.price, o.remaining};
    }
    return std::nullopt;  // unreachable if index is coherent
  }

  [[nodiscard]] std::size_t open_orders() const { return index_.size(); }

 private:
  struct RefOrder {
    OrderId id;
    Qty remaining;
  };
  struct Key {
    Side side;
    Price price;
  };

  using BidMap = std::map<Price, std::deque<RefOrder>, std::greater<Price>>;
  using AskMap = std::map<Price, std::deque<RefOrder>>;

  std::deque<RefOrder>& level_of(Side s, Price p) {
    if (s == Side::kBuy) return bids_[p];
    return asks_[p];
  }

  // Matches `qty` against the front of `levels` (already best-first for either
  // map type); returns the total filled and erases emptied makers/levels.
  template <typename Map, typename Listener, typename CrossFn>
  Qty match_against(Map& levels, OrderId taker, OrderType type, Price limit, Qty qty,
                    Listener&& on_trade, CrossFn crossed) {
    Qty filled = 0;
    while (qty > 0 && !levels.empty()) {
      auto lvl = levels.begin();
      if (type != OrderType::kMarket && !crossed(lvl->first, limit)) break;
      auto& queue = lvl->second;
      while (qty > 0 && !queue.empty()) {
        RefOrder& maker = queue.front();
        const Qty fill = (qty < maker.remaining) ? qty : maker.remaining;
        qty -= fill;
        filled += fill;
        maker.remaining -= fill;
        on_trade(Trade{taker, maker.id, lvl->first, fill});
        if (maker.remaining == 0) {
          index_.erase(maker.id);
          queue.pop_front();
        }
      }
      if (queue.empty()) levels.erase(lvl);
    }
    return filled;
  }

  void erase_from_level(const Key& key, OrderId id) {
    auto erase_in = [&](auto& levels) {
      auto lvl = levels.find(key.price);
      auto& q = lvl->second;
      for (auto qi = q.begin(); qi != q.end(); ++qi) {
        if (qi->id == id) {
          q.erase(qi);
          break;
        }
      }
      if (q.empty()) levels.erase(lvl);
    };
    if (key.side == Side::kBuy) {
      erase_in(bids_);
    } else {
      erase_in(asks_);
    }
  }

  RefOrder& find_in_level(const Key& key, OrderId id) {
    auto& q = (key.side == Side::kBuy) ? bids_.at(key.price) : asks_.at(key.price);
    for (RefOrder& o : q) {
      if (o.id == id) return o;
    }
    // Index coherence guarantees presence; keep -Werror happy.
    return q.front();
  }

  Price min_;
  Price max_;
  BidMap bids_;
  AskMap asks_;
  std::unordered_map<OrderId, Key> index_;
};

}  // namespace lob
