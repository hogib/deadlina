// SPDX-License-Identifier: GPL-3.0-or-later
//
// A queue of fixed capacity between one thread that pushes and one that pops,
// neither of which ever waits: how what is recorded leaves the audio thread
// (recorder.hpp). The capacity is set when the ring is made, on the main
// thread; pushing and popping never allocate.
//
// The consumer may change threads (the writer thread, or the main thread
// draining at once) as long as a lock it holds orders the two.
#ifndef LINA_ENGINE_INTERNAL_SPSC_RING_HPP
#define LINA_ENGINE_INTERNAL_SPSC_RING_HPP

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace lina::engine::internal {

template <class Item> class SpscRing {
public:
  /// Room for `capacity` items, at least one.
  explicit SpscRing(std::size_t capacity)
      : items_(capacity < 1 ? 1 : capacity) {}

  /// Producer: adds `item`, or returns false when the ring is full.
  bool push(const Item &item) noexcept [[clang::nonblocking]] {
    const std::uint64_t tail = tail_.load(std::memory_order_relaxed);
    if (tail - head_.load(std::memory_order_acquire) >= items_.size()) {
      return false;
    }
    items_.at(tail % items_.size()) = item;
    tail_.store(tail + 1, std::memory_order_release);
    return true;
  }

  /// Consumer: the oldest item, taken out, or nothing.
  std::optional<Item> pop() noexcept {
    const std::uint64_t head = head_.load(std::memory_order_relaxed);
    if (head == tail_.load(std::memory_order_acquire)) {
      return std::nullopt;
    }
    Item item = items_.at(head % items_.size());
    head_.store(head + 1, std::memory_order_release);
    return item;
  }

  /// Consumer: the oldest item, left in the ring, or nothing. Whatever the
  /// producer did before it pushed the item is visible afterwards.
  [[nodiscard]] const Item *peek() const noexcept {
    const std::uint64_t head = head_.load(std::memory_order_relaxed);
    if (head == tail_.load(std::memory_order_acquire)) {
      return nullptr;
    }
    return &items_.at(head % items_.size());
  }

  /// Consumer: takes out the item peek() gave.
  void drop() noexcept {
    head_.store(head_.load(std::memory_order_relaxed) + 1,
                std::memory_order_release);
  }

  /// Consumer: true when nothing waits.
  [[nodiscard]] bool empty() const noexcept { return peek() == nullptr; }

private:
  std::vector<Item> items_;
  std::atomic<std::uint64_t> head_{0};
  std::atomic<std::uint64_t> tail_{0};
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_SPSC_RING_HPP
