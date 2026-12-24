// SPDX-License-Identifier: GPL-3.0-or-later
//
// Loading the pages of mapped audio files before playback reads them
// (decided by the owner on 2026-12-07). The projection asks for a file
// when it maps it, which is when a project is set or a clip's file first
// enters a plan; a thread of the prefaulter's own then reads a frame on
// every page of it (MediaFile::prefault()), never the main thread or an
// audio thread. Files are taken in the order asked for, each kept alive
// until it is done. What remains under memory pressure is in
// media_file.hpp.
#ifndef LINA_ENGINE_INTERNAL_PREFAULTER_HPP
#define LINA_ENGINE_INTERNAL_PREFAULTER_HPP

#include "lina/engine/internal/media_file.hpp"

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>
#include <vector>

namespace lina::engine::internal {

class Prefaulter {
public:
  /// A file done, and the thread that did it.
  struct Done {
    std::filesystem::path file;
    std::thread::id thread;
  };

  Prefaulter();
  /// Stops part-way through the file at hand; files still waiting are left.
  ~Prefaulter();
  Prefaulter(const Prefaulter &) = delete;
  Prefaulter &operator=(const Prefaulter &) = delete;
  Prefaulter(Prefaulter &&) = delete;
  Prefaulter &operator=(Prefaulter &&) = delete;

  /// Main thread. Loads `file`'s pages soon.
  void request(std::shared_ptr<const MediaFile> file);

  /// Every file asked for, in order.
  [[nodiscard]] std::vector<std::filesystem::path> requested() const;
  /// Every file done, in order, with the thread that did it.
  [[nodiscard]] std::vector<Done> done() const;
  /// Waits until no file waits or is being done; for tests.
  void waitUntilIdle() const;

private:
  void run(const std::stop_token &stop);

  mutable std::mutex mutex_;
  mutable std::condition_variable_any changed_;
  std::deque<std::shared_ptr<const MediaFile>> waiting_;
  // Files requested and not yet done, the one being read included.
  std::size_t unfinished_{0};
  std::vector<std::filesystem::path> requested_;
  std::vector<Done> done_;
  std::jthread thread_;
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_PREFAULTER_HPP
