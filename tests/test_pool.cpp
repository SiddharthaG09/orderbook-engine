#include <gtest/gtest.h>

#include <lob/pool.hpp>
#include <lob/types.hpp>
#include <vector>

namespace {

using lob::Idx;
using lob::Order;
using lob::Pool;

TEST(Pool, AllocReturnsDistinctSlots) {
  Pool<Order> pool;
  const Idx a = pool.alloc();
  const Idx b = pool.alloc();
  const Idx c = pool.alloc();
  EXPECT_NE(a, b);
  EXPECT_NE(b, c);
  EXPECT_NE(a, c);
  EXPECT_EQ(pool.live(), 3u);
}

TEST(Pool, ValuesPersistAndAreIndependent) {
  Pool<Order> pool;
  const Idx a = pool.alloc();
  const Idx b = pool.alloc();
  pool[a].id = 1;
  pool[a].remaining = 100;
  pool[b].id = 2;
  pool[b].remaining = 200;
  EXPECT_EQ(pool[a].id, 1u);
  EXPECT_EQ(pool[a].remaining, 100);
  EXPECT_EQ(pool[b].id, 2u);
  EXPECT_EQ(pool[b].remaining, 200);
}

TEST(Pool, FreeThenAllocReusesLifo) {
  Pool<Order> pool;
  const Idx a = pool.alloc();
  const Idx b = pool.alloc();
  const std::size_t cap = pool.capacity();

  pool.free(a);
  pool.free(b);
  EXPECT_EQ(pool.live(), 0u);

  // LIFO: most recently freed comes back first; capacity does not grow.
  EXPECT_EQ(pool.alloc(), b);
  EXPECT_EQ(pool.alloc(), a);
  EXPECT_EQ(pool.capacity(), cap);
  EXPECT_EQ(pool.live(), 2u);
}

TEST(Pool, GrowsBeyondInitialCapacity) {
  Pool<Order> pool(4);
  std::vector<Idx> idxs;
  for (int i = 0; i < 100; ++i) {
    const Idx x = pool.alloc();
    pool[x].id = static_cast<lob::OrderId>(i);
    idxs.push_back(x);
  }
  EXPECT_EQ(pool.live(), 100u);
  // Values survive vector growth (index-addressed, never pointer-addressed).
  for (int i = 0; i < 100; ++i) {
    EXPECT_EQ(pool[idxs[static_cast<std::size_t>(i)]].id, static_cast<lob::OrderId>(i));
  }
}

TEST(Pool, InterleavedAllocFreeStaysConsistent) {
  Pool<Order> pool;
  std::vector<Idx> live;
  for (int round = 0; round < 10; ++round) {
    for (int i = 0; i < 8; ++i) {
      const Idx x = pool.alloc();
      pool[x].id = static_cast<lob::OrderId>(round * 100 + i);
      live.push_back(x);
    }
    // Free every other one (all even indices, including a trailing one).
    for (std::size_t i = 0; i < live.size(); i += 2) {
      pool.free(live[i]);
    }
    std::vector<Idx> kept;
    for (std::size_t i = 0; i < live.size(); ++i) {
      if (i % 2 == 1) kept.push_back(live[i]);
    }
    live = kept;
  }
  EXPECT_EQ(pool.live(), live.size());
}

}  // namespace
