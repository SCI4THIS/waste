// Observations from the real pinned HotSpot Copy API and WASTE SpinPause.
// Canonical WAST owns expected bytes and statuses.
#include "runtime/atomic.hpp"
#include "utilities/copy.hpp"
#include "utilities/spinYield.hpp"
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

static uint32_t rows[1200];
static unsigned used;
static void record(int64_t value) { rows[used++] = uint32_t(value); }
template<typename T> static uint64_t bits(T value) {
  uint64_t result = 0;
  memcpy(&result, &value, sizeof(T));
  return result;
}
template<typename T> static T pattern(unsigned index) {
  uint64_t value = UINT64_C(0x8877665544332200) + UINT64_C(0x0101010101010101) * index;
  T result;
  memcpy(&result, &value, sizeof(T));
  return result;
}
template<typename T> static void capture(const T* values) {
  for (unsigned i = 0; i < 16; i++) {
    uint64_t value = bits(values[i]); record(value);
    if (sizeof(T) == 8) record(value >> 32);
  }
}
template<typename T> using Copier = void (*)(const T*, T*, size_t);
static void copy_bytes(const jbyte* from, jbyte* to, size_t count) { Copy::conjoint_jbytes_atomic(from, to, count); }
static void copy_shorts(const jshort* from, jshort* to, size_t count) { Copy::conjoint_jshorts_atomic(from, to, count); }
static void copy_ints(const jint* from, jint* to, size_t count) { Copy::conjoint_jints_atomic(from, to, count); }
static void copy_longs(const jlong* from, jlong* to, size_t count) { Copy::conjoint_jlongs_atomic(from, to, count); }
template<typename T> static void copy_array(const T* from, T* to, size_t count);
template<> void copy_array(const jbyte* from, jbyte* to, size_t count) {
  Copy::arrayof_conjoint_jbytes((const HeapWord*)from, (HeapWord*)to, count);
}
template<> void copy_array(const jshort* from, jshort* to, size_t count) {
  Copy::arrayof_conjoint_jshorts((const HeapWord*)from, (HeapWord*)to, count);
}
template<> void copy_array(const jint* from, jint* to, size_t count) {
  Copy::arrayof_conjoint_jints((const HeapWord*)from, (HeapWord*)to, count);
}
template<> void copy_array(const jlong* from, jlong* to, size_t count) {
  Copy::arrayof_conjoint_jlongs((const HeapWord*)from, (HeapWord*)to, count);
}

template<typename T> static void observe(Copier<T> copy, bool array) {
  alignas(8) T values[16], source[16];
  unsigned step = array && sizeof(T) < 4 ? 4 / sizeof(T) : 1;
  for (unsigned mode = 0; mode < 5; mode++) {
    for (unsigned i = 0; i < 16; i++) {
      values[i] = pattern<T>(i); source[i] = pattern<T>(i + 32);
    }
    switch (mode) {
    case 0:
      copy((const T*)(uintptr_t)0xfffffff8u, values, 0);
      copy(values, (T*)(uintptr_t)0xfffffff8u, 0);
      break;
    case 1: copy(values + step, values + step, 7); break;
    case 2: copy(values, values + step, 7); break;
    case 3: copy(values + step, values, 7); break;
    case 4: copy(source, values, 7); break;
    }
    capture(values);
    if (mode == 4) capture(source);
  }
}

