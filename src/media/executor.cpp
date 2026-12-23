// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/media/executor.hpp"

#include <utility>

namespace lina::media {

void ManualExecutor::post(Task task) {
  const std::scoped_lock lock(mutex_);
  tasks_.push_back(std::move(task));
}

Task ManualExecutor::takeNext() {
  const std::scoped_lock lock(mutex_);
  if (tasks_.empty()) {
    return {};
  }
  Task task = std::move(tasks_.front());
  tasks_.pop_front();
  return task;
}

std::size_t ManualExecutor::runPending() {
  std::size_t ran = 0;
  while (const Task task = takeNext()) {
    task();
    ++ran;
  }
  return ran;
}

std::size_t ManualExecutor::pendingCount() const {
  const std::scoped_lock lock(mutex_);
  return tasks_.size();
}

WorkerThread::WorkerThread()
    : thread_([this](const std::stop_token &stop) { run(stop); }) {}

WorkerThread::~WorkerThread() {
  thread_.request_stop();
  thread_.join();
}

void WorkerThread::post(Task task) {
  {
    const std::scoped_lock lock(mutex_);
    tasks_.push_back(std::move(task));
  }
  wake_.notify_one();
}

void WorkerThread::waitUntilIdle() {
  std::unique_lock lock(mutex_);
  idle_.wait(lock, [this] { return tasks_.empty() && !busy_; });
}

Task WorkerThread::takeNext(const std::stop_token &stop) {
  std::unique_lock lock(mutex_);
  if (!wake_.wait(lock, stop, [this] { return !tasks_.empty(); })) {
    return {};
  }
  Task task = std::move(tasks_.front());
  tasks_.pop_front();
  busy_ = true;
  return task;
}

void WorkerThread::finished() {
  {
    const std::scoped_lock lock(mutex_);
    busy_ = false;
  }
  idle_.notify_all();
}

void WorkerThread::run(const std::stop_token &stop) {
  while (const Task task = takeNext(stop)) {
    // A task that throws ends there; the thread goes on with the next.
    try {
      task();
    } catch (...) { // NOLINT(bugprone-empty-catch): nobody to tell
    }
    finished();
  }
}

} // namespace lina::media
