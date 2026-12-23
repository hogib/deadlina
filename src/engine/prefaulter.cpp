// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/prefaulter.hpp"

#include <utility>

namespace lina::engine::internal {

Prefaulter::Prefaulter()
    : thread_([this](const std::stop_token &stop) { run(stop); }) {}

Prefaulter::~Prefaulter() {
  thread_.request_stop();
  thread_.join();
}

void Prefaulter::request(std::shared_ptr<const MediaFile> file) {
  {
    const std::scoped_lock lock(mutex_);
    requested_.push_back(file->path());
    waiting_.push_back(std::move(file));
  }
  changed_.notify_all();
}

std::vector<std::filesystem::path> Prefaulter::requested() const {
  const std::scoped_lock lock(mutex_);
  return requested_;
}

std::vector<Prefaulter::Done> Prefaulter::done() const {
  const std::scoped_lock lock(mutex_);
  return done_;
}

void Prefaulter::waitUntilIdle() const {
  std::unique_lock lock(mutex_);
  changed_.wait(lock, [this] { return waiting_.empty() && !busy_; });
}

void Prefaulter::run(const std::stop_token &stop) {
  for (;;) {
    std::shared_ptr<const MediaFile> file;
    {
      std::unique_lock lock(mutex_);
      if (!changed_.wait(lock, stop, [this] { return !waiting_.empty(); })) {
        return;
      }
      file = std::move(waiting_.front());
      waiting_.pop_front();
      busy_ = true;
    }
    std::ignore = file->prefault(stop);
    {
      const std::scoped_lock lock(mutex_);
      done_.push_back(
          {.file = file->path(), .thread = std::this_thread::get_id()});
      busy_ = false;
    }
    changed_.notify_all();
  }
}

} // namespace lina::engine::internal
