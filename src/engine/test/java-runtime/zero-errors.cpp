#include "runtime/safefetch.hpp"
#include "wasteErrorSignals.hpp"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <waste/memory.h>

static uint32_t rows[160];
static unsigned used;
static void record(int64_t value) { rows[used++] = uint32_t(value); }
static volatile int signals_seen[32], handler_mask_ok, exit_handler;
static sem_t reporter_seen;
static volatile int reporter_watched;
static void report_signal(int signal) {
  int saved = errno;
  if (exit_handler) { write(1, "SIGE", 4); _exit(70); }
  Atomic::inc(&signals_seen[signal]);
  sigset_t mask;
  pthread_sigmask(SIG_SETMASK, nullptr, &mask);
  bool blocked = sigismember(&mask, SIGILL) && sigismember(&mask, SIGUSR1);
  int status = WasteErrorSignals::unblock();
  pthread_sigmask(SIG_SETMASK, nullptr, &mask);
  bool inspected = SafeFetch32((int*)(uintptr_t)UINT32_MAX, -123) == -123 && errno == saved;
  Atomic::store(&handler_mask_ok, int(blocked && !status && !sigismember(&mask, SIGILL) &&
      !sigismember(&mask, SIGSEGV) && !sigismember(&mask, SIGTRAP) && sigismember(&mask, SIGUSR1) && inspected));
  if (signal == SIGILL && Atomic::load(&reporter_watched)) sem_post(&reporter_seen);
  errno = saved;
}

struct Reader { const void* valid; const void* invalid; unsigned index, failures; int error; } readers[2];
static void* reader(void* value) {
  auto state = static_cast<Reader*>(value);
  errno = 60 + state->index;
  for (unsigned i = 0; i < 32; i++)
    if (SafeFetch32((int*)state->valid, -1) != 42 || SafeFetchN((intptr_t*)state->invalid, -123) != -123)
      state->failures++;
  state->error = errno;
  return nullptr;
}
static sem_t reporter_ready, reporter_finish;
static int reporter_error;
static void* reporter(void*) {
  errno = 63;
  WasteErrorSignals::reporting_started();
  sem_post(&reporter_ready);
  while (sem_wait(&reporter_finish) && errno == EINTR) {}
  reporter_error = errno;
  return nullptr;
}

