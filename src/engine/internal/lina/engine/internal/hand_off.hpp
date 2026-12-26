// SPDX-License-Identifier: GPL-3.0-or-later
//
// One object at a time handed from the main thread to the audio thread: the
// sequencer's sequences (sequencer.hpp), the audio player's plans
// (audio_player.hpp), a track's recording rings and the metronome's clicks.
// The main thread publishes by storing one atomic pointer; the audio thread
// marks the object it is about to use in a second atomic, checks that it is
// still the newest, and clears the mark when it is done. The main thread
// frees every object but the newest and the marked one. Both sides store
// before they load, in one total order, so an object the audio thread is
// about to use is either still the newest or marked before the main thread
// looks. Nothing is allocated, locked or freed on the audio thread, and at
// most two objects are kept, and two more when the audio thread goes on
// using some between its blocks (hold()).
#ifndef LINA_ENGINE_INTERNAL_HAND_OFF_HPP
#define LINA_ENGINE_INTERNAL_HAND_OFF_HPP

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace lina::engine::internal {

template <class Item> class HandOff {
public:
  // --- Main thread ---

  /// From the next take() on, `item` (null for none).
  void publish(std::shared_ptr<Item> item) {
    Item *raw = item.get();
    kept_.push_back(std::move(item));
    current_.store(raw);
    retire();
  }
  /// What was published last; null before the first publication.
  [[nodiscard]] std::shared_ptr<Item> latest() const {
    return kept_.empty() ? nullptr : kept_.back();
  }
  /// Every object kept alive, oldest first: the one the audio thread may
  /// still use, then the newest.
  [[nodiscard]] std::span<const std::shared_ptr<Item>> kept() const {
    return kept_;
  }
  /// Frees what the audio thread does not use.
  void retire() {
    // Stored before this is loaded, in one total order with the audio
    // thread's store of the mark and its second load (take()).
    const Item *used = inUse_.load();
    // In the order an item passes through them, so that none is missed on
    // its way from one to the next.
    const Item *held = held_.load();
    const Item *heldBefore = heldBefore_.load();
    const Item *newest = kept_.empty() ? nullptr : kept_.back().get();
    std::erase_if(kept_, [&](const std::shared_ptr<Item> &item) {
      return item.get() != newest && item.get() != used && item.get() != held &&
             item.get() != heldBefore;
    });
  }

  // --- Audio thread ---

  /// The newest item, marked in use until release(); null for none.
  Item *take() noexcept [[clang::nonblocking]] {
    Item *latest = current_.load();
    for (;;) {
      inUse_.store(latest);
      Item *again = current_.load();
      if (again == latest) {
        return latest;
      }
      latest = again;
    }
  }
  void release() noexcept [[clang::nonblocking]] {
    inUse_.store(nullptr, std::memory_order_release);
  }
  /// Before release(): goes on using these two, either null, until the next
  /// hold(). `item` is the one taken now or the one held before;
  /// `before` is what was held as either.
  void hold(Item *item, Item *before) noexcept [[clang::nonblocking]] {
    heldBefore_.store(before);
    held_.store(item);
  }

private:
  std::vector<std::shared_ptr<Item>> kept_;
  std::atomic<Item *> current_{nullptr};
  std::atomic<Item *> inUse_{nullptr};
  std::atomic<Item *> held_{nullptr};
  std::atomic<Item *> heldBefore_{nullptr};
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_HAND_OFF_HPP
