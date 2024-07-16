#include <gtest/gtest.h>
#include <lob/intrusive_list.hpp>
#include <lob/pool.hpp>
#include <lob/types.hpp>

#include <vector>

namespace {

using lob::Idx;
using lob::kNullIdx;
using lob::Order;
using lob::OrderFifo;
using lob::Pool;

Idx make(Pool<Order>& pool, lob::OrderId id) {
  const Idx i = pool.alloc();
  pool[i] = Order{};
  pool[i].id = id;
  return i;
}

std::vector<lob::OrderId> ids_front_to_back(const Pool<Order>& pool, const OrderFifo& q) {
  std::vector<lob::OrderId> out;
  for (Idx i = q.head; i != kNullIdx; i = pool[i].next) {
    out.push_back(pool[i].id);
  }
  return out;
}

TEST(OrderFifo, PushBackPreservesFifoOrder) {
  Pool<Order> pool;
  OrderFifo q;
  EXPECT_TRUE(q.empty());

  q.push_back(pool, make(pool, 1));
  q.push_back(pool, make(pool, 2));
  q.push_back(pool, make(pool, 3));

  EXPECT_FALSE(q.empty());
  EXPECT_EQ(ids_front_to_back(pool, q), (std::vector<lob::OrderId>{1, 2, 3}));
}

TEST(OrderFifo, PopFrontReturnsOldestFirst) {
  Pool<Order> pool;
  OrderFifo q;
  q.push_back(pool, make(pool, 1));
  q.push_back(pool, make(pool, 2));

  EXPECT_EQ(pool[q.pop_front(pool)].id, 1u);
  EXPECT_EQ(pool[q.pop_front(pool)].id, 2u);
  EXPECT_TRUE(q.empty());
  EXPECT_EQ(q.tail, kNullIdx);
}

TEST(OrderFifo, EraseMiddleRelinksNeighbors) {
  Pool<Order> pool;
  OrderFifo q;
  const Idx a = make(pool, 1);
  const Idx b = make(pool, 2);
  const Idx c = make(pool, 3);
  q.push_back(pool, a);
  q.push_back(pool, b);
  q.push_back(pool, c);

  q.erase(pool, b);
  EXPECT_EQ(ids_front_to_back(pool, q), (std::vector<lob::OrderId>{1, 3}));
  EXPECT_EQ(pool[c].prev, a);
  // Erased node's links are cleared.
  EXPECT_EQ(pool[b].prev, kNullIdx);
  EXPECT_EQ(pool[b].next, kNullIdx);
}

TEST(OrderFifo, EraseHeadAndTailUpdateEnds) {
  Pool<Order> pool;
  OrderFifo q;
  const Idx a = make(pool, 1);
  const Idx b = make(pool, 2);
  const Idx c = make(pool, 3);
  q.push_back(pool, a);
  q.push_back(pool, b);
  q.push_back(pool, c);

  q.erase(pool, a);
  EXPECT_EQ(q.head, b);
  q.erase(pool, c);
  EXPECT_EQ(q.tail, b);
  EXPECT_EQ(ids_front_to_back(pool, q), (std::vector<lob::OrderId>{2}));

  q.erase(pool, b);
  EXPECT_TRUE(q.empty());
  EXPECT_EQ(q.tail, kNullIdx);
}

TEST(OrderFifo, SurvivesPoolReuse) {
  Pool<Order> pool;
  OrderFifo q;
  const Idx a = make(pool, 1);
  q.push_back(pool, a);
  q.erase(pool, a);
  pool.free(a);

  // Reused slot joins a queue cleanly even though its links were scribbled on
  // by the free list.
  const Idx b = make(pool, 2);
  EXPECT_EQ(b, a);  // LIFO reuse
  q.push_back(pool, b);
  q.push_back(pool, make(pool, 3));
  EXPECT_EQ(ids_front_to_back(pool, q), (std::vector<lob::OrderId>{2, 3}));
}

}  // namespace
