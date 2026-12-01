/* Real fork/pthread admission, private limits and exec inheritance. */
#include "runtime/atomic.hpp"
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

static uint32_t rows[89];
static unsigned used;
static void record(int64_t value) { rows[used++] = uint32_t(value); }
static volatile unsigned ready, go;
static uint32_t worker_cur, worker_max, worker_errno;
static void* immediate(void*) { return reinterpret_cast<void*>(42); }
static void* worker(void*) {
  errno = 55;
  struct rlimit limit;
  if (getrlimit(RLIMIT_NPROC, &limit)) return reinterpret_cast<void*>(90);
  worker_cur = limit.rlim_cur; worker_max = limit.rlim_max; worker_errno = errno;
  Atomic::release_store(&ready, 1u);
  while (!Atomic::load_acquire(&go)) if (sched_yield()) return reinterpret_cast<void*>(91);
  return reinterpret_cast<void*>(42);
}
static ssize_t read_full(int fd, uint32_t* values, size_t size) {
  size_t done = 0;
  while (done < size) {
    ssize_t count = read(fd, reinterpret_cast<char*>(values) + done, size - done);
    if (count <= 0) return count < 0 ? count : ssize_t(done);
    done += count;
  }
  return done;
}
int main(int argc, char** argv) {
  struct rlimit limit;
  if (argc == 3 && !strcmp(argv[1], "exec")) {
    int fd = atoi(argv[2]);
    uint32_t observations[5];
    observations[0] = getrlimit(RLIMIT_NPROC, &limit);
    observations[1] = limit.rlim_cur; observations[2] = limit.rlim_max;
    pid_t child = fork();
    if (!child) _exit(97);
    observations[3] = child; observations[4] = errno;
    _exit(write(fd, observations, sizeof(observations)) == sizeof(observations) ? 0 : 98);
  }
  record(sizeof(rlim_t)); record(RLIMIT_NPROC);
  record(getrlimit(RLIMIT_NPROC, &limit));
  record(limit.rlim_cur == RLIM_INFINITY); record(limit.rlim_max == RLIM_INFINITY);
  limit = {0, 6}; record(setrlimit(RLIMIT_NPROC, &limit));
  pthread_t thread = 0;
  record(pthread_create(&thread, nullptr, immediate, nullptr));
  void* result = nullptr; record(pthread_join(thread, &result)); record(uintptr_t(result));
  pid_t child = fork(); if (!child) _exit(0);
  record(child > 0); int status = -1;
  record(waitpid(child, &status, 0) == child); record(status);
  limit = {2, 6}; record(setrlimit(RLIMIT_NPROC, &limit)); record(setuid(1000));
  errno = 77; record(errno);
  int created = pthread_create(&thread, nullptr, worker, nullptr);
  record(created); if (created) return 90;
  while (!Atomic::load_acquire(&ready)) if (sched_yield()) return 91;
  record(Atomic::load_acquire(&ready));
  pthread_t rejected = 999;
  record(pthread_create(&rejected, nullptr, immediate, nullptr)); record(rejected == 999); record(errno);
  child = fork(); if (!child) _exit(92);
  record(child); record(errno);
  limit = {1, 6}; record(setrlimit(RLIMIT_NPROC, &limit)); record(pthread_kill(thread, 0));
  record(getrlimit(RLIMIT_NPROC, &limit) ? 99 : limit.rlim_cur);
  limit = {2, 6}; record(setrlimit(RLIMIT_NPROC, &limit));
  Atomic::release_store(&go, 1u);
  while (pthread_kill(thread, 0) != ESRCH) if (sched_yield()) return 93;
  pthread_t replacement = 0;
  created = pthread_create(&replacement, nullptr, immediate, nullptr);
  record(created); if (created) return 94;
  record(pthread_join(replacement, &result)); record(uintptr_t(result));
  record(pthread_join(thread, &result)); record(uintptr_t(result));
  record(worker_cur); record(worker_max); record(worker_errno);
  int pipefd[2]; record(pipe(pipefd));
  child = fork();
  if (!child) {
    close(pipefd[0]);
    uint32_t observations[10];
    observations[0] = getrlimit(RLIMIT_NPROC, &limit);
    observations[1] = limit.rlim_cur; observations[2] = limit.rlim_max;
    pid_t denied = fork(); if (!denied) _exit(95);
    observations[3] = denied; observations[4] = errno;
    limit = {1, 3}; observations[5] = setrlimit(RLIMIT_NPROC, &limit);
    char* missing[] = {const_cast<char*>("missing"), nullptr};
    observations[6] = execv("/tmp/java-tasks-absent", missing); observations[7] = errno;
    observations[8] = getrlimit(RLIMIT_NPROC, &limit);
    observations[9] = limit.rlim_cur == 1 && limit.rlim_max == 3;
    if (write(pipefd[1], observations, sizeof(observations)) != sizeof(observations)) _exit(96);
    char descriptor[12]; snprintf(descriptor, sizeof(descriptor), "%d", pipefd[1]);
    char* arguments[] = {const_cast<char*>("tasks"), const_cast<char*>("exec"), descriptor, nullptr};
    execv("/tmp/java-zero-tasks.wasm", arguments); _exit(99);
  }
  record(child > 0); if (child < 0) return 95;
  record(close(pipefd[1]));
  uint32_t observations[10] = {0};
  record(read_full(pipefd[0], observations, sizeof(observations)));
  for (unsigned i = 0; i < 10; i++) record(observations[i]);
  record(read_full(pipefd[0], observations, 5 * sizeof(uint32_t)));
  for (unsigned i = 0; i < 5; i++) record(observations[i]);
  char byte; record(read(pipefd[0], &byte, 1));
  pid_t after_exit = fork(); if (!after_exit) _exit(0);
  record(after_exit > 0);
  record(waitpid(after_exit, &status, 0) == after_exit); record(status);
  record(waitpid(child, &status, 0) == child); record(status); record(close(pipefd[0]));
  record(getrlimit(RLIMIT_NPROC, &limit)); record(limit.rlim_cur); record(limit.rlim_max);
  limit = {2, 3}; record(setrlimit(RLIMIT_NPROC, &limit));
  limit = {2, 6}; record(setrlimit(RLIMIT_NPROC, &limit)); record(errno);
  record(!getrlimit(RLIMIT_NPROC, &limit) && limit.rlim_cur == 2 && limit.rlim_max == 3);
  record(setrlimit(RLIMIT_NPROC, nullptr)); record(errno);
  record(getrlimit(RLIMIT_NPROC, nullptr)); record(errno);
  record(getrlimit(99, nullptr)); record(errno);
  limit = {4, 3}; record(setrlimit(RLIMIT_NPROC, &limit)); record(errno);
  record(!getrlimit(RLIMIT_NPROC, &limit) && limit.rlim_cur == 2 && limit.rlim_max == 3);
  limit = {0, 3}; record(setrlimit(RLIMIT_NPROC, &limit));
  rejected = 999;
  record(pthread_create(&rejected, nullptr, immediate, nullptr)); record(rejected == 999);
  child = fork(); if (!child) _exit(96);
  record(child); record(errno);
  limit = {RLIM_INFINITY, 3}; record(setrlimit(RLIMIT_NPROC, &limit)); record(errno);
  limit = {1, RLIM_INFINITY}; record(setrlimit(RLIMIT_NPROC, &limit)); record(errno);
  limit = {1, 1}; record(setrlimit(RLIMIT_NPROC, &limit));
  record(!getrlimit(RLIMIT_NPROC, &limit) && limit.rlim_cur == 1 && limit.rlim_max == 1);
  record(sched_yield());
  return used == 89 && write(1, rows, sizeof(rows)) == sizeof(rows) ? 0 : 97;
}
