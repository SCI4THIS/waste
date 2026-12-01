#include "runtime/os.hpp"
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include <waste/thread.h>

static uint32_t rows[128];
static unsigned used;
static void record(int64_t value) { rows[used++] = uint32_t(value); }
static thread_local uint32_t tls_word;
struct Worker {
  waste_thread_info info;
  pthread_t self;
  uintptr_t local, tls;
  int query, error, ready_error, finish_error;
  bool vm_id, vm_bounds, vm_pointer;
  int vm_error;
};
static Worker workers[2];
static sem_t ready, finish;
static void* run(void* value) {
  Worker* state = static_cast<Worker*>(value);
  uint32_t local = 19;
  tls_word = 42;
  state->local = uintptr_t(&local); state->tls = uintptr_t(&tls_word);
  state->self = pthread_self();
  errno = 73;
  state->query = waste_get_thread_info(0, &state->info);
  state->error = errno;
  state->vm_id = os::current_thread_id() == state->self;
  state->vm_bounds = os::current_stack_base() == state->info.stack_high &&
    os::current_stack_size() == uintptr_t(state->info.stack_high) - uintptr_t(state->info.stack_low);
  state->vm_pointer = uintptr_t(os::current_stack_pointer()) >= uintptr_t(state->info.stack_low) &&
    uintptr_t(os::current_stack_pointer()) < uintptr_t(state->info.stack_high);
  state->vm_error = errno;
  state->ready_error = sem_post(&ready);
  state->finish_error = sem_wait(&finish);
  return value;
}
static bool contains(const waste_thread_info& info, uintptr_t pointer) {
  return pointer >= uintptr_t(info.stack_low) && pointer < uintptr_t(info.stack_high);
}
int main() {
  static_assert(sizeof(os_thread_id_t) == 8 && OS_THREAD_ID_NONE == 0, "full guest identity and unused sentinel");
  waste_thread_info main_info = {};
  uint32_t local = 7;
  errno = 71;
  record(waste_get_thread_info(0, &main_info)); record(errno);
  record(main_info.version); record(main_info.flags);
  record(main_info.tid == pthread_self()); record(contains(main_info, uintptr_t(&local)));
  record(contains(main_info, uintptr_t(main_info.stack_pointer)));
  record(uintptr_t(main_info.guard_low) + main_info.guard_bytes == uintptr_t(main_info.stack_low));
  record(main_info.guard_bytes == 65536); record(main_info.reserved);
  record(!contains(main_info, uintptr_t(&tls_word)));
  waste_thread_info again = {};
  record(waste_get_thread_info(pthread_self(), &again));
  record(again.tid == main_info.tid && again.stack_low == main_info.stack_low && again.stack_high == main_info.stack_high);
  record(sem_init(&ready, 0, 0)); record(sem_init(&finish, 0, 0));
  pthread_t threads[2] = {};
  for (unsigned i = 0; i < 2; i++) {
    pthread_attr_t attr;
    record(pthread_attr_init(&attr));
    record(pthread_attr_setstacksize(&attr, i ? 3 * 65536 : 65537));
    record(pthread_attr_setguardsize(&attr, i ? 0 : 1));
    record(pthread_create(&threads[i], &attr, run, &workers[i]));
    record(pthread_attr_destroy(&attr));
  }
  record(sem_wait(&ready)); record(sem_wait(&ready));
  for (unsigned i = 0; i < 2; i++) {
    Worker& worker = workers[i];
    record(worker.query); record(worker.error); record(worker.ready_error);
    record(worker.self == threads[i] && worker.info.tid == threads[i]);
    record(worker.info.flags == WASTE_THREAD_INFO_CURRENT);
    record(contains(worker.info, worker.local)); record(!contains(worker.info, worker.tls));
    record(uintptr_t(worker.info.stack_high) - uintptr_t(worker.info.stack_low) == (i ? 3 : 2) * 65536);
    record(worker.info.guard_bytes == (i ? 0 : 65536));
    errno = 72;
    record(waste_get_thread_info(threads[i], &again)); record(errno);
    record(!again.flags && again.tid == threads[i] && again.stack_low == worker.info.stack_low &&
           again.stack_high == worker.info.stack_high && contains(again, uintptr_t(again.stack_pointer)));
    record(uintptr_t(again.stack_high) <= uintptr_t(main_info.guard_low));
  }
  record(uintptr_t(workers[1].info.stack_high) <= uintptr_t(workers[0].info.guard_low));
  record(sem_post(&finish)); record(sem_post(&finish));
  for (unsigned i = 0; i < 2; i++) {
    void* result = nullptr;
    record(pthread_join(threads[i], &result)); record(result == &workers[i]); record(workers[i].finish_error);
    memset(&again, 0x93, sizeof(again)); waste_thread_info before = again;
    errno = 75;
    record(waste_get_thread_info(threads[i], &again)); record(errno); record(!memcmp(&again, &before, sizeof(again)));
  }
  record(sem_destroy(&ready)); record(sem_destroy(&finish));
  memset(&again, 0x93, sizeof(again)); waste_thread_info before = again;
  record(waste_get_thread_info(UINT64_C(0x100000001), &again)); record(errno);
  record(!memcmp(&again, &before, sizeof(again)));
  record(waste_get_thread_info(0, nullptr)); record(errno);
  record(waste_get_thread_info(0, (waste_thread_info*)(uintptr_t)(UINT32_MAX - 20))); record(errno);
  size_t page = getpagesize();
  auto memory = static_cast<unsigned char*>(mmap((void*)(uintptr_t)0x90000000u, 2 * page,
      PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE | MAP_FIXED_NOREPLACE, -1, 0));
  record(memory == (void*)(uintptr_t)0x90000000u);
  if (memory == MAP_FAILED) return 90;
  memset(memory + page - 20, 0x93, 40);
  record(mprotect(memory + page, page, PROT_NONE));
  record(waste_get_thread_info(0, (waste_thread_info*)(memory + page - 20))); record(errno);
  bool unchanged = true;
  for (unsigned i = 0; i < 20; i++) unchanged &= memory[page - 20 + i] == 0x93;
  record(unchanged);
  record(mprotect(memory + page, page, PROT_READ | PROT_WRITE));
  errno = 76;
  // Deliberately unaligned metadata output exercises the byte-oriented ABI.
  record(waste_get_thread_info(0, (waste_thread_info*)(memory + page - 19))); record(errno);
  memcpy(&again, memory + page - 19, sizeof(again));
  record(again.version == 1 && again.tid == pthread_self() && again.stack_high == main_info.stack_high);
  record(munmap(memory, 2 * page));
  pid_t child = fork();
  if (!child) {
    waste_thread_info child_info;
    _exit(waste_get_thread_info(0, &child_info) || child_info.tid != pthread_self() ||
          child_info.stack_low != main_info.stack_low || child_info.stack_high != main_info.stack_high ||
          child_info.flags != (WASTE_THREAD_INFO_CURRENT | WASTE_THREAD_INFO_INITIAL));
  }
  record(child > 0); int status = -1;
  record(waitpid(child, &status, 0) == child); record(status);
  errno = 78;
  record(os::current_thread_id() == pthread_self()); record(os::current_process_id() == getpid());
  record(os::current_stack_base() == main_info.stack_high);
  record(os::current_stack_size() == uintptr_t(main_info.stack_high) - uintptr_t(main_info.stack_low));
  record(contains(main_info, uintptr_t(os::current_stack_pointer()))); record(errno);
  for (unsigned i = 0; i < 2; i++) {
    record(workers[i].vm_id); record(workers[i].vm_bounds); record(workers[i].vm_pointer); record(workers[i].vm_error);
  }
  return write(1, rows, used * 4) == ssize_t(used * 4) ? 0 : 91;
}
