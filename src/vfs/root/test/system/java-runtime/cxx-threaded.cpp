#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <unistd.h>

namespace {
constexpr unsigned worker_count = 4;
std::atomic<unsigned> initializations{0};
std::atomic<unsigned> worker_ready{0};
std::atomic<unsigned> worker_completed{0};
std::atomic<unsigned> tls_destructions{0};
std::atomic<unsigned> guard_destructions{0};
std::atomic<unsigned> failures{0};
std::mutex gate_mutex;
std::condition_variable gate_condition;
bool released;

struct ThreadMarker {
  unsigned value = 19;
  ~ThreadMarker() { tls_destructions.fetch_add(1, std::memory_order_relaxed); }
};
thread_local ThreadMarker thread_marker;

struct GuardedValue {
  unsigned value;
  GuardedValue() : value(0) {
    initializations.fetch_add(1, std::memory_order_relaxed);
    usleep(5000);
    value = 73;
  }
  ~GuardedValue() { guard_destructions.fetch_add(1, std::memory_order_relaxed); }
};

GuardedValue &guarded_value() {
  static GuardedValue value;
  return value;
}

void worker() {
  if (thread_marker.value != 19 || guarded_value().value != 73)
    failures.fetch_add(1, std::memory_order_relaxed);
  std::unique_lock<std::mutex> lock(gate_mutex);
  worker_ready.fetch_add(1, std::memory_order_release);
  gate_condition.notify_one();
  gate_condition.wait(lock, [] { return released; });
  worker_completed.fetch_add(1, std::memory_order_relaxed);
}

void report() {
  const uint32_t result[] = {
      initializations.load(std::memory_order_relaxed),
      worker_ready.load(std::memory_order_relaxed),
      worker_completed.load(std::memory_order_relaxed),
      tls_destructions.load(std::memory_order_relaxed),
      guard_destructions.load(std::memory_order_relaxed),
      failures.load(std::memory_order_relaxed)};
  (void)write(1, result, sizeof(result));
}
} // namespace

extern "C" int main(int, char **) {
  if (std::atexit(report)) return 2;
  std::thread workers[worker_count];
  for (unsigned i = 0; i < worker_count; ++i) workers[i] = std::thread(worker);
  {
    std::unique_lock<std::mutex> lock(gate_mutex);
    gate_condition.wait(lock, [] { return worker_ready.load(std::memory_order_acquire) == worker_count; });
    released = true;
  }
  gate_condition.notify_all();
  for (std::thread &thread : workers) thread.join();
  return 0;
}