int main(int argc, char** argv) {
  if (argc > 1 && !strcmp(argv[1], "exit127")) { write(1, "EXIT", 4); _exit(127); }
  if (argc > 1 && !strcmp(argv[1], "park")) {
    sem_t parked;
    if (sem_init(&parked, 0, 0) || WasteErrorSignals::install(report_signal)) return 90;
    write(1, "ERRW", 4);
    sem_wait(&parked);
    return 91;
  }
  if (argc > 1 && !strcmp(argv[1], "fault")) {
    if (WasteErrorSignals::install(report_signal)) return 90;
    write(1, "FALT", 4);
    return *(volatile int*)(uintptr_t)0xdead0000u;
  }
  if (argc > 1 && !strcmp(argv[1], "exit")) {
    exit_handler = 1;
    if (WasteErrorSignals::install(report_signal)) return 90;
    raise(SIGSEGV);
    return 91;
  }
  uint32_t word = 0x87654321u, out = 0;
  errno = 77;
  record(waste_probe_read32(&word, &out)); record(out); record(errno);
  record(SafeFetch32((int*)&word, -1)); record(errno);
  record(SafeFetchN((intptr_t*)&word, -1)); record(errno);
  unsigned char unaligned[] = {1, 2, 3, 4, 5};
  record(waste_probe_read32(unaligned + 1, &out)); record(out);
  record(waste_probe_read32(&word, &word)); record(word);
  record(waste_probe_read32(nullptr, &out)); record(errno);
  record(SafeFetch32(nullptr, -1) == int(out)); record(errno);
  out = 99;
  record(waste_probe_read32((void*)(uintptr_t)0xffffffffu, &out)); record(errno); record(out);
  errno = 77;
  record(waste_probe_read32(&word, nullptr)); record(errno);
  errno = 77;
  record(waste_probe_read32(&word, (uint32_t*)(uintptr_t)0xffffffffu)); record(errno);
  size_t page = getpagesize();
  auto memory = static_cast<unsigned char*>(mmap((void*)(uintptr_t)0x90000000u, 2 * page,
      PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE | MAP_FIXED_NOREPLACE, -1, 0));
  record(memory == (void*)(uintptr_t)0x90000000u);
  if (memory == MAP_FAILED) return 92;
  memory[page - 2] = 1; memory[page - 1] = 2; memory[page] = 3; memory[page + 1] = 4;
  uint32_t value = 42; memcpy(memory, &value, 4);
  errno = 77;
  record(waste_probe_read32(memory + page - 2, &out)); record(out); record(errno);
  record(mprotect(memory + page, page, PROT_NONE));
  out = 99;
  record(waste_probe_read32(memory + page - 2, &out)); record(errno); record(out);
  errno = 77;
  record(SafeFetch32((int*)(memory + page), -123)); record(errno);
  record(waste_probe_read32(memory, (uint32_t*)(memory + page - 2))); record(errno);
  record(memory[page - 2]); record(memory[page - 1]);
  errno = 77;
  pthread_t threads[2];
  for (unsigned i = 0; i < 2; i++) {
    readers[i] = {memory, memory + page, i, 0, 0};
    record(pthread_create(&threads[i], nullptr, reader, &readers[i]));
  }
  record(pthread_join(threads[0], nullptr)); record(pthread_join(threads[1], nullptr));
  for (unsigned i = 0; i < 2; i++) { record(readers[i].failures); record(readers[i].error); }
  record(munmap(memory + page, page));
  out = 99;
  record(waste_probe_read32(memory + page, &out)); record(errno); record(out);
  errno = 77;
  record(SafeFetchN((intptr_t*)(memory + page), -123)); record(errno);
  record(munmap(memory, page));
  int fd = open("/tmp/java-error-file", O_CREAT | O_TRUNC | O_RDWR, 0600);
  record(fd >= 0); record(write(fd, &word, sizeof(word)));
  // Request the actual file extent; the mapping still occupies a page.
  auto file = static_cast<int*>(mmap(nullptr, sizeof(word), PROT_READ, MAP_PRIVATE, fd, 0));
  record(file != MAP_FAILED); if (file == MAP_FAILED) return 93;
  record(SafeFetch32(file, -1)); record(ftruncate(fd, 0));
  errno = 77; out = 99;
  record(waste_probe_read32(file, &out)); record(errno); record(out);
  errno = 77;
  record(SafeFetch32(file, -123)); record(errno);
  record(munmap(file, page)); record(close(fd));
  errno = 77;
  record(WasteErrorSignals::install(nullptr)); record(errno);
  record(WasteErrorSignals::interrupt_reporter()); record(errno);
  sigset_t mask, original;
  sigemptyset(&mask); sigaddset(&mask, SIGUSR1);
  record(pthread_sigmask(SIG_BLOCK, &mask, &original));
  record(WasteErrorSignals::install(report_signal)); record(errno);
  struct sigaction action;
  record(sigaction(SIGSEGV, nullptr, &action)); record(action.sa_handler == report_signal);
  record(action.sa_flags == SA_RESTART); record(sigismember(&action.sa_mask, SIGUSR1));
  record(pthread_sigmask(SIG_SETMASK, nullptr, &mask));
  record(sigismember(&mask, SIGUSR1)); record(sigismember(&mask, SIGILL));
  record(raise(SIGSEGV)); record(Atomic::load(&signals_seen[SIGSEGV])); record(Atomic::load(&handler_mask_ok)); record(errno);
  WasteErrorSignals::reporting_started();
  record(WasteErrorSignals::interrupt_reporter()); record(Atomic::load(&signals_seen[SIGILL])); record(errno);
  record(sem_init(&reporter_ready, 0, 0)); record(sem_init(&reporter_finish, 0, 0));
  if (sem_init(&reporter_seen, 0, 0)) return 95;
  Atomic::store(&reporter_watched, 1);
  pthread_t thread;
  record(pthread_create(&thread, nullptr, reporter, nullptr));
  record(sem_wait(&reporter_ready));
  record(WasteErrorSignals::interrupt_reporter());
  // Keep the reporter alive and blocked until its handler acknowledges the
  // notification, independently of the ordering of runnable guest threads.
  if (sem_wait(&reporter_seen)) return 96;
  record(sem_post(&reporter_finish)); record(pthread_join(thread, nullptr));
  Atomic::store(&reporter_watched, 0);
  if (sem_destroy(&reporter_seen)) return 97;
  record(Atomic::load(&signals_seen[SIGILL])); record(reporter_error);
  record(WasteErrorSignals::interrupt_reporter()); record(errno);
  record(sem_destroy(&reporter_ready)); record(sem_destroy(&reporter_finish));
  record(pthread_sigmask(SIG_SETMASK, &original, nullptr));
  return write(1, rows, used * 4) == ssize_t(used * 4) ? 0 : 94;
}
