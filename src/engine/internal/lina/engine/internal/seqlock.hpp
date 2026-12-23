// SPDX-License-Identifier: GPL-3.0-or-later
//
// A few 64-bit words that one thread writes and another reads, always all of
// them from the same write: how the audio thread hands the playhead and the
// state of the session to the message thread, and how the message thread
// hands a run to the audio thread, without either ever waiting for the other.
#ifndef LINA_ENGINE_INTERNAL_SEQLOCK_HPP
#define LINA_ENGINE_INTERNAL_SEQLOCK_HPP

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace lina::engine::internal {

/// `Count` words, one writer at a time. Writing never waits. tryLoad() never
/// waits either: it gives nothing while a write is under way, which is what
/// an audio thread uses. load() tries until it gets a whole write, so it is
/// not real-time: only the message thread uses it.
template <std::size_t Count> class WordSeqlock {
public:
  using Words = std::array<std::uint64_t, Count>;

  void store(const Words &words) [[clang::nonblocking]] {
    beginStore();
    for (std::size_t index = 0; index < words.size(); ++index) {
      words_.at(index).store(words.at(index), std::memory_order_relaxed);
    }
    endStore();
  }

  [[nodiscard]] std::optional<Words> tryLoad() const [[clang::nonblocking]] {
    Words words{};
    const std::uint64_t before = sequence_.load(std::memory_order_acquire);
    for (std::size_t index = 0; index < words.size(); ++index) {
      words.at(index) = words_.at(index).load(std::memory_order_relaxed);
    }
    std::atomic_thread_fence(std::memory_order_acquire);
    const std::uint64_t after = sequence_.load(std::memory_order_relaxed);
    // Whole: no write began or ended in between, and none was under way.
    if (((before ^ after) | (before & 1U)) != 0) {
      return std::nullopt;
    }
    return words;
  }

  [[nodiscard]] Words load() const {
    for (;;) {
      if (const auto words = tryLoad()) {
        return *words;
      }
    }
  }

  /// store() is beginStore(), the words, endStore(). Apart, they let a test
  /// hold a write open, as a writer that is preempted half-way does.
  void beginStore() [[clang::nonblocking]] {
    sequence_.store(sequence_.load(std::memory_order_relaxed) + 1,
                    std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
  }
  void endStore() [[clang::nonblocking]] {
    sequence_.store(sequence_.load(std::memory_order_relaxed) + 1,
                    std::memory_order_release);
  }

private:
  std::atomic<std::uint64_t> sequence_{0};
  std::array<std::atomic<std::uint64_t>, Count> words_{};
};

/// The playhead's and the run's four words (block_runner.hpp).
using Seqlock = WordSeqlock<4>;

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_SEQLOCK_HPP
