#pragma once

#include <lob/pool.hpp>
#include <lob/types.hpp>

#include <cassert>

namespace lob {

// Intrusive FIFO queue of pooled orders — a price level's time-priority queue.
// The queue itself stores only {head, tail}; the links live in Order::prev/next.
// Every operation is O(1) given the order's pool index; erase needs no search,
// which is what makes O(1) cancel-by-id possible at the book level.
struct OrderFifo {
  Idx head = kNullIdx;
  Idx tail = kNullIdx;

  [[nodiscard]] bool empty() const { return head == kNullIdx; }

  void push_back(Pool<Order>& pool, Idx i) {
    Order& o = pool[i];
    o.next = kNullIdx;
    o.prev = tail;
    if (tail != kNullIdx) {
      pool[tail].next = i;
    } else {
      head = i;
    }
    tail = i;
  }

  void erase(Pool<Order>& pool, Idx i) {
    Order& o = pool[i];
    if (o.prev != kNullIdx) {
      pool[o.prev].next = o.next;
    } else {
      assert(head == i);
      head = o.next;
    }
    if (o.next != kNullIdx) {
      pool[o.next].prev = o.prev;
    } else {
      assert(tail == i);
      tail = o.prev;
    }
    o.prev = kNullIdx;
    o.next = kNullIdx;
  }

  [[nodiscard]] Idx pop_front(Pool<Order>& pool) {
    const Idx i = head;
    assert(i != kNullIdx);
    erase(pool, i);
    return i;
  }
};

}  // namespace lob
