#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <stdint.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern "C" int __cxa_guard_acquire(void*);
extern "C" void __cxa_guard_release(void*);
extern "C" void __cxa_guard_abort(void*);
static sem_t entered, proceed;
static volatile unsigned initializations, completed[2], fork_done, retry_count;
static int values[2], errors[2], fork_status, fork_error;
struct Value {
  int value;
  Value() {
    __atomic_add_fetch(&initializations, 1u, __ATOMIC_SEQ_CST);
    sem_post(&entered);
    while (sem_wait(&proceed) && errno == EINTR) {}
    value = 42;
  }
};
static Value& singleton() { static Value result; return result; }
static void* read_singleton(void* value) {
  unsigned i = unsigned(uintptr_t(value));
  errno = 61 + int(i);
  values[i] = singleton().value;
  errors[i] = errno;
  __atomic_store_n(&completed[i], 1u, __ATOMIC_SEQ_CST);
  return nullptr;
}
static void* forker(void*) {
  errno = 63;
  pid_t child = fork();
  if (!child) _exit(singleton().value == 42 ? 0 : 1);
  int status = -1;
  fork_status = child > 0 && waitpid(child, &status, 0) == child ? status : -1;
  fork_error = errno;
  __atomic_store_n(&fork_done, 1u, __ATOMIC_SEQ_CST);
  return nullptr;
}
struct Retry {
  int value;
  Retry() {
    if (__atomic_add_fetch(&retry_count, 1u, __ATOMIC_SEQ_CST) == 1) pthread_exit((void*)23);
    value = 37;
  }
};
static Retry& retry() { static Retry result; return result; }
static void* retry_worker(void*) { return (void*)(uintptr_t)retry().value; }
static void recursive();
struct Recursive { Recursive() { recursive(); } };
static void recursive() { static Recursive result; (void)result; }
static int inner_fork_result, inner_fork_errno, nested_count;
struct Inner {
  Inner() {
    ++nested_count;
    errno = 0;
    inner_fork_result = fork();
    inner_fork_errno = errno;
    if (!inner_fork_result) _exit(77);
  }
};
static Inner& inner() { static Inner result; return result; }
struct Outer { Outer() { (void)inner(); ++nested_count; } };
static Outer& outer() { static Outer result; return result; }

int main(int argc, char** argv) {
  if (argc > 1 && !strcmp(argv[1], "recursive")) {
    write(1, "RECU", 4); recursive(); return 90;
  }
  uint32_t r[36] = {}; unsigned n = 0;
  r[n++] = sem_init(&entered, 0, 0); r[n++] = sem_init(&proceed, 0, 0);
  pthread_t owner, waiter, fork_thread;
  r[n++] = pthread_create(&owner, nullptr, read_singleton, (void*)0);
  r[n++] = sem_wait(&entered);
  r[n++] = pthread_create(&waiter, nullptr, read_singleton, (void*)1);
  r[n++] = pthread_create(&fork_thread, nullptr, forker, nullptr);
  for (unsigned i = 0; i < 12; i++) sched_yield();
  r[n++] = __atomic_load_n(&initializations, __ATOMIC_SEQ_CST);
  r[n++] = __atomic_load_n(&completed[0], __ATOMIC_SEQ_CST);
  r[n++] = __atomic_load_n(&completed[1], __ATOMIC_SEQ_CST);
  r[n++] = __atomic_load_n(&fork_done, __ATOMIC_SEQ_CST);
  r[n++] = sem_post(&proceed);
  r[n++] = pthread_join(owner, nullptr); r[n++] = pthread_join(waiter, nullptr);
  r[n++] = pthread_join(fork_thread, nullptr);
  r[n++] = initializations; r[n++] = values[0]; r[n++] = values[1];
  r[n++] = errors[0]; r[n++] = errors[1]; r[n++] = fork_status; r[n++] = fork_error;
  r[n++] = sem_destroy(&entered); r[n++] = sem_destroy(&proceed);
  pthread_t first, second; void* result = nullptr;
  r[n++] = pthread_create(&first, nullptr, retry_worker, nullptr);
  r[n++] = pthread_join(first, &result); r[n++] = uintptr_t(result);
  r[n++] = pthread_create(&second, nullptr, retry_worker, nullptr);
  r[n++] = pthread_join(second, &result); r[n++] = uintptr_t(result); r[n++] = retry_count;
  alignas(8) uint64_t guard = 0;
  r[n++] = __cxa_guard_acquire(&guard); __cxa_guard_abort(&guard);
  r[n++] = __cxa_guard_acquire(&guard); __cxa_guard_release(&guard);
  // Capture the completed fast path separately to retain a fixed output size.
  if (__cxa_guard_acquire(&guard) != 0) return 91;
  (void)outer();
  r[n++] = uint32_t(inner_fork_result); r[n++] = inner_fork_errno;
  r[n++] = nested_count; (void)outer(); r[n++] = nested_count;
  return write(1, r, n * 4) == ssize_t(n * 4) ? 0 : 92;
}
