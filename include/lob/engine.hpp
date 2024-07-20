#pragma once

#include <lob/book.hpp>
#include <lob/types.hpp>

#include <algorithm>
#include <utility>

namespace lob {

// Price-time-priority matching on top of the passive book.
//
// The listener is a per-call template parameter (any callable taking
// `const Trade&`), so a no-op listener inlines to nothing in benchmarks while
// the Python boundary passes a buffer-appending one — same engine, no virtual
// dispatch on the hot path.
class Engine : public Book {
 public:
  using Book::Book;

  // Submits an order. Limit: match while crossed, rest the remainder.
  // Market: take liquidity at any price, never rests (price arg ignored).
  // IOC: like limit, but the unfilled remainder is canceled instead of rested.
  // Trades are emitted in execution order; price is always the maker's.
  template <typename Listener>
  SubmitResult submit(OrderId id, Side side, OrderType type, Price price, Qty qty,
                      Listener&& on_trade) {
    SubmitResult res;
    if (qty <= 0) {
      res.reject = RejectReason::kBadQty;
      return res;
    }
    if (type != OrderType::kMarket && !bids_.in_band(price)) {
      res.reject = RejectReason::kPriceOutOfBand;
      return res;
    }
    if (id_map_.contains(id)) {
      res.reject = RejectReason::kDuplicateId;
      return res;
    }

    Ladder& opp = ladder(opposite(side));
    while (qty > 0 && opp.has_best() && crosses(side, type, price, opp.best_price())) {
      const Price lvl_price = opp.best_price();
      Level& lv = opp.at(lvl_price);
      while (qty > 0 && !lv.orders.empty()) {
        const Idx m = lv.orders.head;  // oldest order: time priority
        Order& maker = pool_[m];
        const Qty fill = std::min(qty, maker.remaining);
        qty -= fill;
        maker.remaining -= fill;
        lv.total_qty -= fill;
        res.filled += fill;
        on_trade(Trade{id, maker.id, lvl_price, fill});
        if (maker.remaining == 0) {
          lv.orders.erase(pool_, m);
          --lv.order_count;
          id_map_.erase(maker.id);
          pool_.free(m);
        }
      }
      if (lv.orders.empty()) {
        opp.clear_occupied(lvl_price);  // advances best; outer loop re-checks the cross
      }
    }

    if (qty > 0 && type == OrderType::kLimit) {
      const RejectReason r = add_resting(id, side, price, qty);
      assert(r == RejectReason::kNone);
      static_cast<void>(r);
      res.rested = true;
    }
    return res;
  }

  // Cancel/replace with matching semantics: a pure qty decrease at the same
  // price stays in place (keeps priority); anything else is a cancel plus a
  // fresh limit submit with the same id — which may execute if it crosses.
  template <typename Listener>
  SubmitResult modify(OrderId id, Price new_price, Qty new_qty, Listener&& on_trade) {
    SubmitResult res;
    const auto it = id_map_.find(id);
    if (it == id_map_.end()) {
      res.reject = RejectReason::kUnknownOrder;
      return res;
    }
    if (new_qty <= 0) {
      res.reject = RejectReason::kBadQty;
      return res;
    }
    if (!bids_.in_band(new_price)) {
      res.reject = RejectReason::kPriceOutOfBand;
      return res;
    }
    const Idx i = it->second;
    Order& o = pool_[i];
    if (new_price == o.price && new_qty <= o.remaining) {
      if (new_qty < o.remaining) {
        ladder(o.side).at(o.price).total_qty -= (o.remaining - new_qty);
        o.remaining = new_qty;
      }
      res.rested = true;
      return res;
    }
    const Side side = o.side;
    unlink_from_level(i);
    pool_.free(i);
    id_map_.erase(it);
    return submit(id, side, OrderType::kLimit, new_price, new_qty,
                  std::forward<Listener>(on_trade));
  }

 private:
  [[nodiscard]] static constexpr bool crosses(Side taker_side, OrderType type, Price limit,
                                              Price best_opp) {
    if (type == OrderType::kMarket) return true;
    return taker_side == Side::kBuy ? best_opp <= limit : best_opp >= limit;
  }
};

}  // namespace lob
