// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "platform/system.h"

#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

namespace zpaq {

// Every successful wait consumes exactly one permit. Cancellation wakes all
// workers during unwinding, even when the producer never supplied an end marker.
template<class ConditionVariable>
class CountingSemaphore {
  std::mutex mutex;
  ConditionVariable ready;
  unsigned permits;
  bool cancelled = false;

public:
  explicit CountingSemaphore(unsigned initial = 0): permits(initial) {}

  bool wait() {
    std::unique_lock<std::mutex> lock(mutex);
    while (permits == 0 && !cancelled) ready.wait(lock);
    if (cancelled) return false;
    --permits;
    return true;
  }

  void signal() {
    {
      std::lock_guard<std::mutex> lock(mutex);
      ++permits;
    }
    ready.notify_one();
  }

  void cancel() {
    {
      std::lock_guard<std::mutex> lock(mutex);
      cancelled = true;
    }
    ready.notify_all();
  }
};

using Semaphore = CountingSemaphore<std::condition_variable>;

// Owners of blocking queues must wake their workers before the group goes
// out of scope. This also joins a partial group if starting a thread throws.
class ThreadGroup {
  vector<std::thread> workers;
public:
  explicit ThreadGroup(size_t count) { workers.reserve(count); }
  ThreadGroup(const ThreadGroup&) = delete;
  ThreadGroup& operator=(const ThreadGroup&) = delete;
  ~ThreadGroup() { join(); }

  template<typename Function>
  void start(Function function) { workers.emplace_back(std::move(function)); }

  bool empty() const { return workers.empty(); }
  void join() {
    for (auto& worker : workers) worker.join();
    workers.clear();
  }
};

int numberOfProcessors();

}  // namespace zpaq