template<typename T> struct Stress {
  alignas(8) T data[32], first[32], second[32];
  volatile unsigned done;
  unsigned bad, samples;
  int writer_errno, reader_errno;
  Copier<T> copy;
  sem_t ready, start;
};
template<typename T> static void* writer(void* argument) {
  auto state = static_cast<Stress<T>*>(argument);
  errno = 66;
  sem_post(&state->ready); sem_wait(&state->start);
  for (unsigned round = 0; round < 32; round++) {
    state->copy(state->first, state->data, 32); SpinPause();
    copy_array(state->second, state->data, 32); SpinPause();
  }
  Atomic::release_store(&state->done, 1u);
  state->writer_errno = errno;
  return nullptr;
}
template<typename T> static void* reader(void* argument) {
  auto state = static_cast<Stress<T>*>(argument);
  errno = 67;
  sem_post(&state->ready); sem_wait(&state->start);
  do {
    for (unsigned i = 0; i < 32; i++) {
      T value = Atomic::load(&state->data[i]);
      if (bits(value) != bits(state->first[i]) && bits(value) != bits(state->second[i])) state->bad++;
      state->samples++;
    }
    SpinPause();
  } while (!Atomic::load_acquire(&state->done));
  state->reader_errno = errno;
  return nullptr;
}
template<typename T> static void stress(Copier<T> copy) {
  Stress<T> state = {};
  state.copy = copy;
  for (unsigned i = 0; i < 32; i++) {
    state.first[i] = pattern<T>(i);
    state.second[i] = pattern<T>(i + 64);
    state.data[i] = state.first[i];
  }
  record(sem_init(&state.ready, 0, 0)); record(sem_init(&state.start, 0, 0));
  pthread_t producer, consumer;
  record(pthread_create(&producer, nullptr, writer<T>, &state));
  record(pthread_create(&consumer, nullptr, reader<T>, &state));
  record(sem_wait(&state.ready)); record(sem_wait(&state.ready));
  record(sem_post(&state.start)); record(sem_post(&state.start));
  record(pthread_join(producer, nullptr)); record(pthread_join(consumer, nullptr));
  record(state.bad); record(state.samples > 0); record(state.writer_errno); record(state.reader_errno);
  record(sem_destroy(&state.ready)); record(sem_destroy(&state.start));
}

static volatile sig_atomic_t caught, handler_status, handler_errno;
static void signal_handler(int) { handler_status = SpinPause(); handler_errno = errno; caught++; }
template<typename T> static void boundary(unsigned char* memory, size_t page, Copier<T> copy) {
  // Each final element ends exactly at an inaccessible page. No speculative
  // or rounded copy may touch the next byte. Both ranges have natural alignment.
  T value = pattern<T>(19);
  auto from = (T*)(memory + page - sizeof(T));
  auto to = (T*)(memory + 3 * page - sizeof(T));
  memcpy(from, &value, sizeof(T));
  copy(from, to, 1);
  uint64_t result = bits(*to); record(result);
  if (sizeof(T) == 8) record(result >> 32);
}

int main(int argc, char** argv) {
  if (argc > 1 && !strcmp(argv[1], "park")) {
    if (write(1, "SPIN", 4) != 4) return 90;
    for (;;) SpinPause();
  }
  observe<jbyte>(copy_bytes, false); observe<jshort>(copy_shorts, false);
  observe<jint>(copy_ints, false); observe<jlong>(copy_longs, false);
  observe<jbyte>(copy_array, true); observe<jshort>(copy_array, true);
  observe<jint>(copy_array, true); observe<jlong>(copy_array, true);
  stress<jbyte>(copy_bytes); stress<jshort>(copy_shorts);
  stress<jint>(copy_ints); stress<jlong>(copy_longs);
  errno = 77; record(SpinPause()); record(errno);
  record(signal(SIGUSR1, signal_handler) == SIG_ERR);
  errno = 78; record(raise(SIGUSR1)); record(caught); record(handler_status); record(handler_errno); record(errno);
  size_t page = getpagesize();
  auto memory = static_cast<unsigned char*>(mmap((void*)(uintptr_t)0x90000000u, 4 * page,
      PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE | MAP_FIXED_NOREPLACE, -1, 0));
  record(memory == (void*)(uintptr_t)0x90000000u);
  if (memory == MAP_FAILED) return 91;
  record(mprotect(memory + page, page, PROT_NONE)); record(mprotect(memory + 3 * page, page, PROT_NONE));
  boundary<jbyte>(memory, page, copy_bytes); boundary<jshort>(memory, page, copy_shorts);
  boundary<jint>(memory, page, copy_ints); boundary<jlong>(memory, page, copy_longs);
  record(munmap(memory, 4 * page));
  return write(1, rows, used * 4) == ssize_t(used * 4) ? 0 : 92;
}
