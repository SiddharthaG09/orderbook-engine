#pragma once

#include <lob/types.hpp>

#include <cassert>
#include <cstddef>
#include <type_traits>
#include <vector>

namespace lob {

// Vector-backed slab pool addressed by Idx. Freed slots are chained into a
// LIFO free list that threads through the item's own `next` field, so a slot
// costs exactly sizeof(T) — no side metadata. LIFO reuse keeps recently
// touched slots (still cache-hot) at the front.
//
// Growth is amortized push_back; after a warmup phase (or an up-front
// reserve), alloc/free never touch the heap. Indices remain valid across
// growth because all references are indices, never pointers.
//
// Requirements on T: trivially copyable, with an `Idx next` member the pool
// may scribble on while the slot is free.
template <typename T>
class Pool {
  static_assert(std::is_trivially_copyable_v<T>);
  static_assert(std::is_same_v<decltype(T::next), Idx>,
                "free list threads through T::next");

 public:
  Pool() = default;
  explicit Pool(std::size_t initial_capacity) { slots_.reserve(initial_capacity); }

  // Returns a slot whose contents are unspecified; the caller initializes it.
  [[nodiscard]] Idx alloc() {
    ++live_;
    if (free_head_ != kNullIdx) {
      const Idx i = free_head_;
      free_head_ = slots_[i].next;
      return i;
    }
    assert(slots_.size() < kNullIdx);
    slots_.emplace_back();
    return static_cast<Idx>(slots_.size() - 1);
  }

  void free(Idx i) {
    assert(i < slots_.size());
    assert(live_ > 0);
    slots_[i].next = free_head_;
    free_head_ = i;
    --live_;
  }

  [[nodiscard]] T& operator[](Idx i) {
    assert(i < slots_.size());
    return slots_[i];
  }
  [[nodiscard]] const T& operator[](Idx i) const {
    assert(i < slots_.size());
    return slots_[i];
  }

  [[nodiscard]] std::size_t live() const { return live_; }
  [[nodiscard]] std::size_t capacity() const { return slots_.size(); }

 private:
  std::vector<T> slots_;
  Idx free_head_ = kNullIdx;
  std::size_t live_ = 0;
};

}  // namespace lob
