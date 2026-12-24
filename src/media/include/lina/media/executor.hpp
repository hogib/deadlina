// SPDX-License-Identifier: GPL-3.0-or-later
//
// Where the media service's work runs (docs/design/13-architecture.md,
// "Threads"): imports, hashing, waveform overviews and tempo detection on a
// worker; their results on the main thread, which alone may touch the
// document. The service is given one executor for each, so the application
// can deliver through its event loop and tests can deliver by hand.
#ifndef LINA_MEDIA_EXECUTOR_HPP
#define LINA_MEDIA_EXECUTOR_HPP

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

namespace lina::media {

using Task = std::function<void()>;

class Executor {
public:
  Executor() = default;
  Executor(const Executor &) = delete;
  Executor &operator=(const Executor &) = delete;
  Executor(Executor &&) = delete;
  Executor &operator=(Executor &&) = delete;
  virtual ~Executor() = default;

  // Runs `task` some time later, never inside this call. Tasks posted from
  // one thread run in the order they were posted. May be called from any
  // thread.
  virtual void post(Task task) = 0;
};

// Holds tasks until the owner runs them on its own thread: the main thread's
// queue in tests, or one the application drains from its event loop.
class ManualExecutor final : public Executor {
public:
  void post(Task task) override;

  // Runs every task posted so far, and those they post in turn, in order.
  // Returns how many ran.
  std::size_t runPending();

  [[nodiscard]] std::size_t pendingCount() const;

private:
  // The oldest task, taken off the queue; empty when there is none.
  Task takeNext();

  mutable std::mutex mutex_;
  std::deque<Task> tasks_;
};

// One thread of its own that runs tasks in order. A task that throws ends
// there, and the thread goes on. Destroying it runs every task posted
// before, then ends the thread.
class WorkerThread final : public Executor {
public:
  WorkerThread();
  ~WorkerThread() override;

  WorkerThread(const WorkerThread &) = delete;
  WorkerThread &operator=(const WorkerThread &) = delete;
  WorkerThread(WorkerThread &&) = delete;
  WorkerThread &operator=(WorkerThread &&) = delete;

  void post(Task task) override;

  // Blocks until every task posted so far has run. Waits on the worker, not
  // on a clock.
  void waitUntilIdle();

private:
  void run(const std::stop_token &stop);
  // Waits for the next task and takes it; empty once stopped with nothing
  // left to run.
  Task takeNext(const std::stop_token &stop);
  void finished();

  std::mutex mutex_;
  std::condition_variable_any wake_;
  std::condition_variable idle_;
  std::deque<Task> tasks_;
  // Tasks posted and not yet run to their end, the one running included.
  std::size_t unfinished_{0};
  std::jthread thread_;
};

} // namespace lina::media

#endif // LINA_MEDIA_EXECUTOR_HPP
